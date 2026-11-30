#pragma once

#include <cstdint>
#include <string>

// ManualSave talks to ZKntSDK through its C++ classes (vtables, struct layouts)
// and its ImGui context, so it must run with an SDK build compiled from the
// same source. ZKntSDK has no interface version to check, so builds are
// recognised by their PE build id instead (see GetBuildId). An unknown build
// isn't necessarily incompatible, so the user decides.
namespace SdkCheck {
    // Call from cr_main before the plugin registers with the SDK. Uses nothing
    // from the SDK (no SDK(), Logger or ImGui), so it's safe with any build.
    // p_SdkCode is any code address inside the SDK DLL (the loader runs a temp
    // copy of ZKntSdk.dll under another name, so it can't be found by name).
    // On an unknown build that wasn't accepted before, asks the user with a
    // Windows dialog. Returns false if ManualSave must not load.
    bool ConfirmLoad(const void* p_SdkCode);

    // Non-zero if the user accepted an unknown SDK build (now or on an earlier
    // run): its build id, to log and remember in the settings once the plugin
    // is running.
    uint64_t AcceptedUnknownBuild();

    std::string DescribeBuild(uint64_t p_Build);
}
