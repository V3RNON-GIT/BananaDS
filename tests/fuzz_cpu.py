#!/usr/bin/env python3
"""Run random ARM/Thumb instructions on BananaDS and Unicorn (ARM946) and compare."""
import ctypes, random, struct, sys, collections
from unicorn import *
from unicorn.arm_const import *

lib = ctypes.CDLL(sys.argv[1])
CODE, DATA = 0x1000, 0x8000
REGS = [UC_ARM_REG_R0 + i for i in range(13)] + [UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC]
rnd = random.Random(1234)
R = rnd.randrange

def val():
    return rnd.choice([0, 1, 2, 31, 32, 33, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, R(1 << 32), R(1 << 32), R(256)])
def lo(n=13): return R(n)          # avoid SP/LR/PC
def distinct(n): return rnd.sample(range(13), n)

def a_dp():
    op, s = R(16), R(2)
    if 8 <= op <= 11: s = 1
    w = 0xE0000000 | op << 21 | s << 20 | lo() << 16 | lo() << 12
    k = R(3)
    if k == 0: return w | 1 << 25 | R(4096), {}
    if k == 1: return w | R(32) << 7 | R(4) << 5 | lo(), {}
    return w | lo() << 8 | R(4) << 5 | 0x10 | lo(), {}
def a_mul():
    a, b, c, d = distinct(4)
    if R(2): return 0xE0000090 | R(2) << 21 | R(2) << 20 | a << 16 | b << 12 | c << 8 | d, {}
    return 0xE0800090 | R(4) << 21 | R(2) << 20 | a << 16 | b << 12 | c << 8 | d, {}
def a_dsp():
    a, b, c, d = distinct(4)
    k = R(3)
    if k == 0: return 0xE1000080 | R(4) << 21 | a << 16 | b << 12 | c << 8 | R(2) << 6 | R(2) << 5 | d, {}
    if k == 1: return 0xE1000050 | R(4) << 21 | a << 16 | b << 12 | d, {}
    return 0xE16F0F10 | a << 12 | d, {}
def a_single():
    rn, rd, rm = distinct(3)
    p, u, b, w, l, reg = R(2), R(2), R(2), R(2), R(2), R(2)
    if not p: w = 0
    op = 0xE4000000 | p << 24 | u << 23 | b << 22 | w << 21 | l << 20 | rn << 16 | rd << 12
    if reg: op |= 1 << 25 | R(3) << 7 | R(4) << 5 | rm
    else: op |= R(64) if b else R(16) * 4
    fix = {rn: DATA + R(64) * 4, rm: R(16) * 4}
    if reg: fix[rm] = R(8) * 4; op &= ~(0x1F << 7 | 3 << 5)
    return op, fix
def a_half():
    rn, rd, rm = distinct(3)
    p, u, i, w = R(2), R(2), R(2), R(2)
    if not p: w = 0
    l, sh = rnd.choice([(1, 1), (1, 2), (1, 3), (0, 1), (0, 2), (0, 3)])
    size = 8 if (not l and sh > 1) else (1 if (l and sh == 2) else 2)
    if size == 8:
        rd = rnd.choice([0, 2, 4, 6, 8, 10])
        rn, rm = rnd.sample([x for x in range(13) if x not in (rd, rd + 1)], 2)
    off = R(16) * size
    op = 0xE0000090 | p << 24 | u << 23 | i << 22 | w << 21 | l << 20 | rn << 16 | rd << 12 | sh << 5
    op |= ((off & 0xF0) << 4 | (off & 15)) if i else rm
    return op, {rn: DATA + R(32) * 8, rm: off}
def a_block():
    rn = lo(); l = R(2); w = R(2)
    lst = R(1, 0x2000)
    if w: lst &= ~(1 << rn)
    lst = lst or (1 << ((rn + 1) % 13))
    return 0xE8000000 | R(2) << 24 | R(2) << 23 | w << 21 | l << 20 | rn << 16 | lst, {rn: DATA + R(32) * 4}
def a_swp():
    a, b, c = distinct(3)
    return 0xE1000090 | R(2) << 22 | a << 16 | b << 12 | c, {a: DATA + R(32) * 4}

def thumb():
    while True:
        op = R(0xE000)
        top = op >> 12
        fix = {}
        if top == 4 and op & 0x800: return op, fix
        if (op & 0xFC00) == 0x4400:
            d = (op & 7) | (op >> 4 & 8); m = op >> 3 & 15
            if (op >> 8 & 3) == 3 or d == 15 or m == 15: continue
            if (op >> 8 & 3) == 1 and d < 8 and m < 8: continue
            return op, fix
        if top == 5:
            rb, ro = op >> 3 & 7, op >> 6 & 7
            if rb == ro: continue
            kind = op >> 9 & 7
            size = [4, 2, 1, 1, 4, 2, 1, 2][kind]
            return op, {rb: DATA + R(32) * 4, ro: R(32) * size}
        if top in (6, 7, 8):
            return op, {op >> 3 & 7: DATA + R(32) * 4}
        if top == 9 or top == 10: return op, fix
        if top == 11:
            if (op & 0xFF00) == 0xB000: return op, fix
            if (op & 0xF600) == 0xB400 and (op & 0x1FF): return op & ~(0x100 if op & 0x800 else 0) | (1 if not op & 0xFF else 0), fix
            continue
        if top == 12:
            rb = op >> 8 & 7; lst = op & 0xFF & ~(1 << rb)
            if not lst: continue
            return (op & 0xFF00) | lst, {rb: DATA + R(32) * 4}
        if top == 13 and (op >> 8 & 15) >= 14: continue
        return op, fix

def run(name, gen, is_thumb, count):
    fails = 0; first = None
    for n in range(count):
        op, fix = gen()
        mem = bytearray(0x10000)
        mem[DATA - 0x100:DATA + 0x400] = rnd.randbytes(0x500)
        mem[CODE:CODE + 4] = struct.pack('<I', op)
        regs = [val() for _ in range(16)]
        regs[13] = DATA + 0x200; regs[15] = CODE
        for k, v in fix.items(): regs[k] = v
        cpsr = 0x1F | R(16) << 28 | (0x20 if is_thumb else 0)

        uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        uc.ctl_set_cpu_model(UC_CPU_ARM_946)
        uc.mem_map(0, 0x10000); uc.mem_write(0, bytes(mem))
        uc.reg_write(UC_ARM_REG_CPSR, cpsr)
        for i in range(16): uc.reg_write(REGS[i], regs[i])
        try: uc.emu_start(CODE | is_thumb, 0, count=1)
        except UcError: continue            # reference rejects it: not comparable
        want = [uc.reg_read(x) for x in REGS]
        wcpsr = uc.reg_read(UC_ARM_REG_CPSR)
        wmem = bytes(uc.mem_read(0, 0x10000))

        cm = (ctypes.c_uint8 * 0x10000).from_buffer_copy(mem)
        cr = (ctypes.c_uint32 * 16)(*regs); cc = ctypes.c_uint32(cpsr)
        lib.run_one(cm, cr, ctypes.byref(cc), 1)
        got = list(cr)
        mask = 0xF8000020
        if got != want or (cc.value & mask) != (wcpsr & mask) or bytes(cm) != wmem:
            fails += 1
            if first is None:
                diff = {i: (hex(regs[i]), hex(got[i]), hex(want[i])) for i in range(16) if got[i] != want[i]}
                first = f"op={op:08x} in_cpsr={cpsr:08x} reg(in,got,want)={diff} cpsr {cc.value:08x}/{wcpsr:08x} mem_same={bytes(cm)==wmem}"
    print(f"{name:8} {count:6} cases  {fails} mismatches", "" if not first else "\n   " + first)
    return fails

total = 0
for name, gen, t, c in [("alu", a_dp, 0, 6000), ("mul", a_mul, 0, 1500), ("dsp", a_dsp, 0, 2000),
                        ("ldr/str", a_single, 0, 3000), ("half/dbl", a_half, 0, 3000),
                        ("ldm/stm", a_block, 0, 2000), ("swp", a_swp, 0, 500), ("thumb", thumb, 1, 8000)]:
    total += run(name, gen, t, c)
sys.exit(1 if total else 0)
