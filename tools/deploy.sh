#!/usr/bin/env bash
# Copies the ZKntSDK loader and the mods into the game folder and enables them
# in mods.ini. Run after building ZKntSDK's x64-Release-Cross preset.
#
# Settings (environment, or tools/local.env):
#   GAME_DIR   the game's Retail folder (required)
#   ZKNT_SDK   ZKntSDK checkout (default: ../ZKntSDK next to this repo)
#   MODS       mods to deploy (default: ManualSave)
#   ZKNT_SDK_ZIP  ZKntSDK CI artifact zip; if set, its SDK files are deployed
#                 instead of your own SDK build (matches the release)
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
[[ -f "$HERE/tools/local.env" ]] && source "$HERE/tools/local.env"

: "${GAME_DIR:?set GAME_DIR to the Retail folder of the game, in the environment or tools/local.env}"
ZKNT_SDK="${ZKNT_SDK:-$HERE/../ZKntSDK}"
BUILD="$ZKNT_SDK/_build/x64-Release-Cross"
read -r -a MOD_LIST <<< "${MODS:-ManualSave}"

if [[ -n "${ZKNT_SDK_ZIP:-}" ]]; then
    # The SDK build that ships with the release (ZKntSDK's CI artifact).
    python3 -I -c '
import os, sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    for name in ("dinput8.dll", "ZKntSdk.dll", "ResourceLib_KNT.dll"):
        with z.open("Retail/" + name) as src, open(os.path.join(sys.argv[2], name), "wb") as dst:
            dst.write(src.read())
' "$ZKNT_SDK_ZIP" "$GAME_DIR"
else
    install -m 755 "$BUILD/DirectInputProxy/dinput8.dll" "$GAME_DIR/"
    install -m 755 "$BUILD/ZKntSdk/ZKntSdk.dll" "$GAME_DIR/"
    install -m 755 "$BUILD/ResourceLib_KNT.dll" "$GAME_DIR/"
fi
mkdir -p "$GAME_DIR/mods"

for m in "${MOD_LIST[@]}"; do
    install -m 755 "$BUILD/Mods/$m/$m.dll" "$GAME_DIR/mods/"
    grep -qxF "[$m]" "$GAME_DIR/mods.ini" 2>/dev/null || echo "[$m]" >> "$GAME_DIR/mods.ini"
done

ls -la "$GAME_DIR/dinput8.dll" "$GAME_DIR/ZKntSdk.dll" "$GAME_DIR/mods/"
cat "$GAME_DIR/mods.ini"
