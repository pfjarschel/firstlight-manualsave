#!/usr/bin/env bash
# Copies the ZKntSDK loader and the mods into the game folder and enables them
# in mods.ini. Run after building ZKntSDK's x64-Release-Cross preset.
#
# Settings (environment, or tools/local.env):
#   GAME_DIR   the game's Retail folder (required)
#   ZKNT_SDK   ZKntSDK checkout (default: ../ZKntSDK next to this repo)
#   MODS       mods to deploy (default: ManualSave)
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
[[ -f "$HERE/tools/local.env" ]] && source "$HERE/tools/local.env"

: "${GAME_DIR:?set GAME_DIR to the Retail folder of the game, in the environment or tools/local.env}"
ZKNT_SDK="${ZKNT_SDK:-$HERE/../ZKntSDK}"
BUILD="$ZKNT_SDK/_build/x64-Release-Cross"
read -r -a MOD_LIST <<< "${MODS:-ManualSave}"

install -m 755 "$BUILD/DirectInputProxy/dinput8.dll" "$GAME_DIR/"
install -m 755 "$BUILD/ZKntSdk/ZKntSdk.dll" "$GAME_DIR/"
install -m 755 "$BUILD/ResourceLib_KNT.dll" "$GAME_DIR/"
mkdir -p "$GAME_DIR/mods"

for m in "${MOD_LIST[@]}"; do
    install -m 755 "$BUILD/Mods/$m/$m.dll" "$GAME_DIR/mods/"
    grep -qxF "[$m]" "$GAME_DIR/mods.ini" 2>/dev/null || echo "[$m]" >> "$GAME_DIR/mods.ini"
done

ls -la "$GAME_DIR/dinput8.dll" "$GAME_DIR/ZKntSdk.dll" "$GAME_DIR/mods/"
cat "$GAME_DIR/mods.ini"
