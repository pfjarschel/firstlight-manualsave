#!/usr/bin/env python3
import sys, struct, subprocess, re

def _game_exe():
    """007FirstLight.exe in $GAME_DIR, or in GAME_DIR from tools/local.env."""
    import os
    game_dir = os.environ.get("GAME_DIR")
    env_file = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../local.env")
    if not game_dir and os.path.exists(env_file):
        for line in open(env_file):
            m = re.match(r'\s*(?:export\s+)?GAME_DIR=["\']?(.*?)["\']?\s*$', line)
            if m:
                game_dir = os.path.expanduser(m.group(1))
    if not game_dir:
        sys.exit("Set GAME_DIR (the game's Retail folder) in the environment or in tools/local.env")
    return os.path.join(game_dir, "007FirstLight.exe")


EXE = _game_exe()
with open(EXE, "rb") as f:
    DATA = f.read()

pe_off = struct.unpack_from("<I", DATA, 0x3c)[0]
_, _, nsec, _, _, _, optsz, _ = struct.unpack_from("<4sHHIIIHH", DATA, pe_off)
IMAGE_BASE = struct.unpack_from("<Q", DATA, pe_off + 24 + 24)[0]
SECTIONS = []
off = pe_off + 24 + optsz
for i in range(nsec):
    name, vsz, vaddr, rsz, rptr, _, _, _, _, sflags = struct.unpack_from("<8sIIIIIIHHI", DATA, off + i*40)
    SECTIONS.append((name.rstrip(b"\x00").decode(), vaddr, vsz, rptr, rsz))

def va_to_off(va):
    rva = va - IMAGE_BASE
    for _, sva, vsz, rp, rsz in SECTIONS:
        if sva <= rva < sva + rsz:
            return rp + (rva - sva)
    return None

def read_str(va):
    foff = va_to_off(va)
    if foff is None:
        return None
    chunk = DATA[foff:foff+128]
    end = chunk.find(b"\x00")
    if end == -1 or end < 2:
        return None
    s = chunk[:end]
    if all(32 <= b < 127 for b in s):
        return s.decode()
    return None

def read_zstr(va):
    foff = va_to_off(va)
    if foff is None or foff + 16 > len(DATA):
        return None
    flags, ptr = struct.unpack_from("<Q Q", DATA, foff)
    length = flags & 0x3fffffff
    if (flags & 0x80000000) and 1 <= length <= 256 and IMAGE_BASE <= ptr < IMAGE_BASE + 0x7000000:
        s = read_str(ptr)
        if s is not None:
            return s
    return None

def disasm(start, stop):
    out = subprocess.check_output([
        "llvm-objdump", "-d", "--x86-asm-syntax=intel",
        f"--start-address={hex(start)}", f"--stop-address={hex(stop)}",
        EXE
    ], text=True)
    for line in out.splitlines():
        if not line or line.startswith(EXE) or line.startswith("Disassembly") or re.match(r"^[0-9a-f]{16}:$", line):
            continue
        line = re.sub(r" <[^>]+>", "", line)
        m = re.search(r"# (0x[0-9a-f]+)", line)
        note = ""
        if m:
            addr = int(m.group(1), 16)
            s = read_str(addr)
            if s:
                note = f'  ; STR "{s}"'
            else:
                zs = read_zstr(addr)
                if zs is not None:
                    note = f'  ; ZSTR "{zs}"'
        print(line + note)

if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "dis":
        start = int(sys.argv[2], 16)
        stop = int(sys.argv[3], 16) if len(sys.argv) > 3 else start + 0x150
        disasm(start, stop)
    elif cmd == "str":
        addr = int(sys.argv[2], 16)
        print(hex(addr), repr(read_str(addr)), repr(read_zstr(addr)))
