#include "SteamStorage.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

#include <Windows.h>

#include <Logging.hpp>

namespace {
    // ISteamRemoteStorage (STEAMREMOTESTORAGE_INTERFACE_VERSION016) vtable slots.
    constexpr size_t c_FileWrite = 0;
    constexpr size_t c_FileRead = 1;
    constexpr size_t c_FileWriteAsync = 2;
    constexpr size_t c_FileReadAsync = 3;
    constexpr size_t c_FileForget = 5;
    constexpr size_t c_FileDelete = 6;
    constexpr size_t c_FileExists = 13;
    constexpr size_t c_FilePersisted = 14;
    constexpr size_t c_GetFileSize = 15;
    constexpr size_t c_GetFileTimestamp = 16;
    constexpr size_t c_GetFileCount = 18;
    constexpr size_t c_GetFileNameAndSize = 19;

    // Generous upper bound on the interface's method count; the copy is
    // clamped to the readable memory around the original vtable.
    constexpr size_t c_MaxVtableEntries = 96;

    constexpr const char* c_SlotFolderPrefix = "KntSlotSaveFile-";

    using SteamAPICall_t = uint64_t;
    using FileWrite_t = bool (*)(void*, const char*, const void*, int32_t);
    using FileRead_t = int32_t (*)(void*, const char*, void*, int32_t);
    using FileWriteAsync_t = SteamAPICall_t (*)(void*, const char*, const void*, uint32_t);
    using FileReadAsync_t = SteamAPICall_t (*)(void*, const char*, uint32_t, uint32_t);
    using FileName_t = bool (*)(void*, const char*);
    using GetFileSize_t = int32_t (*)(void*, const char*);
    using GetFileTimestamp_t = int64_t (*)(void*, const char*);
    using GetFileCount_t = int32_t (*)(void*);
    using GetFileNameAndSize_t = const char* (*)(void*, int32_t, int32_t*);
    using GetInterface_t = void* (*)();

    void* g_Interface = nullptr;
    void** g_OriginalVtable = nullptr;
    // [0] mirrors the original's RTTI slot (vtable[-1]); the vptr points at [1].
    void* g_HookedVtableStorage[c_MaxVtableEntries + 1] = {};
    void** const g_HookedVtable = &g_HookedVtableStorage[1];
    size_t g_VtableEntries = 0;

    std::mutex g_RedirectMutex;
    std::string g_RedirectFolder;
    std::atomic<uint32_t> g_RedirectedWrites = 0;

    template<typename T> T Original(size_t p_Index) {
        return reinterpret_cast<T>(g_OriginalVtable[p_Index]);
    }

    // "KntSlotSaveFile-0/data.save" -> "<redirect folder>/data.save" while a
    // redirect is active; anything else is returned unchanged.
    std::string Redirect(const char* p_Name, bool p_IsWrite) {
        std::string s_Name = p_Name ? p_Name : "";

        if (s_Name.rfind(c_SlotFolderPrefix, 0) != 0) {
            return s_Name;
        }

        const auto s_Slash = s_Name.find('/');

        if (s_Slash == std::string::npos) {
            return s_Name;
        }

        std::scoped_lock s_Lock(g_RedirectMutex);

        if (g_RedirectFolder.empty()) {
            return s_Name;
        }

        const auto s_File = s_Name.substr(s_Slash + 1);
        auto s_Redirected = g_RedirectFolder + "/" + s_File;

        if (p_IsWrite) {
            if (s_File == "index.save") {
                g_RedirectedWrites |= SteamStorage::c_WroteIndex;
            }
            else if (s_File == "data.save") {
                g_RedirectedWrites |= SteamStorage::c_WroteData;
            }
        }

        Logger::Debug("[ManualSave] Steam {} '{}' -> '{}'", p_IsWrite ? "write" : "access", s_Name, s_Redirected);
        return s_Redirected;
    }

    bool HookFileWrite(void* th, const char* p_Name, const void* p_Data, int32_t p_Size) {
        return Original<FileWrite_t>(c_FileWrite)(th, Redirect(p_Name, true).c_str(), p_Data, p_Size);
    }

    int32_t HookFileRead(void* th, const char* p_Name, void* p_Data, int32_t p_Size) {
        return Original<FileRead_t>(c_FileRead)(th, Redirect(p_Name, false).c_str(), p_Data, p_Size);
    }

    SteamAPICall_t HookFileWriteAsync(void* th, const char* p_Name, const void* p_Data, uint32_t p_Size) {
        return Original<FileWriteAsync_t>(c_FileWriteAsync)(th, Redirect(p_Name, true).c_str(), p_Data, p_Size);
    }

    SteamAPICall_t HookFileReadAsync(void* th, const char* p_Name, uint32_t p_Offset, uint32_t p_ToRead) {
        return Original<FileReadAsync_t>(c_FileReadAsync)(th, Redirect(p_Name, false).c_str(), p_Offset, p_ToRead);
    }

    bool HookFileForget(void* th, const char* p_Name) {
        return Original<FileName_t>(c_FileForget)(th, Redirect(p_Name, true).c_str());
    }

    bool HookFileDelete(void* th, const char* p_Name) {
        return Original<FileName_t>(c_FileDelete)(th, Redirect(p_Name, true).c_str());
    }

    bool HookFileExists(void* th, const char* p_Name) {
        return Original<FileName_t>(c_FileExists)(th, Redirect(p_Name, false).c_str());
    }

    bool HookFilePersisted(void* th, const char* p_Name) {
        return Original<FileName_t>(c_FilePersisted)(th, Redirect(p_Name, false).c_str());
    }

    int32_t HookGetFileSize(void* th, const char* p_Name) {
        return Original<GetFileSize_t>(c_GetFileSize)(th, Redirect(p_Name, false).c_str());
    }

    int64_t HookGetFileTimestamp(void* th, const char* p_Name) {
        return Original<GetFileTimestamp_t>(c_GetFileTimestamp)(th, Redirect(p_Name, false).c_str());
    }

    size_t ReadableVtableEntries(void** p_Vtable) {
        MEMORY_BASIC_INFORMATION s_Info = {};

        if (!VirtualQuery(p_Vtable, &s_Info, sizeof(s_Info)) || s_Info.State != MEM_COMMIT) {
            return 0;
        }

        const auto s_RegionEnd = reinterpret_cast<uintptr_t>(s_Info.BaseAddress) + s_Info.RegionSize;
        const auto s_Available = (s_RegionEnd - reinterpret_cast<uintptr_t>(p_Vtable)) / sizeof(void*);
        return (std::min)(s_Available, c_MaxVtableEntries);
    }
}

bool SteamStorage::Install() {
    if (g_Interface) {
        return true;
    }

    const auto s_SteamApi = GetModuleHandleW(L"steam_api64.dll");
    const auto s_GetInterface =
        s_SteamApi ? reinterpret_cast<GetInterface_t>(GetProcAddress(s_SteamApi, "SteamAPI_SteamRemoteStorage_v016")) : nullptr;
    void* s_Interface = s_GetInterface ? s_GetInterface() : nullptr;

    if (!s_Interface) {
        Logger::Error("[ManualSave] ISteamRemoteStorage v016 not available.");
        return false;
    }

    auto** s_Vtable = *static_cast<void***>(s_Interface);
    g_VtableEntries = ReadableVtableEntries(s_Vtable);

    if (g_VtableEntries <= c_GetFileNameAndSize) {
        Logger::Error("[ManualSave] Unexpected ISteamRemoteStorage vtable.");
        return false;
    }

    g_HookedVtableStorage[0] = s_Vtable[-1];
    std::memcpy(g_HookedVtable, s_Vtable, g_VtableEntries * sizeof(void*));
    g_HookedVtable[c_FileWrite] = reinterpret_cast<void*>(&HookFileWrite);
    g_HookedVtable[c_FileRead] = reinterpret_cast<void*>(&HookFileRead);
    g_HookedVtable[c_FileWriteAsync] = reinterpret_cast<void*>(&HookFileWriteAsync);
    g_HookedVtable[c_FileReadAsync] = reinterpret_cast<void*>(&HookFileReadAsync);
    g_HookedVtable[c_FileForget] = reinterpret_cast<void*>(&HookFileForget);
    g_HookedVtable[c_FileDelete] = reinterpret_cast<void*>(&HookFileDelete);
    g_HookedVtable[c_FileExists] = reinterpret_cast<void*>(&HookFileExists);
    g_HookedVtable[c_FilePersisted] = reinterpret_cast<void*>(&HookFilePersisted);
    g_HookedVtable[c_GetFileSize] = reinterpret_cast<void*>(&HookGetFileSize);
    g_HookedVtable[c_GetFileTimestamp] = reinterpret_cast<void*>(&HookGetFileTimestamp);

    g_OriginalVtable = s_Vtable;
    g_Interface = s_Interface;

    // The game re-reads the vtable pointer on every call, so swapping the
    // object's vptr routes all of its remote storage calls through us.
    *static_cast<void***>(s_Interface) = g_HookedVtable;

    Logger::Info("[ManualSave] Steam remote storage hooked ({} vtable entries).", g_VtableEntries);
    return true;
}

void SteamStorage::Uninstall() {
    if (!g_Interface) {
        return;
    }

    *static_cast<void***>(g_Interface) = g_OriginalVtable;
    g_Interface = nullptr;
}

bool SteamStorage::IsInstalled() {
    return g_Interface != nullptr;
}

void SteamStorage::SetRedirect(const std::string& p_Folder) {
    std::scoped_lock s_Lock(g_RedirectMutex);
    g_RedirectFolder = p_Folder;
    g_RedirectedWrites = 0;
}

void SteamStorage::ClearRedirect() {
    std::scoped_lock s_Lock(g_RedirectMutex);
    g_RedirectFolder.clear();
}

uint32_t SteamStorage::GetRedirectedWrites() {
    return g_RedirectedWrites;
}

bool SteamStorage::Write(const std::string& p_Name, const std::string& p_Data) {
    return g_Interface
           && Original<FileWrite_t>(c_FileWrite)(g_Interface, p_Name.c_str(), p_Data.data(), static_cast<int32_t>(p_Data.size()));
}

std::optional<std::string> SteamStorage::Read(const std::string& p_Name) {
    if (!g_Interface || !Original<FileName_t>(c_FileExists)(g_Interface, p_Name.c_str())) {
        return std::nullopt;
    }

    const auto s_Size = Original<GetFileSize_t>(c_GetFileSize)(g_Interface, p_Name.c_str());

    if (s_Size <= 0) {
        return std::string();
    }

    std::string s_Data(static_cast<size_t>(s_Size), '\0');
    const auto s_Read = Original<FileRead_t>(c_FileRead)(g_Interface, p_Name.c_str(), s_Data.data(), s_Size);

    if (s_Read != s_Size) {
        return std::nullopt;
    }

    return s_Data;
}

bool SteamStorage::Exists(const std::string& p_Name) {
    return g_Interface && Original<FileName_t>(c_FileExists)(g_Interface, p_Name.c_str());
}

void SteamStorage::Remove(const std::string& p_Name) {
    if (g_Interface) {
        Original<FileName_t>(c_FileDelete)(g_Interface, p_Name.c_str());
    }
}

std::vector<std::string> SteamStorage::List() {
    std::vector<std::string> s_Files;

    if (!g_Interface) {
        return s_Files;
    }

    const auto s_Count = Original<GetFileCount_t>(c_GetFileCount)(g_Interface);

    for (int32_t i = 0; i < s_Count; ++i) {
        int32_t s_Size = 0;

        if (const char* s_Name = Original<GetFileNameAndSize_t>(c_GetFileNameAndSize)(g_Interface, i, &s_Size)) {
            s_Files.emplace_back(s_Name);
        }
    }

    return s_Files;
}

int64_t SteamStorage::GetTimestamp(const std::string& p_Name) {
    if (!g_Interface || !Original<FileName_t>(c_FileExists)(g_Interface, p_Name.c_str())) {
        return 0;
    }

    return Original<GetFileTimestamp_t>(c_GetFileTimestamp)(g_Interface, p_Name.c_str());
}
