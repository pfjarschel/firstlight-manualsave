#!/usr/bin/env python3
"""Decode a 007 First Light data.save (XOR + zlib) to raw Glacier binary."""
import sys, zlib

KEY = bytes([0x1d, 0xb5, 0x6d, 0x03, 0x01, 0x00, 0x10, 0x01])

def decode(path):
    raw = open(path, "rb").read()
    x = bytes(b ^ KEY[i % 8] for i, b in enumerate(raw))
    try:
        return zlib.decompress(x)
    except zlib.error:
        return x  # index.save is not compressed

if __name__ == "__main__":
    out = decode(sys.argv[1])
    if len(sys.argv) > 2:
        open(sys.argv[2], "wb").write(out)
    else:
        sys.stdout.buffer.write(out)
