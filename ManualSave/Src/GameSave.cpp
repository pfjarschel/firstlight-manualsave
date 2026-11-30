#include "GameSave.hpp"
#include "Signatures.hpp"

#include <atomic>
#include <cstring>
#include <string_view>

#include <Windows.h>
#include <MinHook.h>

#include <Logging.hpp>

namespace {
    // Game addresses, resolved from signatures at Install().
    struct SAddresses {
        uintptr_t m_GameManager = 0;     // g_ZKntGameManager
        uintptr_t m_GameManagerVtbl = 0;
        uintptr_t m_GameState = 0;       // g_ZKntGameManager+0x8f8
        uintptr_t m_ActiveCheckpoint = 0; // ZKntGameProgressionManager+0x60
        uintptr_t m_SaveBlocker = 0;      // ZKntGameProgressionManager+0x1b8
        uintptr_t m_GameplayWorldState = 0;
        uintptr_t m_InvalidPlayerId1 = 0;
        uintptr_t m_InvalidPlayerId2 = 0;
        uintptr_t m_DynamicObjectType = 0; // STypeID of ZDynamicObject
        uintptr_t m_EmptyVariant = 0;      // Shared empty ZVariant

        uintptr_t m_RequestSpawnpointSave = 0; // ZKntGameState::RequestSpawnpointSave
        // Game command handler that calls ZKntGameManager::RestartLastSpawnpoint
        // with a no-op completion callback (the engine invokes the callback, so
        // an empty std::function would be fatal).
        uintptr_t m_RestartLastSpawnpointCmd = 0;
        // Game command handler that calls ZKntGameManager::LoadFromSave (what the
        // menu's "Resume game" does) with a no-op callback, when given no arguments.
        uintptr_t m_ContinueFromSaveCmd = 0;
        uintptr_t m_CheckCanSaveNow = 0;
        uintptr_t m_CaptureSnapshot = 0;   // ZKntGameState::CaptureSnapshot
        uintptr_t m_SaveCurrentSlot = 0;   // ZKntGameManager::SaveCurrentSlot
        uintptr_t m_IsPlayerInUnsafeActionState = 0;
        uintptr_t m_LoadSlot = 0;          // ZKntGameSave::LoadSlot
        uintptr_t m_SetFromSave = 0;       // ZKntGameState::SetFromSave
        uintptr_t m_VariantAssign = 0;     // ZVariant::Assign(type, data)
        uintptr_t m_VariantDestroy = 0;    // ZVariant::~ZVariant
    };

    SAddresses g_Addresses;

    // ZKntGameManager
    constexpr size_t c_GameManager_GameState = 0x8f8;
    constexpr size_t c_GameManager_CurrentSlot = 0x910;
    constexpr size_t c_GameManager_GameSave = 0xca0;
    constexpr size_t c_GameManager_State = 0xdec;
    constexpr size_t c_GameManager_LoadMode = 0xdf4; // Mode of the last LoadSceneAndCheckpoint.
    constexpr uint32_t c_LoadMode_None = 0;          // Nothing loaded since launch (main menu, or a new game).
    constexpr uint32_t c_LoadMode_Frontend = 4;      // Main menu, after leaving a mission.
    constexpr uint32_t c_GameManagerState_Gameplay = 13;

    // ZKntGameState
    constexpr size_t c_GameState_Spawnpoint = 0x20;      // ZVariant
    constexpr size_t c_GameState_CheckpointName = 0xe0;  // ZString
    constexpr size_t c_GameState_Enabled = 0x260;
    constexpr size_t c_GameState_Blocked = 0x261;
    constexpr size_t c_GameState_PendingSave = 0x262;
    constexpr uint8_t c_PendingSave_Spawnpoint = 0;
    constexpr uint8_t c_PendingSave_CheckpointStart = 1;
    constexpr uint8_t c_PendingSave_None = 2;

    // ZKntCheckpointEntity
    constexpr size_t c_Checkpoint_State = 0x170;
    constexpr uint32_t c_CheckpointState_Active = 2;

    // Gameplay world state
    constexpr size_t c_World_PlayerStateMgr = 0x10;
    constexpr size_t c_World_AiCombatMgr = 0x38;
    constexpr size_t c_PlayerStateMgr_PlayerId1 = 0x30;
    constexpr size_t c_PlayerStateMgr_PlayerId2 = 0x34;
    constexpr size_t c_AiCombatMgr_CombatActorsBegin = 0xc68;
    constexpr size_t c_AiCombatMgr_CombatActorsEnd = 0xc70;

    struct SVariant {
        void* m_Type = nullptr;
        void* m_Data = nullptr;
    };

    // ZDynamicObject member: ZString key followed by its ZVariant value.
    struct SDynamicObjectEntry {
        uint32_t m_KeySize; // Low 30 bits are the length.
        uint32_t m_Pad;
        const char* m_Key;
        SVariant m_Value;
    };

    struct SDynamicObjectData {
        SDynamicObjectEntry* m_Begin;
        SDynamicObjectEntry* m_End;
    };

    // ZDelegate as stored by the engine. With a null object, the static
    // function is called directly as fn(slot, success, const ZVariant&).
    using SlotLoadedCallback_t = void (*)(uint8_t p_Slot, bool p_Success, const SVariant* p_Data);

    struct SDelegate {
        void* m_MemberFunction = nullptr;
        int64_t m_ThisAdjust = 0;
        SlotLoadedCallback_t m_StaticFunction = nullptr;
        void* m_Object = nullptr;
    };

    using CheckCanSaveNow_t = int (*)();
    using CaptureSnapshot_t = void* (*)(void* p_GameState, void* p_OutVariant, bool p_IsCheckpointStart, bool p_Extra);
    using SaveCurrentSlot_t = void (*)(void* p_GameManager);
    using RequestSpawnpointSave_t = void (*)(void* p_GameState);
    using RestartLastSpawnpointCmd_t = void (*)();

    // TArray<ZString> of command arguments; empty here.
    struct SCommandArgs {
        void* m_Begin = nullptr;
        void* m_End = nullptr;
        void* m_CapacityEnd = nullptr;
    };

    using ContinueFromSaveCmd_t = int32_t (*)(void* p_Context, const SCommandArgs* p_Args);
    using IsPlayerInUnsafeActionState_t = bool (*)(uint32_t p_PlayerId1, uint32_t p_PlayerId2, void* p_PlayerStateMgr);
    using LoadSlot_t = void (*)(void* p_GameSave, uint8_t p_Slot, const SDelegate* p_Callback);
    using SetFromSave_t = void (*)(void* p_GameState, const SVariant* p_Spawnpoint, const SVariant* p_Checkpoint, uint8_t p_Slot);
    using VariantAssign_t = void (*)(SVariant* p_Dest, void* p_Type, void* p_Data);
    using VariantDestroy_t = void (*)(SVariant* p_Variant);

    bool g_Installed = false;
    std::atomic<bool> g_ManualSaveActive = false;
    std::atomic<bool> g_IgnoreSaveBlockers = false;

    // Play-mode updates don't run in the main menu, which tells it apart from
    // a new game that also hasn't been loaded with a mode yet. Counted in
    // always-update frames; 0 = no play-mode frame yet.
    constexpr uint64_t c_PlayModeGraceFrames = 5;
    std::atomic<uint64_t> g_AlwaysFrames = 0;
    std::atomic<uint64_t> g_LastPlayModeFrame = 0;

    bool IsPlayModeRunning() {
        const auto s_Last = g_LastPlayModeFrame.load();
        return s_Last != 0 && g_AlwaysFrames.load() + 1 - s_Last <= c_PlayModeGraceFrames;
    }

    // The game had its own spawnpoint save queued (waiting for its stricter
    // rules) when the manual save took it over; queue it again afterwards.
    bool g_RequeueGameSave = false;
    CheckCanSaveNow_t g_OriginalCheckCanSaveNow = nullptr;
    CaptureSnapshot_t g_OriginalCaptureSnapshot = nullptr;
    SaveCurrentSlot_t g_OriginalSaveCurrentSlot = nullptr;
    std::atomic<uint32_t> g_CaptureCount = 0;
    std::atomic<uint32_t> g_SlotSaveCount = 0;

    // Live Spawnpoint snapshot from before a manual save (game thread only).
    SVariant g_SpawnpointBackup;
    bool g_HasSpawnpointBackup = false;

    std::atomic<GameSave::ESlotLoad> g_SlotLoadState = GameSave::ESlotLoad::Idle;

    template<typename T> T As(uintptr_t p_Address) {
        return reinterpret_cast<T>(p_Address);
    }

    template<typename T> T Read(uintptr_t p_Address) {
        T s_Value;
        std::memcpy(&s_Value, reinterpret_cast<const void*>(p_Address), sizeof(T));
        return s_Value;
    }

    void CopyVariant(SVariant* p_Dest, const SVariant& p_Source) {
        As<VariantAssign_t>(g_Addresses.m_VariantAssign)(p_Dest, p_Source.m_Type, p_Source.m_Data);
    }

    void DestroyVariant(SVariant* p_Variant) {
        As<VariantDestroy_t>(g_Addresses.m_VariantDestroy)(p_Variant);
        *p_Variant = {};
    }

    SVariant* LiveSpawnpoint() {
        return reinterpret_cast<SVariant*>(g_Addresses.m_GameState + c_GameState_Spawnpoint);
    }

    void RestoreSpawnpointBackup() {
        if (!g_HasSpawnpointBackup) {
            return;
        }

        CopyVariant(LiveSpawnpoint(), g_SpawnpointBackup);
        DestroyVariant(&g_SpawnpointBackup);
        g_HasSpawnpointBackup = false;
    }

    const SVariant* FindMember(const SVariant& p_Object, std::string_view p_Key) {
        if (p_Object.m_Type != As<void*>(g_Addresses.m_DynamicObjectType) || !p_Object.m_Data) {
            return nullptr;
        }

        const auto* s_Data = static_cast<const SDynamicObjectData*>(p_Object.m_Data);

        for (auto* s_Entry = s_Data->m_Begin; s_Entry != s_Data->m_End; ++s_Entry) {
            const std::string_view s_Key(s_Entry->m_Key, s_Entry->m_KeySize & 0x3fffffff);

            if (s_Key == p_Key) {
                return &s_Entry->m_Value;
            }
        }

        return nullptr;
    }

    void OnSlotLoaded(uint8_t p_Slot, bool p_Success, const SVariant* p_Data) {
        const SVariant* s_Spawnpoint = p_Success && p_Data ? FindMember(*p_Data, "Spawnpoint") : nullptr;

        if (!s_Spawnpoint) {
            Logger::Error("[ManualSave] Slot load failed (success={}, has data={}).", p_Success, p_Data != nullptr);
            g_SlotLoadState = GameSave::ESlotLoad::Failed;
            return;
        }

        const SVariant* s_Checkpoint = FindMember(*p_Data, "Checkpoint");

        if (!s_Checkpoint) {
            s_Checkpoint = As<const SVariant*>(g_Addresses.m_EmptyVariant);
        }

        // Same as the game's own slot-loaded handler: install the snapshot
        // (and its checkpoint, scene, difficulty, ...) into ZKntGameState.
        As<SetFromSave_t>(g_Addresses.m_SetFromSave)(As<void*>(g_Addresses.m_GameState), s_Spawnpoint, s_Checkpoint, p_Slot);
        g_SlotLoadState = GameSave::ESlotLoad::Succeeded;
    }

    uintptr_t GameManager() {
        const auto s_GameManager = g_Addresses.m_GameManager;

        if (Read<uintptr_t>(s_GameManager) != g_Addresses.m_GameManagerVtbl) {
            return 0;
        }

        return s_GameManager;
    }

    // Mirrors the player/combat part of CheckCanSaveNow (codes 2-4), without
    // the spawnpoint-volume (1) and trespassing (5) restrictions.
    GameSave::EBlocker GetPlayerBlocker() {
        const auto s_World = Read<uintptr_t>(g_Addresses.m_GameplayWorldState);

        if (!s_World) {
            return GameSave::EBlocker::PlayerInvalid;
        }

        const auto s_PlayerStateMgr = Read<uintptr_t>(s_World + c_World_PlayerStateMgr);
        const auto s_AiCombatMgr = Read<uintptr_t>(s_World + c_World_AiCombatMgr);

        if (!s_PlayerStateMgr || !s_AiCombatMgr) {
            return GameSave::EBlocker::PlayerInvalid;
        }

        const auto s_PlayerId1 = Read<uint32_t>(s_PlayerStateMgr + c_PlayerStateMgr_PlayerId1);
        const auto s_PlayerId2 = Read<uint32_t>(s_PlayerStateMgr + c_PlayerStateMgr_PlayerId2);

        if (s_PlayerId1 == Read<uint32_t>(g_Addresses.m_InvalidPlayerId1) || s_PlayerId2 == Read<uint32_t>(g_Addresses.m_InvalidPlayerId2)) {
            return GameSave::EBlocker::PlayerInvalid;
        }

        const auto s_IsUnsafe = As<IsPlayerInUnsafeActionState_t>(g_Addresses.m_IsPlayerInUnsafeActionState);

        if (s_IsUnsafe(s_PlayerId1, s_PlayerId2, reinterpret_cast<void*>(s_PlayerStateMgr))) {
            return GameSave::EBlocker::PlayerBusy;
        }

        const auto s_CombatBegin = Read<uintptr_t>(s_AiCombatMgr + c_AiCombatMgr_CombatActorsBegin);
        const auto s_CombatEnd = Read<uintptr_t>(s_AiCombatMgr + c_AiCombatMgr_CombatActorsEnd);

        if (s_CombatEnd != s_CombatBegin) {
            return GameSave::EBlocker::InCombat;
        }

        return GameSave::EBlocker::None;
    }

    int CheckCanSaveNowDetour() {
        if (!g_ManualSaveActive) {
            return g_OriginalCheckCanSaveNow();
        }

        switch (GetPlayerBlocker()) {
            case GameSave::EBlocker::None: return 0;
            case GameSave::EBlocker::PlayerBusy: return 3;
            case GameSave::EBlocker::InCombat: return 4;
            default: return 2;
        }
    }

    void* CaptureSnapshotDetour(void* p_GameState, void* p_OutVariant, bool p_IsCheckpointStart, bool p_Extra) {
        ++g_CaptureCount;
        return g_OriginalCaptureSnapshot(p_GameState, p_OutVariant, p_IsCheckpointStart, p_Extra);
    }

    void SaveCurrentSlotDetour(void* p_GameManager) {
        ++g_SlotSaveCount;
        g_OriginalSaveCurrentSlot(p_GameManager);

        // The save request now holds its own copy of the slot data, so the
        // live snapshot can go back to what it was before the manual save.
        if (g_ManualSaveActive) {
            RestoreSpawnpointBackup();
        }
    }

    struct SHook {
        const uintptr_t* m_Address;
        const char* m_Name;
        void* m_Detour;
        void** m_Original;
    };

    const SHook c_Hooks[] = {
        {&g_Addresses.m_CheckCanSaveNow, "CheckCanSaveNow", reinterpret_cast<void*>(&CheckCanSaveNowDetour), reinterpret_cast<void**>(&g_OriginalCheckCanSaveNow)},
        {&g_Addresses.m_CaptureSnapshot, "CaptureSnapshot", reinterpret_cast<void*>(&CaptureSnapshotDetour), reinterpret_cast<void**>(&g_OriginalCaptureSnapshot)},
        {&g_Addresses.m_SaveCurrentSlot, "SaveCurrentSlot", reinterpret_cast<void*>(&SaveCurrentSlotDetour), reinterpret_cast<void**>(&g_OriginalSaveCurrentSlot)},
    };
}

const char* GameSave::BlockerToString(EBlocker p_Blocker) {
    switch (p_Blocker) {
        case EBlocker::None: return "OK";
        case EBlocker::NotInstalled: return "Mod is inactive (unsupported game version?)";
        case EBlocker::NotInGameplay: return "Not in gameplay";
        case EBlocker::SaveInProgress: return "A save is already in progress";
        case EBlocker::SavingDisabled: return "Saving is disabled right now";
        case EBlocker::BlockedByLevel: return "The game blocks saving here (see 'Ignore save blockers')";
        case EBlocker::NoActiveCheckpoint: return "No active checkpoint";
        case EBlocker::PlayerInvalid: return "Player not available";
        case EBlocker::PlayerBusy: return "Bond is busy (in an action/animation)";
        case EBlocker::InCombat: return "Can't save during combat";
    }

    return "Unknown";
}

bool GameSave::Install() {
    if (g_Installed) {
        return true;
    }

    const auto s_Resolved = Signatures::ResolveAll();

    if (!s_Resolved) {
        Logger::Error("[ManualSave] Unsupported game version (see the signature errors above), disabling.");
        return false;
    }

    const auto& s_Get = [&](const char* p_Name) { return s_Resolved->at(p_Name); };

    g_Addresses.m_GameManager = s_Get("GameManager");
    g_Addresses.m_GameManagerVtbl = s_Get("GameManagerVtbl");
    g_Addresses.m_GameState = g_Addresses.m_GameManager + c_GameManager_GameState;
    g_Addresses.m_ActiveCheckpoint = s_Get("ActiveCheckpoint");
    g_Addresses.m_SaveBlocker = s_Get("SaveBlocker");
    g_Addresses.m_GameplayWorldState = s_Get("GameplayWorldState");
    g_Addresses.m_InvalidPlayerId1 = s_Get("InvalidPlayerId1");
    g_Addresses.m_InvalidPlayerId2 = s_Get("InvalidPlayerId2");
    g_Addresses.m_DynamicObjectType = s_Get("DynamicObjectType");
    g_Addresses.m_EmptyVariant = s_Get("EmptyVariant");
    g_Addresses.m_RequestSpawnpointSave = s_Get("RequestSpawnpointSave");
    g_Addresses.m_RestartLastSpawnpointCmd = s_Get("RestartLastSpawnpointCmd");
    g_Addresses.m_ContinueFromSaveCmd = s_Get("ContinueFromSaveCmd");
    g_Addresses.m_CheckCanSaveNow = s_Get("CheckCanSaveNow");
    g_Addresses.m_CaptureSnapshot = s_Get("CaptureSnapshot");
    g_Addresses.m_SaveCurrentSlot = s_Get("SaveCurrentSlot");
    g_Addresses.m_IsPlayerInUnsafeActionState = s_Get("IsPlayerInUnsafeActionState");
    g_Addresses.m_LoadSlot = s_Get("LoadSlot");
    g_Addresses.m_SetFromSave = s_Get("SetFromSave");
    g_Addresses.m_VariantAssign = s_Get("VariantAssign");
    g_Addresses.m_VariantDestroy = s_Get("VariantDestroy");

    if (const auto s_Status = MH_Initialize(); s_Status != MH_OK && s_Status != MH_ERROR_ALREADY_INITIALIZED) {
        Logger::Error("[ManualSave] MH_Initialize failed: {}", MH_StatusToString(s_Status));
        return false;
    }

    for (const auto& s_Hook : c_Hooks) {
        if (const auto s_Status = MH_CreateHook(reinterpret_cast<void*>(*s_Hook.m_Address), s_Hook.m_Detour, s_Hook.m_Original);
            s_Status != MH_OK) {
            Logger::Error("[ManualSave] Failed to hook {}: {}", s_Hook.m_Name, MH_StatusToString(s_Status));
            MH_Uninitialize();
            return false;
        }
    }

    if (const auto s_Status = MH_EnableHook(MH_ALL_HOOKS); s_Status != MH_OK) {
        Logger::Error("[ManualSave] Failed to enable hooks: {}", MH_StatusToString(s_Status));
        MH_Uninitialize();
        return false;
    }

    g_Installed = true;
    Logger::Info("[ManualSave] Installed (game manager at {:#x}).", g_Addresses.m_GameManager);
    return true;
}

void GameSave::Uninstall() {
    if (!g_Installed) {
        return;
    }

    // Uninitialize also removes every hook we created.
    MH_DisableHook(MH_ALL_HOOKS);
    MH_Uninitialize();
    g_Installed = false;
}

bool GameSave::IsInstalled() {
    return g_Installed;
}

uint32_t GameSave::GetGameManagerState() {
    const auto s_GameManager = g_Installed ? GameManager() : 0;
    return s_GameManager ? Read<uint32_t>(s_GameManager + c_GameManager_State) : 0;
}

void GameSave::OnAlwaysFrame() {
    ++g_AlwaysFrames;
}

void GameSave::OnPlayModeFrame() {
    g_LastPlayModeFrame = g_AlwaysFrames.load() + 1;
}

bool GameSave::IsInGameplay() {
    const auto s_GameManager = g_Installed ? GameManager() : 0;
    return s_GameManager && Read<uint32_t>(s_GameManager + c_GameManager_State) == c_GameManagerState_Gameplay && !IsInMainMenu();
}

bool GameSave::IsInMainMenu() {
    const auto s_GameManager = g_Installed ? GameManager() : 0;

    if (!s_GameManager || Read<uint32_t>(s_GameManager + c_GameManager_State) != c_GameManagerState_Gameplay) {
        return false;
    }

    const auto s_LoadMode = Read<uint32_t>(s_GameManager + c_GameManager_LoadMode);
    return s_LoadMode == c_LoadMode_Frontend || (s_LoadMode == c_LoadMode_None && !IsPlayModeRunning());
}

bool GameSave::ContinueFromSave() {
    if (!g_Installed || !GameManager()) {
        return false;
    }

    const SCommandArgs s_NoArgs;
    return As<ContinueFromSaveCmd_t>(g_Addresses.m_ContinueFromSaveCmd)(nullptr, &s_NoArgs) == 0;
}

GameSave::EBlocker GameSave::GetManualSaveBlocker() {
    if (!g_Installed || !GameManager()) {
        return EBlocker::NotInstalled;
    }

    if (!IsInGameplay()) {
        return EBlocker::NotInGameplay;
    }

    const auto s_GameState = g_Addresses.m_GameState;

    if (!Read<uint8_t>(s_GameState + c_GameState_Enabled)) {
        return EBlocker::SavingDisabled;
    }

    if (Read<uint8_t>(s_GameState + c_GameState_Blocked) && !g_IgnoreSaveBlockers) {
        return EBlocker::BlockedByLevel;
    }

    // A queued spawnpoint save is fine: the manual save takes it over. A
    // checkpoint-start capture is a different kind of save; leave it alone.
    if (Read<uint8_t>(s_GameState + c_GameState_PendingSave) == c_PendingSave_CheckpointStart) {
        return EBlocker::SaveInProgress;
    }

    if (Read<uint8_t>(g_Addresses.m_SaveBlocker)) {
        return EBlocker::SavingDisabled;
    }

    const auto s_ActiveCheckpoint = Read<uintptr_t>(g_Addresses.m_ActiveCheckpoint);

    if (!s_ActiveCheckpoint || Read<uint32_t>(s_ActiveCheckpoint + c_Checkpoint_State) != c_CheckpointState_Active) {
        return EBlocker::NoActiveCheckpoint;
    }

    return GetPlayerBlocker();
}

bool GameSave::RequestManualSave() {
    if (GetManualSaveBlocker() != EBlocker::None) {
        return false;
    }

    if (g_HasSpawnpointBackup) {
        DestroyVariant(&g_SpawnpointBackup);
    }

    CopyVariant(&g_SpawnpointBackup, *LiveSpawnpoint());
    g_HasSpawnpointBackup = true;

    g_ManualSaveActive = true;

    // If the game already has a spawnpoint save queued, its save tick is
    // registered and will pick up our relaxed rules on the next frame.
    g_RequeueGameSave = Read<uint8_t>(g_Addresses.m_GameState + c_GameState_PendingSave) == c_PendingSave_Spawnpoint;

    if (g_RequeueGameSave) {
        Logger::Info("[ManualSave] Taking over the game's queued spawnpoint save.");
    }
    else {
        // RequestSpawnpointSave is the only place that checks the level's save
        // blocker, so lifting it just for this call is enough.
        auto* s_Blocked = As<uint8_t*>(g_Addresses.m_GameState + c_GameState_Blocked);
        const auto s_WasBlocked = *s_Blocked;

        if (s_WasBlocked) {
            Logger::Info("[ManualSave] Ignoring the level's save blocker.");
            *s_Blocked = 0;
        }

        As<RequestSpawnpointSave_t>(g_Addresses.m_RequestSpawnpointSave)(As<void*>(g_Addresses.m_GameState));
        *s_Blocked = s_WasBlocked;
    }

    return true;
}

void GameSave::SetIgnoreSaveBlockers(bool p_Ignore) {
    g_IgnoreSaveBlockers = p_Ignore;
}

bool GameSave::IsSavePending() {
    return g_Installed && Read<uint8_t>(g_Addresses.m_GameState + c_GameState_PendingSave) != c_PendingSave_None;
}

void GameSave::EndManualSave() {
    g_ManualSaveActive = false;

    // Normally already restored by SaveCurrentSlotDetour; this covers saves
    // the game cancelled or never ran.
    RestoreSpawnpointBackup();
}

void GameSave::RequeueGameSave() {
    // If it's still pending (e.g. after a timeout) it never stopped being queued.
    if (g_RequeueGameSave && g_Installed && !IsSavePending()) {
        Logger::Info("[ManualSave] Re-queueing the game's own spawnpoint save.");
        As<RequestSpawnpointSave_t>(g_Addresses.m_RequestSpawnpointSave)(As<void*>(g_Addresses.m_GameState));
    }

    g_RequeueGameSave = false;
}

uint32_t GameSave::GetCaptureCount() {
    return g_CaptureCount;
}

uint32_t GameSave::GetSlotSaveCount() {
    return g_SlotSaveCount;
}

bool GameSave::RestartLastSpawnpoint() {
    if (!g_Installed || !GameManager()) {
        return false;
    }

    As<RestartLastSpawnpointCmd_t>(g_Addresses.m_RestartLastSpawnpointCmd)();
    return true;
}

bool GameSave::RequestSlotLoad() {
    const auto s_GameManager = g_Installed ? GameManager() : 0;

    if (!s_GameManager) {
        return false;
    }

    g_SlotLoadState = ESlotLoad::Pending;

    // LoadSlot copies the delegate, so a local is fine. It may also call it
    // synchronously (e.g. when the slot has no data).
    SDelegate s_Callback;
    s_Callback.m_StaticFunction = &OnSlotLoaded;

    const auto s_Slot = Read<uint8_t>(s_GameManager + c_GameManager_CurrentSlot);
    As<LoadSlot_t>(g_Addresses.m_LoadSlot)(reinterpret_cast<void*>(s_GameManager + c_GameManager_GameSave), s_Slot, &s_Callback);
    return true;
}

GameSave::ESlotLoad GameSave::GetSlotLoadState() {
    return g_SlotLoadState;
}

void GameSave::ResetSlotLoadState() {
    g_SlotLoadState = ESlotLoad::Idle;
}

std::string GameSave::GetCheckpointName() {
    if (!g_Installed) {
        return {};
    }

    const auto s_Name = g_Addresses.m_GameState + c_GameState_CheckpointName;
    const auto s_Size = Read<uint32_t>(s_Name) & 0x3fffffff;
    const auto* s_Chars = Read<const char*>(s_Name + 8);
    return s_Chars ? std::string(s_Chars, s_Size) : std::string();
}
