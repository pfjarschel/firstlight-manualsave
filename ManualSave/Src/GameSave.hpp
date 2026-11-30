#pragma once

#include <cstdint>
#include <string>

// Thin wrapper around 007 First Light's own save system (ZKntGameManager /
// ZKntGameState). Everything is located through byte signatures (see
// Signatures.hpp); if any of them stop matching after a game update, Install()
// fails and the mod stays inactive.
namespace GameSave {
    enum class EBlocker {
        None,
        NotInstalled,       // Resolve() failed / game manager not live.
        NotInGameplay,      // Menus, loading, cutscene, death.
        SaveInProgress,     // A save is already pending.
        SavingDisabled,     // Game state has saving disabled.
        BlockedByLevel,     // A ZSaveBlockerEntity forbids mid-checkpoint saves here.
        NoActiveCheckpoint, // No checkpoint is active (e.g. between levels).
        PlayerInvalid,      // CheckCanSaveNow code 2.
        PlayerBusy,         // CheckCanSaveNow code 3 (unsafe action state).
        InCombat,           // CheckCanSaveNow code 4.
    };

    const char* BlockerToString(EBlocker p_Blocker);

    // Verifies code bytes and installs the CheckCanSaveNow detour.
    bool Install();
    void Uninstall();
    bool IsInstalled();

    // Why a manual save would be refused right now (None if it's allowed).
    // Unlike the game's own check, being outside a spawnpoint volume or
    // trespassing near enemies doesn't block a manual save.
    EBlocker GetManualSaveBlocker();

    // Level designers can block mid-checkpoint (spawnpoint) saves in parts of a
    // mission; checkpoint-start saves still happen there. When ignored, the
    // block is lifted only for the instant the manual save is requested.
    void SetIgnoreSaveBlockers(bool p_Ignore);

    // Requests the game's spawnpoint save, with the relaxed manual checks
    // applied for its duration. The capture and disk write happen during the
    // game's next save tick; poll IsSavePending() for completion.
    //
    // The live Spawnpoint snapshot is backed up first and put back as soon as
    // the save has been queued, so the game's own reload/"Retry" never sees
    // the manual save. Pair this with a SteamStorage redirect so the files
    // land in the manual save folder instead of the game's slot.
    bool RequestManualSave();
    bool IsSavePending();
    void EndManualSave();

    // If the manual save took over a spawnpoint save the game had queued, queue
    // it again so the game still saves under its own rules. Call only once the
    // SteamStorage redirect is cleared, or the game's save would be redirected.
    void RequeueGameSave();

    // Number of world-state snapshots captured (any kind: spawnpoint saves,
    // checkpoint starts) and of save slots written to disk since Install().
    // The snapshot is assigned in place, so these counters are how we tell that
    // a save went through, or that a newer one replaced ours.
    uint32_t GetCaptureCount();
    uint32_t GetSlotSaveCount();

    // Same as the pause menu's "Retry": reloads the level and applies the last
    // captured Spawnpoint snapshot.
    bool RestartLastSpawnpoint();

    // Reads the current save slot through the game's own loader and installs
    // its Spawnpoint/Checkpoint as the live snapshot (like booting the game
    // does), without reloading anything. With a SteamStorage redirect active
    // this loads a manual save instead. Poll GetSlotLoadState() for the result.
    enum class ESlotLoad {
        Idle,
        Pending,
        Succeeded,
        Failed,
    };

    bool RequestSlotLoad();
    ESlotLoad GetSlotLoadState();
    void ResetSlotLoadState();

    // Name of the checkpoint the live snapshot belongs to.
    std::string GetCheckpointName();

    // Like the main menu's "Resume game": loads the level from the live
    // snapshot. Used from the main menu after RequestSlotLoad().
    bool ContinueFromSave();

    uint32_t GetGameManagerState();

    // The main menu is a loaded scene too (same manager state as a mission);
    // what tells them apart is the mode the current scene was loaded with,
    // and, right after launch (no mode yet), whether play-mode updates run.
    // Call these from the always / play-mode frame updates.
    void OnAlwaysFrame();
    void OnPlayModeFrame();

    bool IsInGameplay();
    bool IsInMainMenu();
}
