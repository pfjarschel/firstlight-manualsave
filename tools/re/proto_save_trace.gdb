# Same as proto_save.gdb, but stays attached afterwards and logs every step of
# the save pipeline plus any fault, so we can see where it dies.
# Usage: gdb -q -batch -p <pid> -x tools/proto_save_trace.gdb
#        then `kill -INT <gdb pid>` to detach once done (or let the game die).

set pagination off
set confirm off
handle all nostop noprint pass

# Wine raises these for its own reasons too, so log-and-pass rather than stop.
catch signal SIGSEGV SIGILL SIGBUS SIGFPE SIGABRT
commands
silent
printf "[SIGNAL %d] thread %d pc=%p addr=%p\n", $_siginfo.si_signo, $_thread, $pc, $_siginfo._sifields._sigfault.si_addr
x/6i $pc
x/12gx $sp
continue
end

break *0x14158a360
commands
silent
printf "[OnSaveTick] thread %d pending=%d\n", $_thread, *(unsigned char*)0x14645499a
continue
end

break *0x14158aa0b
commands
silent
printf "[OnSaveTick] early-check FAIL path (save cancelled)\n"
continue
end

break *0x14158aa43
commands
silent
printf "[OnSaveTick] exit/CheckCanSaveNow-fail path\n"
continue
end

break *0x14158a77e
commands
silent
printf "[OnSaveTick] -> CaptureSnapshot\n"
continue
end

break *0x14158a787
commands
silent
printf "[OnSaveTick] CaptureSnapshot returned, -> validate\n"
continue
end

break *0x14158a78c
commands
silent
printf "[OnSaveTick] validate -> al=%d\n", $al
continue
end

break *0x14158a9f9
commands
silent
printf "[OnSaveTick] firing post-capture event\n"
continue
end

break *0x14156f190
commands
silent
printf "[SaveCurrentSlot]\n"
continue
end

break *0x140f9f9f0
commands
silent
printf "[ZSaveSystem::SaveData]\n"
continue
end

printf "pending before (expect 2): %d\n", *(unsigned char*)0x14645499a
set {unsigned char[5]}0x14158a4e7 = {0x31, 0xc0, 0x0f, 0x1f, 0x00}
x/5xb 0x14158a4e7

tbreak *0x14005b430
continue

printf "hijacking thread %d at rip=%p\n", $_thread, $pc
# gdb restores registers to their values at `call` time, so stash the
# interrupted function's real rcx and put it back afterwards.
set $orig_rcx = $rcx
set $rcx = 0x146454738
call ((void (*)(void))0x141588510)()
set $rcx = $orig_rcx
printf "pending after (expect 0): %d\n", *(unsigned char*)0x14645499a

continue

printf "interrupted, detaching\n"
detach
quit
