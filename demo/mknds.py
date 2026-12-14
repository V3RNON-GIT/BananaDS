#!/usr/bin/env python3
"""Pack raw ARM9/ARM7 binaries into a minimal .nds: mknds.py arm9.bin arm7.bin out.nds"""
import struct, sys
arm9, arm7 = (open(p, "rb").read() for p in sys.argv[1:3])
pad = lambda b: b + b"\0" * (-len(b) % 512)
h = bytearray(0x4000)
h[0:12] = b"BANANADEMO".ljust(12, b"\0")
off9 = 0x4000; off7 = off9 + len(pad(arm9))
struct.pack_into("<4I", h, 0x20, off9, 0x02000000, 0x02000000, len(arm9))
struct.pack_into("<4I", h, 0x30, off7, 0x037F8000, 0x037F8000, len(arm7))
open(sys.argv[3], "wb").write(h + pad(arm9) + pad(arm7))
