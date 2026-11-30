#include "SaveSlots.hpp"
#include "SteamStorage.hpp"

#include <algorithm>
#include <cstring>
#include <iomanip>
#include <set>
#include <sstream>

namespace {
    constexpr const char* c_FolderPrefix = "KntManualSave-";
    constexpr const char* c_MetaFile = "meta.txt";
    constexpr const char* c_QuickSlotPrefix = "Quick";

    std::string MetaPath(const std::string& p_Id) {
        return SaveSlots::FolderFor(p_Id) + "/" + c_MetaFile;
    }

    std::string Serialize(const SSlotInfo& p_Info) {
        std::ostringstream s_Out;
        s_Out << std::setprecision(9);
        s_Out << "name=" << p_Info.m_Name << "\n";
        s_Out << "timestamp=" << p_Info.m_Timestamp << "\n";
        s_Out << "checkpoint=" << p_Info.m_Checkpoint << "\n";

        if (p_Info.m_HasMatrix) {
            float s_Values[16];
            std::memcpy(s_Values, &p_Info.m_Matrix, sizeof(s_Values));
            s_Out << "matrix=";

            for (int i = 0; i < 16; ++i) {
                s_Out << (i ? " " : "") << s_Values[i];
            }

            s_Out << "\n";
        }

        return s_Out.str();
    }

    SSlotInfo Parse(const std::string& p_Id, const std::string& p_Text) {
        SSlotInfo s_Info;
        s_Info.m_Id = p_Id;
        s_Info.m_Name = p_Id;

        std::istringstream s_In(p_Text);
        std::string s_Line;

        while (std::getline(s_In, s_Line)) {
            const auto s_Equals = s_Line.find('=');

            if (s_Equals == std::string::npos) {
                continue;
            }

            const auto s_Key = s_Line.substr(0, s_Equals);
            const auto s_Value = s_Line.substr(s_Equals + 1);

            if (s_Key == "name") {
                s_Info.m_Name = s_Value;
            }
            else if (s_Key == "timestamp") {
                s_Info.m_Timestamp = std::strtoll(s_Value.c_str(), nullptr, 10);
            }
            else if (s_Key == "checkpoint") {
                s_Info.m_Checkpoint = s_Value;
            }
            else if (s_Key == "matrix") {
                float s_Values[16];
                std::istringstream s_Numbers(s_Value);
                int s_Count = 0;

                while (s_Count < 16 && s_Numbers >> s_Values[s_Count]) {
                    ++s_Count;
                }

                if (s_Count == 16) {
                    std::memcpy(&s_Info.m_Matrix, s_Values, sizeof(s_Values));
                    s_Info.m_HasMatrix = true;
                }
            }
        }

        return s_Info;
    }

    // Ids of all slots that have a meta file.
    std::vector<std::string> SlotIds() {
        std::set<std::string> s_Ids;
        const std::string s_Prefix = c_FolderPrefix;
        const std::string s_Suffix = std::string("/") + c_MetaFile;

        for (const auto& s_File : SteamStorage::List()) {
            if (s_File.size() > s_Prefix.size() + s_Suffix.size() && s_File.rfind(s_Prefix, 0) == 0
                && s_File.compare(s_File.size() - s_Suffix.size(), s_Suffix.size(), s_Suffix) == 0) {
                s_Ids.insert(s_File.substr(s_Prefix.size(), s_File.size() - s_Prefix.size() - s_Suffix.size()));
            }
        }

        return {s_Ids.begin(), s_Ids.end()};
    }
}

std::string SaveSlots::QuickSlotId(int p_Index) {
    return c_QuickSlotPrefix + std::to_string(p_Index);
}

bool SaveSlots::IsQuickSlot(const std::string& p_Id) {
    return p_Id.rfind(c_QuickSlotPrefix, 0) == 0;
}

std::string SaveSlots::FolderFor(const std::string& p_Id) {
    return c_FolderPrefix + p_Id;
}

std::vector<SSlotInfo> SaveSlots::List() {
    std::vector<SSlotInfo> s_Slots;

    for (const auto& s_Id : SlotIds()) {
        if (auto s_Info = Get(s_Id)) {
            s_Slots.push_back(std::move(*s_Info));
        }
    }

    std::ranges::sort(s_Slots, [](const SSlotInfo& a, const SSlotInfo& b) {
        const bool s_AQuick = IsQuickSlot(a.m_Id);
        const bool s_BQuick = IsQuickSlot(b.m_Id);

        if (s_AQuick != s_BQuick) {
            return s_AQuick;
        }

        return a.m_Timestamp > b.m_Timestamp;
    });

    return s_Slots;
}

std::optional<SSlotInfo> SaveSlots::Get(const std::string& p_Id) {
    const auto s_Text = SteamStorage::Read(MetaPath(p_Id));

    if (!s_Text) {
        return std::nullopt;
    }

    return Parse(p_Id, *s_Text);
}

bool SaveSlots::HasSaveData(const std::string& p_Id) {
    const auto s_Folder = FolderFor(p_Id);
    return SteamStorage::Exists(s_Folder + "/index.save") && SteamStorage::Exists(s_Folder + "/data.save");
}

bool SaveSlots::WriteInfo(const SSlotInfo& p_Info) {
    return SteamStorage::Write(MetaPath(p_Info.m_Id), Serialize(p_Info));
}

void SaveSlots::Delete(const std::string& p_Id) {
    const auto s_Folder = FolderFor(p_Id);
    SteamStorage::Remove(s_Folder + "/index.save");
    SteamStorage::Remove(s_Folder + "/data.save");
    SteamStorage::Remove(s_Folder + "/" + c_MetaFile);
}

std::string SaveSlots::NewId() {
    const auto s_Ids = SlotIds();

    for (int i = 1;; ++i) {
        const auto s_Id = std::to_string(i);

        if (std::ranges::find(s_Ids, s_Id) == s_Ids.end()) {
            return s_Id;
        }
    }
}

int64_t SaveSlots::GetGameSaveTimestamp() {
    const std::string s_Prefix = "KntSlotSaveFile-";
    const std::string s_Suffix = "/data.save";
    int64_t s_Newest = 0;

    for (const auto& s_File : SteamStorage::List()) {
        if (s_File.size() > s_Prefix.size() + s_Suffix.size() && s_File.rfind(s_Prefix, 0) == 0
            && s_File.compare(s_File.size() - s_Suffix.size(), s_Suffix.size(), s_Suffix) == 0) {
            s_Newest = (std::max)(s_Newest, SteamStorage::GetTimestamp(s_File));
        }
    }

    return s_Newest;
}
