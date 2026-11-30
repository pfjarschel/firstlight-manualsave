#!/usr/bin/env bash
# Builds release/ManualSave-<version>.zip (mod + matching ZKntSDK + licenses)
# and release/ManualSave-<version>-source.zip from the current build.
# Usage: tools/package.sh <version>
#
# Settings (environment, or tools/local.env):
#   ZKNT_SDK   ZKntSDK checkout (default: ../ZKntSDK next to this repo)
set -euo pipefail

VERSION="${1:?usage: tools/package.sh <version>}"
HERE="$(cd "$(dirname "$0")/.." && pwd)"
[[ -f "$HERE/tools/local.env" ]] && source "$HERE/tools/local.env"

SDK="${ZKNT_SDK:-$HERE/../ZKntSDK}"
BUILD="$SDK/_build/x64-Release-Cross"
OUT="$HERE/release/ManualSave-$VERSION"
SRC="$HERE/release/ManualSave-$VERSION-source"

# The README names the SDK commit the binaries come from; make sure it's true.
SDK_COMMIT="$(git -C "$SDK" rev-parse --short=7 HEAD)"
grep -q "commit $SDK_COMMIT" "$HERE/dist/README.txt" \
    || { echo "dist/README.txt doesn't mention ZKntSDK commit $SDK_COMMIT" >&2; exit 1; }

rm -rf "$OUT" "$SRC" "$OUT.zip" "$SRC.zip"
mkdir -p "$OUT/Retail/mods" "$OUT/licenses" "$SRC/tools"

# Binaries.
cp "$BUILD/DirectInputProxy/dinput8.dll" "$BUILD/ZKntSdk/ZKntSdk.dll" "$BUILD/ResourceLib_KNT.dll" "$OUT/Retail/"
cp "$BUILD/Mods/ManualSave/ManualSave.dll" "$OUT/Retail/mods/"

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
