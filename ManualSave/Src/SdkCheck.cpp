#include "SdkCheck.hpp"

#include <cstring>
#include <cwchar>
#include <filesystem>
#include <format>

#include <Windows.h>

namespace {
    // ZKntSdk.dll builds ManualSave is known to work with (see GetBuildId).
    // tools/package.sh refuses to package a release whose bundled
    // ZKntSdk.dll isn't listed here.
    constexpr uint64_t c_KnownBuilds[] = {
        0xf479f622350753d0, // ZKntSDK e4af600, official CI build (ships with ManualSave 1.0.0)
    };

    uint64_t g_AcceptedUnknownBuild = 0;

    // A build's identity: the first 8 bytes of its CodeView (PDB) GUID, which
    // LLVM's linker derives from a hash of the output, so every build differs,
    // reproducible CI builds included (their timestamp is fixed). Without a
    // CodeView record, falls back to (link timestamp << 32) | image size.
    // Reads the mapped headers only; the SDK's loader runs a renamed temp copy
    // of ZKntSdk.dll, which keeps the GUID.
    uint64_t GetBuildId(HMODULE p_Module) {
        const auto* s_Base = reinterpret_cast<const uint8_t*>(p_Module);
        const auto* s_Dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(s_Base);

        if (s_Dos->e_magic != IMAGE_DOS_SIGNATURE) {
            return 0;
        }

        const auto* s_Nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(s_Base + s_Dos->e_lfanew);

        if (s_Nt->Signature != IMAGE_NT_SIGNATURE) {
            return 0;
        }

        const auto& s_DebugDir = s_Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
        const auto* s_Entries = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(s_Base + s_DebugDir.VirtualAddress);

        for (size_t i = 0; s_DebugDir.VirtualAddress && i < s_DebugDir.Size / sizeof(IMAGE_DEBUG_DIRECTORY); ++i) {
            const auto& s_Entry = s_Entries[i];

            if (s_Entry.Type != IMAGE_DEBUG_TYPE_CODEVIEW || !s_Entry.AddressOfRawData || s_Entry.SizeOfData < 24) {
                continue;
            }

            const uint8_t* s_Record = s_Base + s_Entry.AddressOfRawData;

            if (std::memcmp(s_Record, "RSDS", 4) == 0) {
                uint64_t s_Id;
                std::memcpy(&s_Id, s_Record + 4, sizeof(s_Id));
                return s_Id;
            }
        }

        return (static_cast<uint64_t>(s_Nt->FileHeader.TimeDateStamp) << 32) | s_Nt->OptionalHeader.SizeOfImage;
    }

    // The SDK keeps mod settings in <exe dir>/mods/<mod>.ini (keys lowercased,
    // "key = value"); read it directly since the SDK can't be used yet.
    uint64_t ReadAcceptedBuild() {
        wchar_t s_ExePath[MAX_PATH];
        const auto s_Size = GetModuleFileNameW(nullptr, s_ExePath, MAX_PATH);

        if (s_Size == 0 || s_Size == MAX_PATH) {
            return 0;
        }

        const auto s_IniPath = std::filesystem::path(s_ExePath).parent_path() / L"mods" / L"ManualSave.ini";
        wchar_t s_Value[32] = {};
        GetPrivateProfileStringW(L"manualsave", L"acceptedsdkbuild", L"0", s_Value, 32, s_IniPath.c_str());
        return std::wcstoull(s_Value, nullptr, 10);
    }
}

bool SdkCheck::ConfirmLoad(const void* p_SdkCode) {
    HMODULE s_Sdk = nullptr;

    if (!p_SdkCode || !GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            static_cast<LPCWSTR>(p_SdkCode), &s_Sdk)) {
        return true; // Nothing to compare against.
    }

    const uint64_t s_Build = GetBuildId(s_Sdk);

    for (const uint64_t s_Known : c_KnownBuilds) {
        if (s_Build == s_Known) {
            return true;
        }
    }

    if (s_Build != 0 && s_Build == ReadAcceptedBuild()) {
        g_AcceptedUnknownBuild = s_Build;
        return true;
    }

    const std::wstring s_Message = std::format(
        L"ManualSave was made for a different build of ZKntSDK than the one installed in this game. "
        L"This usually means another mod installed its own copy of ZKntSDK "
        L"(dinput8.dll, ZKntSdk.dll, ResourceLib_KNT.dll).\n\n"
        L"Expected build: {:016x}\n"
        L"Installed build: {:016x}\n\n"
        L"If the two builds differ internally, ManualSave may misbehave or crash the game.\n\n"
        L"Load ManualSave anyway?\n\n"
        L"Yes: load it. If it runs, you won't be asked again for this ZKntSDK build.\n"
        L"No: don't load ManualSave this time. The game and your other mods run normally.",
        c_KnownBuilds[0],
        s_Build
    );

    const int s_Choice = MessageBoxW(
        nullptr, s_Message.c_str(), L"ManualSave: different ZKntSDK build",
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2 | MB_TOPMOST | MB_SETFOREGROUND
    );

    if (s_Choice != IDYES) {
        return false;
    }

    g_AcceptedUnknownBuild = s_Build;
    return true;
}

uint64_t SdkCheck::AcceptedUnknownBuild() {
    return g_AcceptedUnknownBuild;
}

std::string SdkCheck::DescribeBuild(uint64_t p_Build) {
    return std::format("{:016x}", p_Build);
}
