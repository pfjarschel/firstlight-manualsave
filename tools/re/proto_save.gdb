# Prototype manual save for 007 First Light (exe build of 2026-11-28).
# Usage: gdb -q -batch -p <pid> -x tools/proto_save.gdb
#
# 1. Patches out the CheckCanSaveNow() call inside ZKntGameState::OnSaveTick
#    (0x14158a4e7: call -> xor eax,eax; nop3), so the save is not refused for
#    being outside a spawnpoint volume. NOTE: this also skips the combat check,
#    so only trigger it when not in combat. Run proto_unpatch.gdb to restore.
# 2. Waits for any thread to enter a hot exe function (so it is in PE code,
#    not parked inside a Wine syscall), then calls
#    ZKntGameState::RequestSpawnpointSave(g_ZKntGameState) on it. That only sets
#    m_ePendingSave = 0 and registers OnSaveTick with the game loop (locked and
#    thread-safe); the actual capture + disk write happens on the next frame.

set pagination off
set confirm off
handle all nostop noprint pass

printf "pending before (expect 2): %d\n", *(unsigned char*)0x14645499a
set {unsigned char[5]}0x14158a4e7 = {0x31, 0xc0, 0x0f, 0x1f, 0x00}
x/5xb 0x14158a4e7

# ZVariant::~ZVariant, called constantly from game code
tbreak *0x14005b430
continue

printf "hijacking thread at rip=%p\n", $pc
# gdb restores registers to their values at `call` time, so stash the
# interrupted function's real rcx and put it back afterwards.
set $orig_rcx = $rcx
set $rcx = 0x146454738
call ((void (*)(void))0x141588510)()
set $rcx = $orig_rcx
printf "pending after (expect 0): %d\n", *(unsigned char*)0x14645499a

detach
quit
