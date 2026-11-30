#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Hooks the game's ISteamRemoteStorage so the game's own save slot files
// (KntSlotSaveFile-N/index.save, data.save) can be transparently redirected
// to a manual save folder (e.g. KntManualSave-Quick/...) while the game saves
// or loads. Everything else passes through untouched. Manual saves therefore
// live in Steam Cloud next to the game's saves, in the exact same format.
namespace SteamStorage {
    bool Install();
    void Uninstall();
    bool IsInstalled();

    // Redirects slot file reads and writes into p_Folder until cleared.
    void SetRedirect(const std::string& p_Folder);
    void ClearRedirect();

    // Bitmask of slot files written into the redirect folder since the last
    // SetRedirect(): 1 = index.save, 2 = data.save.
    constexpr uint32_t c_WroteIndex = 1;
    constexpr uint32_t c_WroteData = 2;
    uint32_t GetRedirectedWrites();

    // Direct (never redirected) file access, for the mod's own files.
    bool Write(const std::string& p_Name, const std::string& p_Data);
    std::optional<std::string> Read(const std::string& p_Name);
    bool Exists(const std::string& p_Name);
    void Remove(const std::string& p_Name);
    std::vector<std::string> List();

    // Unix time the file was last written, or 0 if it doesn't exist.
    int64_t GetTimestamp(const std::string& p_Name);
}
