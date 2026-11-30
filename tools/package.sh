#!/usr/bin/env bash
# Builds release/ManualSave-<version>.zip (mod + ZKntSDK's CI build + licenses)
# and release/ManualSave-<version>-source.zip.
# Usage: tools/package.sh <version>
#
# Settings (environment, or tools/local.env):
#   ZKNT_SDK      ZKntSDK checkout the mod was built in (default: ../ZKntSDK)
#   ZKNT_SDK_ZIP  ZKntSDK CI artifact zip (ZKntSdk-<ver>-<commit>-Release.zip);
#                 its dinput8.dll / ZKntSdk.dll / ResourceLib_KNT.dll are shipped
set -euo pipefail

VERSION="${1:?usage: tools/package.sh <version>}"
HERE="$(cd "$(dirname "$0")/.." && pwd)"
[[ -f "$HERE/tools/local.env" ]] && source "$HERE/tools/local.env"

SDK="${ZKNT_SDK:-$HERE/../ZKntSDK}"
SDK_ZIP="${ZKNT_SDK_ZIP:?set ZKNT_SDK_ZIP to the ZKntSDK CI artifact zip (environment or tools/local.env)}"
BUILD="$SDK/_build/x64-Release-Cross"
OUT="$HERE/release/ManualSave-$VERSION"
SRC="$HERE/release/ManualSave-$VERSION-source"
CI="$HERE/release/.ci-sdk"

fail() { echo "package.sh: $*" >&2; exit 1; }

# The mod must be compiled from the same SDK commit as the shipped SDK build,
# and the README names that commit.
SDK_COMMIT="$(git -C "$SDK" rev-parse --short=7 HEAD)"
[[ "$(basename "$SDK_ZIP")" =~ -([0-9a-f]{7,40})-Release\.zip$ ]] \
    || fail "can't read the commit from the artifact name: $(basename "$SDK_ZIP")"
[[ "$SDK_COMMIT" == "${BASH_REMATCH[1]:0:7}" ]] \
    || fail "artifact is commit ${BASH_REMATCH[1]:0:7}, but the mod is built against $SDK_COMMIT"
grep -q "commit $SDK_COMMIT" "$HERE/dist/README.txt" \
    || fail "dist/README.txt doesn't mention ZKntSDK commit $SDK_COMMIT"

rm -rf "$OUT" "$SRC" "$OUT.zip" "$SRC.zip" "$CI"
mkdir -p "$OUT/Retail/mods" "$OUT/licenses" "$SRC/tools" "$CI"

python3 -I -c '
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    for name in ("Retail/dinput8.dll", "Retail/ZKntSdk.dll", "Retail/ResourceLib_KNT.dll"):
        z.extract(name, sys.argv[2])
' "$SDK_ZIP" "$CI"

# ManualSave asks before loading on an SDK build it doesn't know (SdkCheck.cpp);
# the shipped one must be on its list, or every user would get the dialog.
python3 -I - "$CI/Retail/ZKntSdk.dll" "$BUILD/Mods/ManualSave/ManualSave.dll" <<'EOF'
import struct, sys
# Same id as GetBuildId() in SdkCheck.cpp.
data = open(sys.argv[1], "rb").read()
pe = struct.unpack_from("<I", data, 0x3c)[0]
opt, nsec, optsz = pe + 24, struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
sections = [struct.unpack_from("<IIII", data, opt + optsz + i * 40 + 8) for i in range(nsec)]
def file_offset(rva):
    return next(raw + rva - va for vsz, va, rsz, raw in sections if va <= rva < va + max(vsz, rsz))
build = struct.unpack_from("<I", data, pe + 8)[0] << 32 | struct.unpack_from("<I", data, opt + 56)[0]
dbg_rva, dbg_size = struct.unpack_from("<II", data, opt + 112 + 6 * 8)
for i in range(dbg_size // 28 if dbg_rva else 0):
    typ, size, rva = struct.unpack_from("<III", data, file_offset(dbg_rva) + i * 28 + 12)
    if typ == 2 and rva and size >= 24 and data[file_offset(rva):file_offset(rva) + 4] == b"RSDS":
        build = struct.unpack_from("<Q", data, file_offset(rva) + 4)[0]
        break
if struct.pack("<Q", build) not in open(sys.argv[2], "rb").read():
    sys.exit(f"The shipped ZKntSdk.dll (build {build:#018x}) isn't in c_KnownBuilds in "
             "ManualSave/Src/SdkCheck.cpp. Add it and rebuild ManualSave.")
EOF

# Binaries: the CI SDK, and the mod without the DWARF that ZKntSDK's clang-cl
# toolchain embeds (it holds the build machine's source paths).
cp "$CI/Retail/dinput8.dll" "$CI/Retail/ZKntSdk.dll" "$CI/Retail/ResourceLib_KNT.dll" "$OUT/Retail/"
llvm-objcopy --strip-debug "$BUILD/Mods/ManualSave/ManualSave.dll" "$OUT/Retail/mods/ManualSave.dll"
rm -rf "$CI"

# Licenses: ours (GPL v3, same as the SDK's), the SDK's, and every third-party
# library linked into the SDK or the mod (same set ZKntSDK's own install collects).
cp "$HERE/LICENSE" "$OUT/LICENSE"
cp "$SDK/LICENSE" "$OUT/licenses/ZKntSDK.txt"
cp "$BUILD/_deps/zhmtools-src/LICENSE" "$OUT/licenses/ZHMTools.txt"
cp "$SDK/External/mINI/LICENSE" "$OUT/licenses/mINI.txt"
cp "$SDK/External/IconFontCppHeaders/licence.txt" "$OUT/licenses/IconFontCppHeaders.txt"

for f in "$BUILD"/vcpkg_installed/x64-windows-static-cross/share/*/copyright; do
    cp "$f" "$OUT/licenses/$(basename "$(dirname "$f")").txt"
done

cp "$HERE/dist/README.txt" "$OUT/README.txt"

# Source: the mod and the tools needed to rebuild or update it.
cp -r "$HERE/ManualSave" "$SRC/ManualSave"
cp "$HERE/tools/mksig.py" "$HERE/tools/decode_save.py" "$SRC/tools/"
cp "$HERE/README.md" "$HERE/BUILDING.md" "$HERE/LICENSE" "$SRC/"
mkdir -p "$SRC/dist" && cp "$HERE/dist/README.txt" "$SRC/dist/README.txt"

# Nothing shipped may contain the build machine's home directory.
python3 -I - "$OUT" "$SRC" "$HOME" "$(realpath "$HOME")" <<'EOF'
import os, sys
folders, homes = sys.argv[1:3], {h.rstrip("/") + "/" for h in sys.argv[3:]}
needles = {n for h in homes for n in (h.encode(), h.encode("utf-16-le"), h.replace("/", "\\").encode())}
bad = []
for folder in folders:
    for root, _, files in os.walk(folder):
        for name in files:
            path = os.path.join(root, name)
            data = open(path, "rb").read()
            if any(n in data for n in needles):
                bad.append(os.path.relpath(path, folder))
if bad:
    sys.exit("Home directory path found in: " + ", ".join(bad))
EOF

python3 -I - "$OUT" "$SRC" <<'EOF'
import os, sys, zipfile

for folder in sys.argv[1:]:
    with zipfile.ZipFile(folder + ".zip", "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for root, _, files in os.walk(folder):
            for name in sorted(files):
                path = os.path.join(root, name)
                z.write(path, os.path.relpath(path, folder))
    print(folder + ".zip", os.path.getsize(folder + ".zip") // 1024, "KiB")
EOF
