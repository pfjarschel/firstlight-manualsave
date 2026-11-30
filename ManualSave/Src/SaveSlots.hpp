#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <Glacier/ZMath.hpp>

// Manual save slots. Each slot is a Steam remote storage folder
// "KntManualSave-<id>" holding the game's own index.save/data.save (written
// through SteamStorage's redirect) plus our meta.txt.
struct SSlotInfo {
    std::string m_Id;
    std::string m_Name;
    int64_t m_Timestamp = 0; // Unix time.
    std::string m_Checkpoint;
    bool m_HasMatrix = false;
    SMatrix m_Matrix = {};
};

namespace SaveSlots {
    // Quick saves rotate through slots "Quick1".."QuickN".
    std::string QuickSlotId(int p_Index);
    bool IsQuickSlot(const std::string& p_Id);

    std::string FolderFor(const std::string& p_Id);

    // Quick saves first, then named saves; newest first within each group.
    std::vector<SSlotInfo> List();
    std::optional<SSlotInfo> Get(const std::string& p_Id);

    bool HasSaveData(const std::string& p_Id);
    bool WriteInfo(const SSlotInfo& p_Info);
    void Delete(const std::string& p_Id);

    // When the game last wrote its own save slot (newest KntSlotSaveFile-N).
    int64_t GetGameSaveTimestamp();

    // Smallest unused numeric id.
    std::string NewId();
}
