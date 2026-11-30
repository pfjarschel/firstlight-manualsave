ManualSave for 007 First Light
==============================

Save anywhere, keep as many saves as you like, and load them in-game or from
the main menu. Uses the game's own save system, so saves restore the full world
state (guards, items, doors, ...), and puts Bond back exactly where he stood.

Features
--------
- Quick save (F5) / quick load (F9), rotating through 5 quick save slots: F5
  overwrites the oldest one, F9 loads the newest. Older ones stay loadable from
  the menu.
- Tilde (~) to open ZKntSdk menu, where you can open the ManualSave mod menu
- F8 opens the ManualSave menu directly
- Named saves: save, load, overwrite and delete from the in-game menu
- Exact position and facing are restored after loading (crouching/cover/hanging/etc not tested, so be careful where you save!).
- Load from the main menu (like "Resume game", but from any manual save).
- The game's own save is never touched: manual saves live in their own files,
  dying / "Retry" / checkpoints behave exactly as without the mod.
- Saves sync through Steam Cloud like the game's own saves.
- Saving is refused during cutscenes, combat and while Bond is busy (mid-animation).
- F9 asks for confirmation if the game's own checkpoint is newer than your
  latest quick save, so you don't lose progress by accident.

Requirements
------------
- 007 First Light, Steam version (the mod uses Steam Cloud storage; on other
  stores it stays inactive).
- Game build of 2026-11-28. After a game update the mod switches itself off
  (and logs why) until it's updated; it won't crash or touch your saves.
- ZKntSDK. The matching build is included in this archive (see Installing).
  If another mod replaces it with a different ZKntSDK build, ManualSave asks at
  startup whether to load anyway, since a mismatched build may crash the game.
  "No" skips ManualSave for that session only: it stays enabled and asks
  again at the next launch. "Yes" loads it; once a save or load has worked
  with it, you aren't asked again for that build. (After a "No", ManualSave
  shows unticked in the SDK's MODS menu; pressing OK there without ticking it
  disables it for good.)

Installing
----------
1. Copy the contents of the "Retail" folder into
   <Steam library>/steamapps/common/007 First Light/Retail/
   (next to 007FirstLight.exe). If you already use ZKntSDK, prefer the
   included dinput8.dll / ZKntSdk.dll / ResourceLib_KNT.dll anyway: they are
   ZKntSDK's official build of the version ManualSave is made for.
2. Enable the mod: start the game, press ~ to open the SDK menu, click MODS and
   tick ManualSave. (Or add a line with [ManualSave] to Retail/mods.ini.)
3. Linux / Steam Deck (Proton): set the game's launch options to
     WINEDLLOVERRIDES="dinput8=n,b" %command%

Using it
--------
- F5: quick save.  F9: quick load (also works in the main menu).
- F8 (or ~ then MANUAL SAVE): the save list (load / overwrite / delete), named
  saves and options. F8 again closes it.
- Messages appear in the top-left corner ("Saved: ...", "Can't save: ...").

Options (in the menu, stored in Retail/mods/ManualSave.ini)
------------------------------------------------------------
- Restore exact position on load (default on).
- Teleport delay: wait before moving Bond after a load (default 0 s).
- Ignore the game's save blockers (default on): some mission sections forbid
  mid-checkpoint saves. Saving there anyway works almost always, but a save
  made in the middle of a scripted sequence might not reload cleanly. Turn it
  off to follow the game's rules.
- Not in the menu (edit the ini): quicksavekey / quickloadkey / menukey
  (Windows virtual-key codes, default 116 = F5 / 120 = F9 / 119 = F8),
  quicksaveslots (1-20, default 5).

Uninstalling
------------
The mod doesn't change any game files, so there is nothing to restore, and
your regular game save is never affected.

1. (Optional) Delete your manual saves first, from the F8 menu. They live in
   Steam Cloud, so the menu is the way to remove them everywhere. Kept saves
   are harmless and show up again if you reinstall.
2. Remove ManualSave: delete Retail/mods/ManualSave.dll and
   Retail/mods/ManualSave.ini, and remove the [ManualSave] line from
   Retail/mods.ini.
3. If no other mod uses ZKntSDK, remove it too. From Retail/ delete
   dinput8.dll, ZKntSdk.dll, ResourceLib_KNT.dll, mods.ini, sdk.ini (if
   present) and the mods folder. ZKntSDK.log sits one folder up, next to
   Retail. On Linux / Steam Deck, also clear the WINEDLLOVERRIDES launch option.

Good to know
------------
- Manual saves are stored in Steam remote storage as KntManualSave-<slot>/
  (next to the game's KntSlotSaveFile-0/).
- A load always restores the checkpoint the save was made in; story
  progression that happened later is undone, just like loading any save.
- Known quirks:
    - Firearms picked up can show up attached to Bond after
      loading there, instead of properly holstered or drawn. It's cosmetic.
    - Dialogue and cutscenes that happen shortly after a standard checkpoint might
      retrigger after loading.

License and credits
-------------------
ManualSave is free software under the GNU GPL v3 (see LICENSE); its source is
in ManualSave-<version>-source.zip and on the mod page.
Built on ZKntSDK by Orfeas Zafeiris (GPL v3): https://github.com/OrfeasZ/ZKntSDK
The included SDK files are that repository's own (CI) build of commit e4af600.
Third-party licenses are in the "licenses" folder.
