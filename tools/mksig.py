#!/usr/bin/env python3
"""Generate unique byte signatures for ManualSave's game addresses.

For every entry, disassembles from its address, wildcards the bytes that hold
absolute-address information (rip-relative displacements, rel32 call/jmp
targets) and grows the pattern instruction by instruction until it is at least
`min_len` bytes long and resolves unambiguously (see the kinds below). Struct
field offsets and other immediates stay literal, so a layout change breaks the
match.

Prints the C++ table used by ManualSave/Src/Signatures.cpp.
"""
import re
import struct
import subprocess
import sys

def _game_exe():
    """007FirstLight.exe in $GAME_DIR, or in GAME_DIR from tools/local.env."""
    import os
    game_dir = os.environ.get("GAME_DIR")
    env_file = os.path.join(os.path.dirname(os.path.abspath(__file__)), "local.env")
    if not game_dir and os.path.exists(env_file):
        for line in open(env_file):
            m = re.match(r'\s*(?:export\s+)?GAME_DIR=["\']?(.*?)["\']?\s*$', line)
            if m:
                game_dir = os.path.expanduser(m.group(1))
    if not game_dir:
        sys.exit("Set GAME_DIR (the game's Retail folder) in the environment or in tools/local.env")
    return os.path.join(game_dir, "007FirstLight.exe")


EXE = _game_exe()

# (name, kind, address, min_len[, target])
#   func:   the match is the function itself; must match exactly once.
#   ref:    the match starts at an instruction referencing a global through a
#           rip-relative operand; the global's address is the result. May match
#           several times as long as every match references the same global.
#   caller: a small function told apart from look-alikes (e.g. a run of
#           near-identical command wrappers) by what it calls: exactly one
#           match may call `target`, an earlier func entry.
#   guard:  only has to match once (checks offsets we rely on still exist).
ENTRIES = [
    ("RequestSpawnpointSave", "func", 0x141588510, 0x60),
    ("RestartLastSpawnpoint", "func", 0x14156e690, 0x40),
    ("RestartLastSpawnpointCmd", "caller", 0x14156ac30, 0x30, "RestartLastSpawnpoint"),
    ("ContinueFromSaveCmd", "func", 0x1412f13f0, 0x3a),
    ("CheckCanSaveNow", "func", 0x14158a130, 0x227),
    ("CaptureSnapshot", "func", 0x141587c40, 0x20),
    ("SaveCurrentSlot", "func", 0x14156f190, 0x30),
    ("IsPlayerInUnsafeActionState", "func", 0x141589f50, 0x20),
    ("LoadSlot", "func", 0x14157b490, 0xc0),
    ("SetFromSave", "func", 0x14157d380, 0x40),
    ("VariantAssign", "func", 0x14005b250, 0x40),
    ("VariantDestroy", "func", 0x14005b430, 0x30),
    ("GameManager", "ref", 0x14156ac4a, 0x16),  # in the command wrappers, which all pass the game manager
    ("GameManagerVtbl", "ref", 0x14156b83f, 0x10),
    ("ActiveCheckpoint", "ref", 0x14158a39c, 0x9f),  # through the +0x170 state check and the save blocker test
    ("SaveBlocker", "ref", 0x14158a42e, 0x10),
    ("GameplayWorldState", "ref", 0x14158a208, 0x10),
    ("InvalidPlayerId1", "ref", 0x14158a1d9, 0x10),
    ("InvalidPlayerId2", "ref", 0x14158a255, 0x10),
    ("DynamicObjectType", "ref", 0x14156d592, 0x10),
    ("EmptyVariant", "ref", 0x14156d5a4, 0x10),
    ("GuardStateGameplay", "guard", 0x14156fe59, 0x10),     # cmp [GameManager+0xdec], 13
    ("GuardLoadMode", "guard", 0x14156f957, 0x10),          # mov [GameManager+0xdf4], mode
    ("GuardGameStateLayout", "guard", 0x14156d040, 0xb9),   # LoadCurrentSlot: +0x8f8 game state, +0xca0 game save
    ("GuardSlotUnpack", "guard", 0x14156d5bc, 0x40),        # ZDynamicObject entry layout
    ("GuardCheckpointName", "guard", 0x14157d4ed, 0x10),    # lea rcx, [GameState+0xe0]
]

LINE = re.compile(r"^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)\s*(.*)$")
BRANCH = re.compile(r"^(call|jmp|j[a-z]+)\s+0x([0-9a-f]+)$")
RIPREF = re.compile(r"# 0x([0-9a-f]+)")

data = open(EXE, "rb").read()
pe = struct.unpack_from("<I", data, 0x3c)[0]
nsec = struct.unpack_from("<H", data, pe + 6)[0]
optsz = struct.unpack_from("<H", data, pe + 20)[0]
image_base = struct.unpack_from("<Q", data, pe + 24 + 24)[0]
for i in range(nsec):
    name, vsz, vaddr, rsz, rptr = struct.unpack_from("<8sIIII", data, pe + 24 + optsz + i * 40)
    if name.rstrip(b"\0") == b".text":
        text = data[rptr:rptr + rsz]
        text_va = image_base + vaddr


def instructions(start, length):
    out = subprocess.check_output(
        ["llvm-objdump", "-d", "--x86-asm-syntax=intel",
         f"--start-address={start:#x}", f"--stop-address={start + length + 16:#x}", EXE],
        text=True,
    )
    for line in out.splitlines():
        m = LINE.match(line)
        if not m:
            continue
        addr = int(m.group(1), 16)
        raw = bytes(int(b, 16) for b in m.group(2).split())
        asm = re.sub(r" <[^>]+>", "", m.group(3)).strip()
        yield addr, raw, asm


def wildcard(addr, raw, asm):
    """Returns (pattern bytes with None for wildcards, disp offset or None)."""
    pat = list(raw)
    target = None
    b = BRANCH.match(asm)
    r = RIPREF.search(asm)

    if b and len(raw) >= 5 and raw[0] in (0xe8, 0xe9) or (b and len(raw) >= 6 and raw[0] == 0x0f and 0x80 <= raw[1] <= 0x8f):
        target = int(b.group(2), 16)
    elif r and "rip" in asm:
        target = int(r.group(1), 16)

    if target is None:
        return pat, None

    disp = (target - (addr + len(raw))) & 0xffffffff
    needle = struct.pack("<I", disp)
    pos = raw.rfind(needle)
    if pos < 0:
        sys.exit(f"can't locate displacement at {addr:#x}: {asm}")
    for k in range(4):
        pat[pos + k] = None
    return pat, pos


def regex(pat):
    # Lookahead, so overlapping matches count too (e.g. near-identical command
    # wrappers packed closer together than the pattern is long).
    body = b"".join(b"." if x is None else re.escape(bytes([x])) for x in pat)
    return re.compile(b"(?=" + body + b")", re.DOTALL)


def rel32_target(hit, disp_off, instr_end):
    return text_va + hit + instr_end + struct.unpack_from("<i", text, hit + disp_off)[0]


def build(name, kind, addr, min_len, target=None):
    """Returns (pattern, (disp offset, instruction end)). For ref that's the
    first instruction's operand, for caller the call to `target`."""
    pat, first, call = [], None, None
    for iaddr, raw, asm in instructions(addr, max(min_len, 0x40) + 0x200):
        p, disp = wildcard(iaddr, raw, asm)
        if first is None:
            first = (disp, len(raw))
        b = BRANCH.match(asm)
        if kind == "caller" and call is None and b and asm.startswith("call") and int(b.group(2), 16) == target:
            call = (iaddr - addr + disp, iaddr - addr + len(raw))
        pat += p
        if len(pat) < min_len:
            continue
        hits = [m.start() for m in regex(pat).finditer(text)]
        if kind == "ref":
            if first[0] is None:
                sys.exit(f"{name}: first instruction has no rip-relative operand")
            results = {rel32_target(h, *first) for h in hits}
            if len(results) == 1 and text_va + hits[0] <= addr and addr - text_va in hits:
                return pat, first
        elif kind == "caller":
            if call is None:
                continue
            callers = [h for h in hits if rel32_target(h, *call) == target]
            if callers == [addr - text_va]:
                return pat, call
        elif len(hits) == 1:
            if text_va + hits[0] != addr:
                sys.exit(f"{name}: unique match at wrong address")
            return pat, first
    sys.exit(f"{name}: no unambiguous signature")


print("// Generated by tools/mksig.py for the 007FirstLight.exe build of 2026-11-28.")
funcs = {}
for name, kind, addr, min_len, *rest in ENTRIES:
    target = funcs[rest[0]] if rest else None
    pat, (disp, ilen) = build(name, kind, addr, min_len, target)
    if kind == "func":
        funcs[name] = addr
    text_pat = " ".join("??" if x is None else f"{x:02X}" for x in pat)
    kind_enum = {"func": "Function", "ref": "Reference", "caller": "Caller", "guard": "Guard"}[kind]
    extra = f", {disp}, {ilen}" if kind in ("ref", "caller") else ", 0, 0"
    extra += f', "{rest[0]}"' if rest else ", nullptr"
    print(f'    {{"{name}", ESig::{kind_enum}, "{text_pat}"{extra}}}, // {addr:#x}, {len(pat)} bytes')
