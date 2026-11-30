#include "ManualSave.hpp"
#include "GameSave.hpp"
#include "SdkCheck.hpp"
#include "SteamStorage.hpp"

#include <algorithm>
#include <ctime>

#include <Windows.h>

#include <IconsMaterialDesign.h>

#include <Glacier/SGameUpdateEvent.hpp>
#include <Glacier/ZGameLoopManager.hpp>
#include <Glacier/ZValue.hpp>

#include <Logging.hpp>

namespace {
    // The SDK's settings lookup is case-sensitive, but the ini it saves to is
    // lowercased on reload (mINI), so section and keys must be lowercase or
    // they're lost on the next launch.
    constexpr char c_SettingsSection[] = "manualsave";

    // Give up on a requested save if the game hasn't run it after this many
    // frames (e.g. combat started right after the request).
    constexpr int c_SaveTimeoutFrames = 120;

    // How long the game's save worker may take to write or read the files.
    constexpr uint64_t c_IoTimeoutMs = 10000;

    // Window for the second quick load press after the "newer checkpoint" warning.
    constexpr uint64_t c_QuickLoadConfirmMs = 6000;

    std::string SanitizeName(std::string p_Name) {
        std::ranges::replace_if(p_Name, [](char c) { return c == '\n' || c == '\r'; }, ' ');
        return p_Name;
    }

    std::string FormatTimestamp(int64_t p_Timestamp) {
        const auto s_Time = static_cast<time_t>(p_Timestamp);
        tm s_Local = {};

        if (localtime_s(&s_Local, &s_Time) != 0) {
            return "?";
        }

        char s_Buffer[32];
        std::strftime(s_Buffer, sizeof(s_Buffer), "%Y-%m-%d %H:%M", &s_Local);
        return s_Buffer;
    }

    // Other keys only open the window; it then closes with its X or ~.
    ImGuiKey ToImGuiKey(int p_VirtualKey) {
        if (p_VirtualKey >= VK_F1 && p_VirtualKey <= VK_F12) {
            return static_cast<ImGuiKey>(ImGuiKey_F1 + (p_VirtualKey - VK_F1));
        }

        return ImGuiKey_None;
    }
}

ManualSave::~ManualSave() {
    if (m_FrameUpdateRegistered) {
        const ZMemberDelegate<ManualSave, void(const SGameUpdateEvent&)> s_Delegate(this, &ManualSave::OnFrameUpdate);
        SDK()->Globals()->GameLoopManager->UnregisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdatePlayMode);
        m_FrameUpdateRegistered = false;
    }

    if (m_AlwaysUpdateRegistered) {
        const ZMemberDelegate<ManualSave, void(const SGameUpdateEvent&)> s_Delegate(this, &ManualSave::OnAlwaysUpdate);
        SDK()->Globals()->GameLoopManager->UnregisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdateAlways);
        m_AlwaysUpdateRegistered = false;
    }

    SteamStorage::ClearRedirect();
    GameSave::EndManualSave();
    CleanupTeleportEntities();
    SteamStorage::Uninstall();
    GameSave::Uninstall();
}

void ManualSave::Init() {
    m_QuickSaveKey = static_cast<int>(GetSettingInt(c_SettingsSection, "quicksavekey", VK_F5));
    m_QuickLoadKey = static_cast<int>(GetSettingInt(c_SettingsSection, "quickloadkey", VK_F9));
    m_MenuKey = static_cast<int>(GetSettingInt(c_SettingsSection, "menukey", VK_F8));
    m_QuickSaveSlots = std::clamp(static_cast<int>(GetSettingInt(c_SettingsSection, "quicksaveslots", 5)), 1, 20);
    m_RestorePosition = GetSettingBool(c_SettingsSection, "restoreposition", true);
    m_TeleportDelaySeconds = static_cast<float>(GetSettingDouble(c_SettingsSection, "teleportdelayseconds", 0.0));
    m_IgnoreSaveBlockers = GetSettingBool(c_SettingsSection, "ignoresaveblockers", true);
    GameSave::SetIgnoreSaveBlockers(m_IgnoreSaveBlockers);

    // The choice is remembered later, by RememberSdkBuild().
    if (const uint64_t s_SdkBuild = SdkCheck::AcceptedUnknownBuild()) {
        Logger::Warn("[ManualSave] Running on an unknown ZKntSDK build ({}), as chosen at startup.", SdkCheck::DescribeBuild(s_SdkBuild));
    }

    SDK()->Hooks()->ZEntitySceneContext_ClearScene->AddDetour(this, &ManualSave::OnClearScene);
    SDK()->Hooks()->ZApplicationEngineWin32_MainWindowProc->AddDetour(this, &ManualSave::WndProc);
}

void ManualSave::OnEngineInitialized() {
    m_Enabled = GameSave::Install() && SteamStorage::Install();

    if (!m_Enabled) {
        GameSave::Uninstall();
        return;
    }

    RefreshSlots();

    const ZMemberDelegate<ManualSave, void(const SGameUpdateEvent&)> s_Delegate(this, &ManualSave::OnFrameUpdate);
    SDK()->Globals()->GameLoopManager->RegisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdatePlayMode);
    m_FrameUpdateRegistered = true;

    // The main menu doesn't get play-mode updates, so it's handled here.
    const ZMemberDelegate<ManualSave, void(const SGameUpdateEvent&)> s_AlwaysDelegate(this, &ManualSave::OnAlwaysUpdate);
    SDK()->Globals()->GameLoopManager->RegisterFrameUpdate(s_AlwaysDelegate, 1, EUpdateMode::eUpdateAlways);
    m_AlwaysUpdateRegistered = true;
}

void ManualSave::OnAlwaysUpdate(const SGameUpdateEvent& p_UpdateEvent) {
    GameSave::OnAlwaysFrame();

    if (!GameSave::IsInMainMenu()) {
        return;
    }

    ProcessRequests();
    UpdateLoad(p_UpdateEvent.m_GameTimeDelta.ToSeconds());

    m_Busy = m_SavePhase != ESavePhase::Idle || m_LoadPhase != ELoadPhase::Idle;
}

void ManualSave::OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent) {
    if (!m_LoggedFirstFrame) {
        m_LoggedFirstFrame = true;
        Logger::Debug("[ManualSave] Frame updates running.");
    }

    GameSave::OnPlayModeFrame();

    // Main menu frames are OnAlwaysUpdate's.
    if (GameSave::IsInMainMenu()) {
        return;
    }

    ProcessRequests();
    UpdateSave();
    UpdateLoad(p_UpdateEvent.m_GameTimeDelta.ToSeconds());

    m_Busy = m_SavePhase != ESavePhase::Idle || m_LoadPhase != ELoadPhase::Idle;
}

void ManualSave::Enqueue(SRequest p_Request) {
    std::scoped_lock s_Lock(m_RequestMutex);
    m_Requests.push_back(std::move(p_Request));
}

void ManualSave::ProcessRequests() {
    std::vector<SRequest> s_Requests;

    {
        std::scoped_lock s_Lock(m_RequestMutex);
        s_Requests.swap(m_Requests);
    }

    for (const auto& s_Request : s_Requests) {
        switch (s_Request.m_Type) {
            case SRequest::EType::Save: StartSave(s_Request.m_SlotId, s_Request.m_Name); break;
            case SRequest::EType::Load: StartLoad(s_Request.m_SlotId); break;
            case SRequest::EType::Delete: DeleteSlot(s_Request.m_SlotId); break;
            case SRequest::EType::QuickSave: QuickSave(); break;
            case SRequest::EType::QuickLoad: QuickLoad(); break;
        }
    }
}

void ManualSave::StartSave(const std::string& p_SlotId, const std::string& p_Name) {
    if (m_SavePhase != ESavePhase::Idle || m_LoadPhase != ELoadPhase::Idle) {
        ShowToast("Busy, try again in a moment");
        return;
    }

    if (const auto s_Blocker = GameSave::GetManualSaveBlocker(); s_Blocker != GameSave::EBlocker::None) {
        Logger::Info("[ManualSave] Save refused: {}", GameSave::BlockerToString(s_Blocker));
        ShowToast(std::string("Can't save: ") + GameSave::BlockerToString(s_Blocker));
        return;
    }

    const auto s_SlotId = p_SlotId.empty() ? SaveSlots::NewId() : p_SlotId;

    m_PendingSave = {};
    m_PendingSave.m_Id = s_SlotId;
    m_PendingSave.m_Name = SanitizeName(p_Name.empty() ? "Save " + s_SlotId : p_Name);
    m_PendingSave.m_Timestamp = static_cast<int64_t>(std::time(nullptr));
    m_PendingSave.m_Checkpoint = GameSave::GetCheckpointName();
    m_PendingSave.m_HasMatrix = GetPlayerMatrix(m_PendingSave.m_Matrix);

    if (!m_PendingSave.m_HasMatrix) {
        ShowToast("Can't save: player not found");
        return;
    }

    // Everything the game writes for its save slot now goes to our folder.
    SteamStorage::SetRedirect(SaveSlots::FolderFor(s_SlotId));
    m_SlotSavesBeforeSave = GameSave::GetSlotSaveCount();

    if (!GameSave::RequestManualSave()) {
        SteamStorage::ClearRedirect();
        ShowToast("Can't save right now");
        return;
    }

    m_SavePhase = ESavePhase::WaitingForCapture;
    m_SaveFrames = 0;
    Logger::Info("[ManualSave] Saving to slot '{}' ({}).", s_SlotId, m_PendingSave.m_Name);
}

void ManualSave::UpdateSave() {
    switch (m_SavePhase) {
        case ESavePhase::Idle: return;

        case ESavePhase::WaitingForCapture:
            if (GameSave::IsSavePending()) {
                if (++m_SaveFrames < c_SaveTimeoutFrames) {
                    return;
                }

                // Hand the pending save back to the game's own rules; it will
                // go through (or not) like any vanilla spawnpoint save.
                const auto s_Reason = GameSave::BlockerToString(GameSave::GetManualSaveBlocker());
                GameSave::EndManualSave();
                SteamStorage::ClearRedirect();
                FinishSave(false, std::string("Save failed: ") + s_Reason);
                return;
            }

            GameSave::EndManualSave();

            if (GameSave::GetSlotSaveCount() == m_SlotSavesBeforeSave) {
                SteamStorage::ClearRedirect();
                FinishSave(false, "Save was cancelled by the game");
                return;
            }

            m_SavePhase = ESavePhase::WaitingForWrite;
            m_SaveDeadline = GetTickCount64() + c_IoTimeoutMs;
            return;

        case ESavePhase::WaitingForWrite: {
            constexpr auto c_AllFiles = SteamStorage::c_WroteIndex | SteamStorage::c_WroteData;

            if ((SteamStorage::GetRedirectedWrites() & c_AllFiles) == c_AllFiles) {
                SteamStorage::ClearRedirect();

                if (!SaveSlots::WriteInfo(m_PendingSave)) {
                    FinishSave(false, "Save failed: couldn't write slot info");
                    return;
                }

                const auto& s_Pos = m_PendingSave.m_Matrix.Trans;
                Logger::Info(
                    "[ManualSave] Saved slot '{}' at ({:.2f}, {:.2f}, {:.2f}), checkpoint {}.", m_PendingSave.m_Id, s_Pos.x, s_Pos.y, s_Pos.z,
                    m_PendingSave.m_Checkpoint
                );
                FinishSave(true, "Saved: " + m_PendingSave.m_Name);
                return;
            }

            if (GetTickCount64() > m_SaveDeadline) {
                SteamStorage::ClearRedirect();
                FinishSave(false, "Save failed: the game didn't write the files");
            }

            return;
        }
    }
}

// On an unknown ZKntSDK build the user agreed to try, the choice is saved only
// once a save or load has completed: that exercises nearly everything the mod
// uses in the SDK, so an incompatible build most likely crashed before getting
// here, and the user is asked again at the next launch.
void ManualSave::RememberSdkBuild() {
    const uint64_t s_SdkBuild = SdkCheck::AcceptedUnknownBuild();

    if (!s_SdkBuild || m_SdkBuildRemembered) {
        return;
    }

    m_SdkBuildRemembered = true;
    SetSettingUInt(c_SettingsSection, "acceptedsdkbuild", s_SdkBuild);
    Logger::Info("[ManualSave] ZKntSDK build {} works; won't ask about it again.", SdkCheck::DescribeBuild(s_SdkBuild));
}

void ManualSave::FinishSave(bool p_Success, const std::string& p_Message) {
    m_SavePhase = ESavePhase::Idle;
    GameSave::RequeueGameSave();

    if (p_Success) {
        RememberSdkBuild();
        RefreshSlots();
        ShowToast(p_Message);
    }
    else {
        Logger::Warn("[ManualSave] {}", p_Message);
        ShowToast(p_Message);
    }
}

void ManualSave::StartLoad(const std::string& p_SlotId) {
    if (m_SavePhase != ESavePhase::Idle || m_LoadPhase != ELoadPhase::Idle) {
        ShowToast("Busy, try again in a moment");
        return;
    }

    if (!GameSave::IsInGameplay() && !GameSave::IsInMainMenu()) {
        ShowToast("Can't load right now");
        return;
    }

    const auto s_Info = SaveSlots::Get(p_SlotId);

    if (!s_Info || !SaveSlots::HasSaveData(p_SlotId)) {
        ShowToast("No save in that slot yet");
        return;
    }

    m_LoadingSlot = *s_Info;
    m_LoadFromMenu = GameSave::IsInMainMenu();

    // Let the game's own loader read our files in place of its slot.
    SteamStorage::SetRedirect(SaveSlots::FolderFor(p_SlotId));
    GameSave::ResetSlotLoadState();

    if (!GameSave::RequestSlotLoad()) {
        SteamStorage::ClearRedirect();
        ShowToast("Can't load right now");
        return;
    }

    m_LoadPhase = ELoadPhase::WaitingForSlotData;
    m_LoadDeadline = GetTickCount64() + c_IoTimeoutMs;
    Logger::Info("[ManualSave] Loading slot '{}' ({}).", p_SlotId, m_LoadingSlot.m_Name);
}

void ManualSave::FailLoad(const std::string& p_Message) {
    SteamStorage::ClearRedirect();
    GameSave::ResetSlotLoadState();
    m_LoadPhase = ELoadPhase::Idle;
    Logger::Warn("[ManualSave] {}", p_Message);
    ShowToast(p_Message);
}

void ManualSave::UpdateLoad(float p_DeltaSeconds) {
    switch (m_LoadPhase) {
        case ELoadPhase::Idle: return;

        case ELoadPhase::WaitingForSlotData:
            switch (GameSave::GetSlotLoadState()) {
                case GameSave::ESlotLoad::Succeeded:
                    SteamStorage::ClearRedirect();
                    GameSave::ResetSlotLoadState();

                    // The slot's snapshot is now the live one; load it like the
                    // pause menu's "Retry", or the main menu's "Resume game".
                    m_SceneCleared = false;
                    m_LoadWaitSeconds = 0.f;
                    m_LoadPhase = ELoadPhase::WaitingForUnload;

                    if (m_LoadFromMenu ? !GameSave::ContinueFromSave() : !GameSave::RestartLastSpawnpoint()) {
                        FailLoad("Load failed: couldn't start the level");
                    }

                    return;

                case GameSave::ESlotLoad::Failed: FailLoad("Load failed: the game couldn't read the save"); return;

                default:
                    if (GetTickCount64() > m_LoadDeadline) {
                        FailLoad("Load failed: timed out reading the save");
                    }

                    return;
            }

        case ELoadPhase::WaitingForUnload:
            if (m_SceneCleared || !GameSave::IsInGameplay()) {
                m_LoadPhase = ELoadPhase::WaitingForGameplay;
                m_LoadWaitSeconds = 0.f;
            }

            return;

        case ELoadPhase::WaitingForGameplay: {
            SMatrix s_Unused;

            if (!GameSave::IsInGameplay() || !GetPlayerMatrix(s_Unused)) {
                m_LoadWaitSeconds = 0.f;
                return;
            }

            m_LoadWaitSeconds += p_DeltaSeconds;

            if (m_LoadWaitSeconds < m_TeleportDelaySeconds) {
                return;
            }

            m_LoadPhase = ELoadPhase::Idle;
            RememberSdkBuild();

            if (!m_RestorePosition || !m_LoadingSlot.m_HasMatrix) {
                Logger::Info("[ManualSave] Load complete (position not restored).");
                ShowToast("Loaded: " + m_LoadingSlot.m_Name + " (" + FormatTimestamp(m_LoadingSlot.m_Timestamp) + ")");
                return;
            }

            if (TeleportPlayer(m_LoadingSlot.m_Matrix)) {
                Logger::Info("[ManualSave] Load complete, position restored.");
                ShowToast("Loaded: " + m_LoadingSlot.m_Name + " (" + FormatTimestamp(m_LoadingSlot.m_Timestamp) + ")");
            }
            else {
                Logger::Warn("[ManualSave] Load complete, but restoring the position failed.");
                ShowToast("Loaded, but couldn't restore position");
            }

            return;
        }
    }
}

void ManualSave::QuickSave() {
    const auto s_Slots = SaveSlots::List();

    // First unused quick slot, otherwise overwrite the oldest one.
    std::string s_Target;
    int64_t s_OldestTimestamp = INT64_MAX;

    for (int i = 1; i <= m_QuickSaveSlots; ++i) {
        const auto s_Id = SaveSlots::QuickSlotId(i);
        const auto s_It = std::ranges::find(s_Slots, s_Id, &SSlotInfo::m_Id);

        if (s_It == s_Slots.end()) {
            s_Target = s_Id;
            break;
        }

        if (s_It->m_Timestamp < s_OldestTimestamp) {
            s_OldestTimestamp = s_It->m_Timestamp;
            s_Target = s_Id;
        }
    }

    StartSave(s_Target, "Quick save");
}

void ManualSave::QuickLoad() {
    // List() puts quick saves first, newest first.
    const auto s_Slots = SaveSlots::List();

    if (s_Slots.empty() || !SaveSlots::IsQuickSlot(s_Slots.front().m_Id)) {
        ShowToast("No quick save yet");
        return;
    }

    const auto& s_Newest = s_Slots.front();
    const auto s_Now = GetTickCount64();

    // Loading would throw away progress the game has saved since.
    if (SaveSlots::GetGameSaveTimestamp() > s_Newest.m_Timestamp && s_Now > m_QuickLoadConfirmUntil) {
        m_QuickLoadConfirmUntil = s_Now + c_QuickLoadConfirmMs;
        Logger::Info("[ManualSave] Game's own save is newer than quick save '{}'; asking for confirmation.", s_Newest.m_Id);
        ShowToast(
            "Your last checkpoint is newer than the latest quick save (" + FormatTimestamp(s_Newest.m_Timestamp)
                + ").\nPress quick load again to load it anyway.",
            c_QuickLoadConfirmMs
        );
        return;
    }

    m_QuickLoadConfirmUntil = 0;
    StartLoad(s_Newest.m_Id);
}

void ManualSave::DeleteSlot(const std::string& p_SlotId) {
    if (m_SavePhase != ESavePhase::Idle || m_LoadPhase != ELoadPhase::Idle) {
        ShowToast("Busy, try again in a moment");
        return;
    }

    SaveSlots::Delete(p_SlotId);
    RefreshSlots();
    Logger::Info("[ManualSave] Deleted slot '{}'.", p_SlotId);
    ShowToast("Save deleted");
}

void ManualSave::RefreshSlots() {
    auto s_Slots = SaveSlots::List();
    std::scoped_lock s_Lock(m_SlotsMutex);
    m_Slots = std::move(s_Slots);
}

bool ManualSave::GetPlayerMatrix(SMatrix& p_OutMatrix) const {
    const auto* s_LocalPlayerData = SDK()->Globals()->LocalPlayerData;

    if (!s_LocalPlayerData || !s_LocalPlayerData->m_pCharacterImpl) {
        return false;
    }

    const auto s_LocalPlayer = s_LocalPlayerData->m_pCharacterImpl->m_pCharacter;

    if (!s_LocalPlayer) {
        return false;
    }

    const auto s_PlayerSpatialEntity = s_LocalPlayer.m_entityRef.QueryInterface<ZSpatialEntity>();

    if (!s_PlayerSpatialEntity) {
        return false;
    }

    p_OutMatrix = s_PlayerSpatialEntity->GetObjectToWorldMatrix();
    return true;
}

bool ManualSave::EnsureTeleportEntities() {
    if (m_HumanoidTeleporter && m_TeleportTarget && m_LocalPlayerHumanoidGetter) {
        return true;
    }

    CleanupTeleportEntities();

    m_HumanoidTeleporter = TEntityRef<ZCLTeleportHumanoidEntity>::SpawnEntity(ResId<"[modules:/zclteleporthumanoidentity.class].entitytype">);
    m_TeleportTarget = TEntityRef<ZSpatialEntity>::SpawnEntity(ResId<"[modules:/zspatialentity.class].entitytype">);
    m_LocalPlayerHumanoidGetter =
        TEntityRef<ZCLGetLocalPlayerHumanoidCharacter>::SpawnEntity(ResId<"[modules:/zclgetlocalplayerhumanoidcharacter.class].entitytype">);

    if (!m_HumanoidTeleporter || !m_TeleportTarget || !m_LocalPlayerHumanoidGetter) {
        Logger::Error("[ManualSave] Failed to spawn teleport entities.");
        CleanupTeleportEntities();
        return false;
    }

    const auto s_HumanoidRef = TInterfaceRef<ITEntityRefValue<ZHumanoidCharacterEntity>>::FromEntityRef(m_LocalPlayerHumanoidGetter.m_entityRef);

    if (!s_HumanoidRef) {
        Logger::Error("[ManualSave] Failed to get ITEntityRefValue for player.");
        CleanupTeleportEntities();
        return false;
    }

    m_HumanoidTeleporter.m_entityRef.SetProperty("m_humanoid", s_HumanoidRef);
    m_HumanoidTeleporter.m_entityRef.SetProperty("m_targetSpatial", m_TeleportTarget);
    return true;
}

bool ManualSave::TeleportPlayer(const SMatrix& p_Matrix) {
    if (!EnsureTeleportEntities()) {
        return false;
    }

    m_TeleportTarget->SetObjectToWorldMatrixFromEditor(p_Matrix);
    m_HumanoidTeleporter.m_entityRef.SignalInputPin("Do");
    return true;
}

void ManualSave::CleanupTeleportEntities() {
    const auto s_DeleteEntity = [](auto* p_Ref) {
        if (*p_Ref) {
            SDK()->Functions()->ZEntityManager_DeleteEntity->Call(SDK()->Globals()->EntityManager, p_Ref->m_entityRef);
        }
        *p_Ref = {};
    };

    s_DeleteEntity(&m_HumanoidTeleporter);
    s_DeleteEntity(&m_TeleportTarget);
    s_DeleteEntity(&m_LocalPlayerHumanoidGetter);
}

void ManualSave::ShowToast(std::string p_Text, uint64_t p_DurationMs) {
    std::scoped_lock s_Lock(m_ToastMutex);
    m_ToastText = std::move(p_Text);
    m_ToastUntil = GetTickCount64() + p_DurationMs;
}

void ManualSave::OnDrawMenu(zknt::IImGuiRenderer* p_Renderer) {
    if (ImGui::Button(ICON_MD_SAVE " MANUAL SAVE")) {
        m_ShowWindow = !m_ShowWindow;
    }
}

void ManualSave::OnDrawUI(zknt::IImGuiRenderer* p_Renderer, bool p_HasFocus) {
    {
        std::scoped_lock s_Lock(m_ToastMutex);

        if (!m_ToastText.empty() && GetTickCount64() < m_ToastUntil) {
            ImGui::SetNextWindowPos(ImVec2(24.f, 24.f), ImGuiCond_Always);
            ImGui::SetNextWindowBgAlpha(0.6f);

            constexpr auto c_Flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings
                                     | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;

            if (ImGui::Begin("##ManualSaveToast", nullptr, c_Flags)) {
                ImGui::TextUnformatted(m_ToastText.c_str());
            }

            ImGui::End();
        }
    }

    m_UIHasFocus = p_HasFocus;

    // Only a fresh press: OnDrawUI doesn't run while the overlay is hidden,
    // and a press from back then shouldn't pop the window up later.
    if (const auto s_PressedAt = m_MenuKeyPressedAt.exchange(0); s_PressedAt != 0 && GetTickCount64() - s_PressedAt < 1000 && !p_HasFocus) {
        m_ShowWindow = true;
        m_OpenedByMenuKey = true;
        SDK()->RequestUIFocus();
        return; // Draw once the focus has taken effect.
    }

    if (m_OpenedByMenuKey) {
        if (!p_HasFocus) {
            m_OpenedByMenuKey = false; // Closed with ~.
        }
        else if (!m_ShowWindow || (ToImGuiKey(m_MenuKey) != ImGuiKey_None && ImGui::IsKeyPressed(ToImGuiKey(m_MenuKey), false))) {
            m_ShowWindow = false;
            m_OpenedByMenuKey = false;
            SDK()->ReleaseUIFocus();
            return;
        }
    }

    if (p_HasFocus && m_ShowWindow) {
        DrawWindow();
    }
}

void ManualSave::DrawWindow() {
    ImGui::SetNextWindowSize(ImVec2(640.f, 0.f), ImGuiCond_FirstUseEver);

    if (!ImGui::Begin(ICON_MD_SAVE " Manual Save", &m_ShowWindow)) {
        ImGui::End();
        return;
    }

    if (!m_Enabled) {
        ImGui::TextUnformatted("Inactive: this game version isn't supported. See ZKntSDK.log.");
        ImGui::End();
        return;
    }

    const bool s_InGameplay = GameSave::IsInGameplay();
    const bool s_InMainMenu = GameSave::IsInMainMenu();
    const bool s_CanAct = s_InGameplay && !m_Busy;
    const bool s_CanLoad = (s_InGameplay || s_InMainMenu) && !m_Busy;
    const bool s_CanDelete = !m_Busy;

    ImGui::Text("Status: %s", m_Busy ? "Working..." : GameSave::BlockerToString(GameSave::GetManualSaveBlocker()));
    ImGui::Separator();

    ImGui::BeginDisabled(!s_CanAct);

    if (ImGui::Button("Quick save (F5)")) {
        Enqueue({SRequest::EType::QuickSave, {}, {}});
    }

    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!s_CanLoad);

    if (ImGui::Button("Quick load (F9)")) {
        Enqueue({SRequest::EType::QuickLoad, {}, {}});
    }

    ImGui::EndDisabled();
    ImGui::BeginDisabled(!s_CanAct);

    ImGui::SetNextItemWidth(260.f);
    ImGui::InputTextWithHint("##NewSaveName", "New save name", m_NewSaveName, sizeof(m_NewSaveName));
    ImGui::SameLine();

    if (ImGui::Button("Save new")) {
        // The id is picked on the game thread, right before saving.
        Enqueue({SRequest::EType::Save, {}, m_NewSaveName});
        m_NewSaveName[0] = '\0';
    }

    ImGui::EndDisabled();

    std::vector<SSlotInfo> s_Slots;

    {
        std::scoped_lock s_Lock(m_SlotsMutex);
        s_Slots = m_Slots;
    }

    ImGui::Separator();

    if (s_Slots.empty()) {
        ImGui::TextUnformatted("No manual saves yet.");
    }
    else if (ImGui::BeginTable("##Slots", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 2.f);
        ImGui::TableSetupColumn("Checkpoint", ImGuiTableColumnFlags_WidthStretch, 2.f);
        ImGui::TableSetupColumn("Saved", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();

        for (const auto& s_Slot : s_Slots) {
            ImGui::PushID(s_Slot.m_Id.c_str());
            ImGui::TableNextRow();

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(s_Slot.m_Name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(s_Slot.m_Checkpoint.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(FormatTimestamp(s_Slot.m_Timestamp).c_str());

            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!s_CanLoad);

            if (ImGui::SmallButton("Load")) {
                Enqueue({SRequest::EType::Load, s_Slot.m_Id, {}});
            }

            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!s_CanAct);

            if (ImGui::SmallButton("Overwrite")) {
                Enqueue({SRequest::EType::Save, s_Slot.m_Id, s_Slot.m_Name});
            }

            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!s_CanDelete);

            if (m_ConfirmDeleteId == s_Slot.m_Id) {
                if (ImGui::SmallButton("Confirm delete")) {
                    Enqueue({SRequest::EType::Delete, s_Slot.m_Id, {}});
                    m_ConfirmDeleteId.clear();
                }
            }
            else if (ImGui::SmallButton("Delete")) {
                m_ConfirmDeleteId = s_Slot.m_Id;
            }

            ImGui::EndDisabled();
            ImGui::PopID();
        }

        ImGui::EndTable();
    }

    ImGui::Separator();

    if (ImGui::Checkbox("Restore exact position on load", &m_RestorePosition)) {
        SetSettingBool(c_SettingsSection, "restoreposition", m_RestorePosition);
    }

    ImGui::SetNextItemWidth(200.f);

    if (ImGui::SliderFloat("Teleport delay (s)", &m_TeleportDelaySeconds, 0.f, 5.f, "%.1f")) {
        SetSettingDouble(c_SettingsSection, "teleportdelayseconds", m_TeleportDelaySeconds);
    }

    if (ImGui::Checkbox("Ignore the game's save blockers (risky)", &m_IgnoreSaveBlockers)) {
        GameSave::SetIgnoreSaveBlockers(m_IgnoreSaveBlockers);
        SetSettingBool(c_SettingsSection, "ignoresaveblockers", m_IgnoreSaveBlockers);
    }

    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Some mission sections forbid mid-checkpoint saves. Saving there anyway\n"
            "usually works, but a save made mid-sequence may not reload cleanly."
        );
    }

    if (s_InMainMenu) {
        ImGui::TextDisabled("Main menu: loading a save starts it like 'Resume game'.");
    }
    else if (!s_InGameplay) {
        ImGui::TextDisabled("Saving and loading are only available during gameplay or in the main menu.");
    }

    ImGui::End();
}

DEFINE_PLUGIN_DETOUR(ManualSave, void, OnClearScene, ZEntitySceneContext* th, bool p_FullyUnloadScene) {
    m_SceneCleared = true;

    // Don't trust the teleport helpers across a scene reload; respawn them on
    // next use. (If they did survive, this only leaks three tiny entities.)
    m_HumanoidTeleporter = {};
    m_TeleportTarget = {};
    m_LocalPlayerHumanoidGetter = {};

    return HookResult<void>(HookAction::Continue());
}

DEFINE_PLUGIN_DETOUR(ManualSave, LRESULT, WndProc, ZApplicationEngineWin32* th, HWND p_Hwnd, UINT p_Message, WPARAM p_Wparam, LPARAM p_Lparam) {
    // Bit 30 of lParam is set for auto-repeat while the key is held. Requests
    // only run in gameplay and main menu frames, so don't queue them elsewhere
    // (e.g. during loading screens), and saving needs gameplay.
    if (m_Enabled && p_Message == WM_KEYDOWN && (p_Lparam & (1 << 30)) == 0) {
        const bool s_InGameplay = GameSave::IsInGameplay();

        if (p_Wparam == static_cast<WPARAM>(m_QuickSaveKey) && s_InGameplay) {
            Logger::Debug("[ManualSave] Quick save key pressed.");
            Enqueue({SRequest::EType::QuickSave, {}, {}});
        }
        else if (p_Wparam == static_cast<WPARAM>(m_QuickLoadKey) && (s_InGameplay || GameSave::IsInMainMenu())) {
            Logger::Debug("[ManualSave] Quick load key pressed.");
            Enqueue({SRequest::EType::QuickLoad, {}, {}});
        }
        else if (p_Wparam == static_cast<WPARAM>(m_MenuKey) && !m_UIHasFocus) {
            m_MenuKeyPressedAt = GetTickCount64();
        }
    }

    return {HookAction::Continue()};
}

// DEFINE_ZKNT_PLUGIN(ManualSave), plus the SDK build check before anything
// touches the SDK. Declining leaves the plugin unregistered, which the SDK
// treats as a failed load: it logs it and unloads the DLL.
static ManualSave* g_ManualSave_Instance = nullptr;

ManualSave* Plugin() {
    return g_ManualSave_Instance;
}

extern "C" __declspec(dllexport) int cr_main(struct cr_plugin* p_Ctx, enum cr_op p_Op) {
    auto* s_Services = static_cast<knt::mod::HostServices*>(p_Ctx && p_Ctx->userdata ? p_Ctx->userdata : nullptr);

    switch (p_Op) {
    case CR_LOAD:
        // RegisterPlugin points into the SDK DLL; it identifies the SDK build.
        if (!g_ManualSave_Instance
            && !SdkCheck::ConfirmLoad(s_Services ? reinterpret_cast<const void*>(s_Services->RegisterPlugin) : nullptr)) {
            return 0;
        }

        // Publish the SDK pointer into this DLL's slot so SDK() works everywhere.
        if (s_Services) {
            SetSDK(s_Services->m_SDK);
        }

        if (!g_ManualSave_Instance) {
            g_ManualSave_Instance = new ManualSave();
        }

        if (s_Services && s_Services->RegisterPlugin) {
            s_Services->RegisterPlugin(&g_ManualSave_Instance, g_ManualSave_Instance);
        }

        return 0;
    case CR_UNLOAD:
    case CR_CLOSE:
        if (!g_ManualSave_Instance) {
            return 0; // Never loaded (declined at the SDK check).
        }

        if (s_Services && s_Services->UnregisterPlugin) {
            s_Services->UnregisterPlugin(&g_ManualSave_Instance);
        }

        delete g_ManualSave_Instance;
        g_ManualSave_Instance = nullptr;
        SetSDK(nullptr);
        return 0;
    default:
        return 0;
    }
}
