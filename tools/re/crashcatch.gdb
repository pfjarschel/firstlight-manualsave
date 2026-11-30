# Attach to the running game and log every fault signal with a crude
# backtrace (return addresses on the stack that point into the exe's .text).
# Wine raises some faults on purpose and handles them; the last one logged
# before the process dies is the real crash.
# Usage: gdb -q -batch -p <pid> -x tools/crashcatch.gdb > crash.log 2>&1

set pagination off
set confirm off
handle all nostop noprint pass

python
import gdb

TEXT_LO, TEXT_HI = 0x140001000, 0x142b1e000

def on_stop(event):
    if not isinstance(event, gdb.SignalEvent):
        return
    frame = gdb.selected_frame()
    pc = int(frame.pc())
    sp = int(frame.read_register("rsp"))
    try:
        addr = int(gdb.parse_and_eval("$_siginfo._sifields._sigfault.si_addr"))
    except gdb.error:
        addr = 0
    print(f"[{event.stop_signal}] thread {gdb.selected_thread().num} pc={pc:#x} fault_addr={addr:#x}")
    try:
        gdb.execute("x/4i $pc")
        gdb.execute("info registers rax rbx rcx rdx rsi rdi r8 r9 rbp rsp")
    except gdb.error:
        pass
    inferior = gdb.selected_inferior()
    hits = []
    for i in range(512):
        try:
            v = int.from_bytes(inferior.read_memory(sp + i * 8, 8).tobytes(), "little")
        except gdb.MemoryError:
            break
        if TEXT_LO <= v < TEXT_HI:
            hits.append(f"  [rsp+{i * 8:#x}] {v:#x}")
    print("exe return-address candidates:\n" + "\n".join(hits[:40]))

gdb.events.stop.connect(on_stop)
end

catch signal SIGSEGV SIGILL SIGBUS SIGFPE SIGABRT
commands
silent
continue
end

continue
detach
quit
