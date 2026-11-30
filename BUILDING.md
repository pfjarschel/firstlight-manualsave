# Building ManualSave

ManualSave is a [ZKntSDK](https://github.com/OrfeasZ/ZKntSDK) plugin and is built
as part of an SDK checkout. The released mod is built against ZKntSDK commit
`e4af600`, and the release ships the SDK's own CI build of that commit (the
`ZKntSdk-…-e4af600-Release` artifact of its GitHub Actions run). The mod must run with the SDK build it was compiled against
(see [the README](README.md#zkntsdk-compatibility)).

1. Clone ZKntSDK at that commit, with submodules, and set it up as its README
   describes: MSVC on Windows, or `clang-cl` + `xwin` for cross-compiling on Linux.
2. Link (or copy) this repository's `ManualSave` folder to `ZKntSDK/Mods/ManualSave`.
   On Linux, from the SDK root:

   ```sh
   ln -s /path/to/this/repo/ManualSave Mods/ManualSave
   ```

3. Add `ManualSave` to the `MODS` list in ZKntSDK's top-level `CMakeLists.txt`.
4. Build the `ManualSave` target with an `x64-Release-*` preset (`x64-Release-Cross`
   on Linux).

Every build of `ZKntSdk.dll`, even from the same commit, gets a new identity.
ManualSave asks the user before loading on any SDK build missing from
`c_KnownBuilds` in `ManualSave/Src/SdkCheck.cpp`. When shipping a new SDK build,
add it there; `tools/package.sh` refuses to package otherwise and prints the value.

## Helper scripts

The scripts in `tools/` read their paths from the environment or from
`tools/local.env` (copy `tools/local.env.example`):

| Variable   | Meaning                                                     |
|------------|-------------------------------------------------------------|
| `GAME_DIR` | The game's `Retail` folder (contains `007FirstLight.exe`)   |
| `ZKNT_SDK` | ZKntSDK checkout; defaults to `../ZKntSDK` next to the repo |
| `MODS`     | Mods `deploy.sh` installs; defaults to `ManualSave`         |
| `ZKNT_SDK_ZIP` | ZKntSDK CI artifact zip whose SDK files are shipped (and deployed) |

- `tools/deploy.sh`: copies the SDK (from `ZKNT_SDK_ZIP` if set, else your own
  build) and the mods from the `x64-Release-Cross` build into the game, and
  enables them in `mods.ini`.
- `tools/package.sh <version>`: builds the release zip (mod, the CI SDK from
  `ZKNT_SDK_ZIP`, licenses, `dist/README.txt`) and the source zip into
  `release/`. It checks that the artifact's commit matches your SDK checkout,
  strips the embedded debug info from the mod, and refuses to package if any
  shipped file contains your home directory path.
- `tools/mksig.py`: generates the byte signatures (see below).
- `tools/decode_save.py`: decodes a `data.save` (XOR + zlib) for inspection.
- `tools/re/`: the scratch tools used while reverse engineering
  (disassembly helper, xref scanner, gdb prototypes). Not needed to build.

## After a game update

All game addresses come from byte signatures (`ManualSave/Src/Signatures.cpp`).
If the mod logs `Signature '...' is ambiguous or missing`, regenerate them:

1. Find the new address of each entry in `tools/mksig.py`. The names and comments
   describe each function and its call chain.
2. Update the addresses in the `ENTRIES` table and run `python3 tools/mksig.py`
   (needs `llvm-objdump`).
3. Paste the output into the table in `ManualSave/Src/Signatures.cpp`.

The signatures keep struct field offsets literal. If a signature no longer matches
because an offset changed, update that offset in `GameSave.cpp` as well.
