#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <IPluginInterface.hpp>

#include <Glacier/ZHumanoid.hpp>
#include <Glacier/ZMath.hpp>
#include <Glacier/ZPlayer.hpp>
#include <Glacier/ZSpatialEntity.hpp>

#include "SaveSlots.hpp"

class ZApplicationEngineWin32;

class ManualSave : public zknt::IPluginInterface {
  public:
    ~ManualSave() override;

    void Init() override;
    void OnEngineInitialized() override;
    void OnDrawMenu(zknt::IImGuiRenderer* p_Renderer) override;
    void OnDrawUI(zknt::IImGuiRenderer* p_Renderer, bool p_HasFocus) override;

  private:
    enum class ESavePhase {
        Idle,
        WaitingForCapture,
        WaitingForWrite,
    };

    enum class ELoadPhase {
        Idle,
        WaitingForSlotData,
        WaitingForUnload,
        WaitingForGameplay,
    };

    // Queued from the UI (render thread) or window proc, run on the game thread.
    struct SRequest {
        enum class EType {
            Save,
            Load,
            Delete,
            QuickSave,
            QuickLoad,
        };

        EType m_Type;
        std::string m_SlotId;
        std::string m_Name;
    };

    void OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent);
    void OnAlwaysUpdate(const SGameUpdateEvent& p_UpdateEvent);
    void Enqueue(SRequest p_Request);
    void ProcessRequests();

    void StartSave(const std::string& p_SlotId, const std::string& p_Name);
    void UpdateSave();
    void FinishSave(bool p_Success, const std::string& p_Message);
    void RememberSdkBuild();

    void StartLoad(const std::string& p_SlotId);
    void UpdateLoad(float p_DeltaSeconds);
    void FailLoad(const std::string& p_Message);

    void QuickSave();
    void QuickLoad();

    void DeleteSlot(const std::string& p_SlotId);
    void RefreshSlots();

    bool GetPlayerMatrix(SMatrix& p_OutMatrix) const;
    bool EnsureTeleportEntities();
    bool TeleportPlayer(const SMatrix& p_Matrix);
    void CleanupTeleportEntities();

    void ShowToast(std::string p_Text, uint64_t p_DurationMs = 3000);
    void DrawWindow();

    DECLARE_PLUGIN_DETOUR(ManualSave, void, OnClearScene, ZEntitySceneContext*, bool);
    DECLARE_PLUGIN_DETOUR(ManualSave, LRESULT, WndProc, ZApplicationEngineWin32*, HWND, UINT, WPARAM, LPARAM);

    bool m_FrameUpdateRegistered = false;
    bool m_AlwaysUpdateRegistered = false;
    bool m_LoggedFirstFrame = false;
    bool m_Enabled = false;
    bool m_SdkBuildRemembered = false;

    int m_QuickSaveKey = 0;
    int m_QuickLoadKey = 0;
    int m_MenuKey = 0;
    int m_QuickSaveSlots = 5;

    bool m_ShowWindow = false;

    // Menu hotkey: pressed outside the SDK menu, it opens our window on its
    // own (set by the window proc, handled on the render thread); pressed in
    // it (seen through ImGui, since the overlay swallows input while it has
    // focus), or closing the window, gives the focus back.
    std::atomic<uint64_t> m_MenuKeyPressedAt = 0;
    std::atomic<bool> m_UIHasFocus = false;
    bool m_OpenedByMenuKey = false;
    bool m_RestorePosition = true;
    float m_TeleportDelaySeconds = 0.f;
    bool m_IgnoreSaveBlockers = true;

    std::mutex m_RequestMutex;
    std::vector<SRequest> m_Requests;

    // Slot list: refreshed on the game thread, drawn on the render thread.
    std::mutex m_SlotsMutex;
    std::vector<SSlotInfo> m_Slots;
    std::atomic<bool> m_Busy = false;

    // UI-only state (render thread).
    char m_NewSaveName[64] = {};
    std::string m_ConfirmDeleteId;

    ESavePhase m_SavePhase = ESavePhase::Idle;
    SSlotInfo m_PendingSave;
    uint32_t m_SlotSavesBeforeSave = 0;
    int m_SaveFrames = 0;
    uint64_t m_SaveDeadline = 0;

    ELoadPhase m_LoadPhase = ELoadPhase::Idle;
    SSlotInfo m_LoadingSlot;
    bool m_LoadFromMenu = false;

    // Quick load asks for a second press when the game's own save is newer.
    uint64_t m_QuickLoadConfirmUntil = 0;
    uint64_t m_LoadDeadline = 0;
    bool m_SceneCleared = false;
    float m_LoadWaitSeconds = 0.f;

    TEntityRef<ZCLTeleportHumanoidEntity> m_HumanoidTeleporter;
    TEntityRef<ZSpatialEntity> m_TeleportTarget;
    TEntityRef<ZCLGetLocalPlayerHumanoidCharacter> m_LocalPlayerHumanoidGetter;

    std::mutex m_ToastMutex;
    std::string m_ToastText;
    uint64_t m_ToastUntil = 0;
};

DECLARE_ZKNT_PLUGIN(ManualSave)
