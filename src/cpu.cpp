#include "cpu.h"

static inline u32 ror(u32 v, u32 n) { n &= 31; return n ? (v >> n) | (v << (32 - n)) : v; }

// type: 0 LSL, 1 LSR, 2 ASR, 3 ROR. `reg` selects register-specified amount semantics.
static u32 shift(u32 v, u32 type, u32 n, bool reg, bool& c) {
    if (reg) { if (n == 0) return v; }
    else if (n == 0) {
        if (type == 0) return v;
        if (type == 3) { bool in = c; c = v & 1; return (v >> 1) | (u32(in) << 31); }  // RRX
        n = 32;
    }
    switch (type) {
    case 0: if (n < 32) { c = (v >> (32 - n)) & 1; return v << n; }
            c = n == 32 ? v & 1 : 0; return 0;
    case 1: if (n < 32) { c = (v >> (n - 1)) & 1; return v >> n; }
            c = n == 32 ? v >> 31 : 0; return 0;
    case 2: if (n < 32) { c = (v >> (n - 1)) & 1; return u32(s32(v) >> n); }
            c = v >> 31; return u32(s32(v) >> 31);
    default: { u32 res = ror(v, n); c = res >> 31; return res; }
    }
}

int Cpu::bankOf(u32 mode) {
    switch (mode & 0x1F) {
    case 0x11: return 1; case 0x12: return 2; case 0x13: return 3;
    case 0x17: return 4; case 0x1B: return 5; default: return 0;
    }
}

u32* Cpu::spsr() { int b = bankOf(cpsr); return b ? &spsrBank[b] : nullptr; }

void Cpu::setCpsr(u32 v) {
    v |= 0x10;
    int o = bankOf(cpsr), n = bankOf(v);
    if (o != n) {
        bank13[o] = r[13]; bank14[o] = r[14];
        r[13] = bank13[n]; r[14] = bank14[n];
        if (o == 1 || n == 1) {
            u32* save = o == 1 ? fiqHi : usrHi;
            u32* load = n == 1 ? fiqHi : usrHi;
            for (int i = 0; i < 5; i++) { save[i] = r[8 + i]; r[8 + i] = load[i]; }
        }
    }
    cpsr = v;
}

void Cpu::reset(u32 entry, u32 spSys, u32 spIrq, u32 spSvc) {
    for (auto& x : r) x = 0;
    for (int i = 0; i < 6; i++) bank13[i] = bank14[i] = spsrBank[i] = 0;
    cpsr = 0x1F; halted = waitingIrq = false;
    r[13] = spSys; bank13[2] = spIrq; bank13[3] = spSvc;
    r[12] = r[14] = entry;
    jumpX(entry);
}

void Cpu::jump(u32 a) { r[15] = a & ((cpsr & FT) ? ~1u : ~3u); branched = true; }
void Cpu::jumpX(u32 a) { flag(FT, a & 1); jump(a); }

// Between steps r[15] holds the next instruction address. During execution it reads as +8 / +4.
void Cpu::step() {
    if (halted) return;
    instrAddr = r[15];
    branched = false;
    if (cpsr & FT) {
        u16 op = bus.code16(instrAddr);
        r[15] = instrAddr + 4;
        thumb(op);
        if (!branched) r[15] = instrAddr + 2;
    } else {
        u32 op = bus.code32(instrAddr);
        r[15] = instrAddr + 8;
        u32 c = op >> 28;
        if (c == 0xF) unconditional(op);
        else if (c == 0xE || cond(c)) arm(op);
        if (!branched) r[15] = instrAddr + 4;
    }
}

bool Cpu::cond(u32 c) const {
    bool n = cpsr & FN, z = cpsr & FZ, cf = cpsr & FC, v = cpsr & FV;
    switch (c) {
    case 0: return z;            case 1: return !z;
    case 2: return cf;           case 3: return !cf;
    case 4: return n;            case 5: return !n;
    case 6: return v;            case 7: return !v;
    case 8: return cf && !z;     case 9: return !cf || z;
    case 10: return n == v;      case 11: return n != v;
    case 12: return !z && n == v; case 13: return z || n != v;
    default: return true;
    }
}

void Cpu::exception(u32 mode, u32 vector, u32 lr) {
    u32 old = cpsr;
    setCpsr((cpsr & ~0x3Fu) | mode | FI);
    spsrBank[bankOf(mode)] = old;
    r[14] = lr;
    jump(vectorBase + vector);
}

void Cpu::irq() {
    halted = false;
    if (cpsr & FI) return;
    exception(0x12, 0x18, r[15] + 4);
}

void Cpu::undefined() { exception(0x1B, 0x04, instrAddr + ((cpsr & FT) ? 2 : 4)); }

void Cpu::softwareInt(u32 num) {
    if (bus.swi(num)) return;
    exception(0x13, 0x08, instrAddr + ((cpsr & FT) ? 2 : 4));
}

u32 Cpu::addc(u32 a, u32 b, u32 carry, bool s) {
    u64 wide = u64(a) + b + carry;
    u32 res = u32(wide);
    if (s) { setNZ(res); flag(FC, wide >> 32); flag(FV, (~(a ^ b) & (a ^ res)) >> 31); }
    return res;
}

u32 Cpu::ldr32(u32 a) { return ror(bus.read32(a & ~3u), (a & 3) * 8); }
u32 Cpu::ldr16(u32 a) {
    u32 v = bus.read16(a & ~1u);
    return (!v5 && (a & 1)) ? ror(v, 8) : v;
}
u32 Cpu::ldrs16(u32 a) {
    if (!v5 && (a & 1)) return u32(s32(s8(bus.read8(a))));
    return u32(s32(s16(bus.read16(a & ~1u))));
}
u32 Cpu::sat(s64 v) {
    if (v > 0x7FFFFFFFll) { cpsr |= FQ; return 0x7FFFFFFF; }
    if (v < -0x80000000ll) { cpsr |= FQ; return 0x80000000; }
    return u32(v);
}

// ---------------------------------------------------------------- ARM state

void Cpu::unconditional(u32 op) {
    if (!v5) return;                                   // NV never executes on ARMv4
    if ((op & 0x0E000000) == 0x0A000000) {             // BLX imm
        u32 target = r[15] + u32(s32(op << 8) >> 6) + ((op >> 23) & 2);
        r[14] = instrAddr + 4;
        cpsr |= FT;
        jump(target);
    } else if ((op & 0x0D70F000) != 0x0550F000) {      // anything but PLD
        undefined();
    }
}

void Cpu::arm(u32 op) {
    switch ((op >> 25) & 7) {
    case 0:
        if ((op & 0x90) == 0x90) mulExtra(op);
        else if ((op & 0x01900000) == 0x01000000) misc(op);
        else dataProc(op);
        break;
    case 1:
        if ((op & 0x01900000) == 0x01000000) {
            if (op & (1 << 21)) misc(op);               // MSR immediate
            else undefined();
        } else dataProc(op);
        break;
    case 2: single(op); break;
    case 3: if (op & 0x10) undefined(); else single(op); break;
    case 4:
        block((op >> 16) & 15, op & 0xFFFF, op & (1 << 20), op & (1 << 24),
              op & (1 << 23), op & (1 << 21), op & (1 << 22));
        break;
    case 5: {
        u32 target = r[15] + u32(s32(op << 8) >> 6);
        if (op & (1 << 24)) r[14] = instrAddr + 4;
        jump(target);
        break;
    }
    case 6: undefined(); break;
    case 7:
        if (op & (1 << 24)) { softwareInt((op >> 16) & 0xFF); break; }
        if ((op & 0x10) && ((op >> 8) & 15) == 15 && v5) {        // MCR / MRC p15
            u32 id = (((op >> 16) & 15) << 8) | ((op & 15) << 4) | ((op >> 5) & 7);
            u32 rd = (op >> 12) & 15;
            if (op & (1 << 20)) {
                u32 v = bus.cp15Read(id);
                if (rd == 15) cpsr = (cpsr & 0x0FFFFFFF) | (v & 0xF0000000);
                else r[rd] = v;
            } else bus.cp15Write(id, r[rd]);
        } else undefined();
        break;
    }
}

void Cpu::dataProc(u32 op) {
    u32 code = (op >> 21) & 15, rn = (op >> 16) & 15, rd = (op >> 12) & 15;
    bool s = op & (1 << 20);
    bool carry = cpsr & FC;
    const u32 cin = carry;
    u32 a = r[rn], b;
    if (op & (1 << 25)) {
        u32 rot = ((op >> 8) & 15) * 2;
        b = ror(op & 0xFF, rot);
        if (rot) carry = b >> 31;
    } else {
        u32 rm = op & 15, v = r[rm], n;
        bool byReg = op & 0x10;
        if (byReg) {
            n = r[(op >> 8) & 15] & 0xFF;
            if (rm == 15) v += 4;
            if (rn == 15) a += 4;
        } else n = (op >> 7) & 31;
        b = shift(v, (op >> 5) & 3, n, byReg, carry);
    }

    // S with Rd=15 restores CPSR from SPSR instead of setting flags.
    bool restore = s && rd == 15 && (code < 8 || code > 11);
    bool fl = s && !restore;
    u32 res = 0;
    bool logical = false, write = true;
    switch (code) {
    case 0: res = a & b; logical = true; break;
    case 1: res = a ^ b; logical = true; break;
    case 2: res = addc(a, ~b, 1, fl); break;
    case 3: res = addc(b, ~a, 1, fl); break;
    case 4: res = addc(a, b, 0, fl); break;
    case 5: res = addc(a, b, cin, fl); break;
    case 6: res = addc(a, ~b, cin, fl); break;
    case 7: res = addc(b, ~a, cin, fl); break;
    case 8: res = a & b; logical = true; write = false; break;
    case 9: res = a ^ b; logical = true; write = false; break;
    case 10: addc(a, ~b, 1, true); write = false; break;
    case 11: addc(a, b, 0, true); write = false; break;
    case 12: res = a | b; logical = true; break;
    case 13: res = b; logical = true; break;
    case 14: res = a & ~b; logical = true; break;
    case 15: res = ~b; logical = true; break;
    }
    if (logical && fl) { setNZ(res); flag(FC, carry); }
    if (restore) { if (u32* sp = spsr()) setCpsr(*sp); }
    if (write) setReg(rd, res);
}

// MRS/MSR, BX/BLX, CLZ, saturating and halfword multiply instructions.
void Cpu::misc(u32 op) {
    u32 kind = (op >> 4) & 15, sel = (op >> 21) & 3;
    u32 rn = (op >> 16) & 15, rd = (op >> 12) & 15, rs = (op >> 8) & 15, rm = op & 15;

    if (!(op & (1 << 25)) && (op & 0x80)) {                   // SMLAxy family
        if (!v5) return undefined();
        u32 x = (op >> 5) & 1, y = (op >> 6) & 1;
        s32 a = s16(r[rm] >> (x * 16)), b = s16(r[rs] >> (y * 16));
        u32 dst = rn, acc = rd;
        switch (sel) {
        case 0: {
            s64 sum = s64(a * b) + s32(r[acc]);
            if (sum != s32(sum)) cpsr |= FQ;
            setReg(dst, u32(sum));
            break;
        }
        case 1: {
            s32 prod = s32((s64(s32(r[rm])) * b) >> 16);
            if (x) setReg(dst, u32(prod));                    // SMULWy
            else {                                            // SMLAWy
                s64 sum = s64(prod) + s32(r[acc]);
                if (sum != s32(sum)) cpsr |= FQ;
                setReg(dst, u32(sum));
            }
            break;
        }
        case 2: {
            u64 sum = (u64(r[dst]) << 32 | r[acc]) + u64(s64(a * b));
            setReg(acc, u32(sum)); setReg(dst, u32(sum >> 32));
            break;
        }
        case 3: setReg(dst, u32(a * b)); break;
        }
        return;
    }

    bool immediate = op & (1 << 25);
    if (immediate || kind == 0) {
        if (op & (1 << 21)) {                                 // MSR
            u32 v = immediate ? ror(op & 0xFF, ((op >> 8) & 15) * 2) : r[rm];
            u32 mask = 0;
            if (op & (1 << 16)) mask |= 0x000000FF;
            if (op & (1 << 17)) mask |= 0x0000FF00;
            if (op & (1 << 18)) mask |= 0x00FF0000;
            if (op & (1 << 19)) mask |= 0xFF000000;
            if (op & (1 << 22)) { if (u32* sp = spsr()) *sp = (*sp & ~mask) | (v & mask); }
            else {
                if ((cpsr & 0x1F) == 0x10) mask &= 0xFF000000;
                mask &= ~FT;
                setCpsr((cpsr & ~mask) | (v & mask));
            }
        } else {                                              // MRS
            u32* sp = spsr();
            setReg(rd, (op & (1 << 22)) && sp ? *sp : cpsr);
        }
        return;
    }
    switch (kind) {
    case 1:
        if (sel == 1) jumpX(r[rm]);                           // BX
        else if (sel == 3 && v5) {                            // CLZ
            u32 v = r[rm];
            setReg(rd, v ? __builtin_clz(v) : 32);
        } else undefined();
        break;
    case 3:
        if (sel == 1 && v5) {                                 // BLX reg
            u32 t = r[rm];
            r[14] = instrAddr + 4;
            jumpX(t);
        } else undefined();
        break;
    case 5: {                                                 // QADD QSUB QDADD QDSUB
        if (!v5) return undefined();
        s64 a = s32(r[rm]), b = s32(r[rn]);
        if (sel & 2) b = s32(sat(b * 2));
        setReg(rd, sat((sel & 1) ? a - b : a + b));
        break;
    }
    default: undefined();
    }
}

// Multiplies, SWP, and halfword / signed / doubleword transfers.
void Cpu::mulExtra(u32 op) {
    u32 rn = (op >> 16) & 15, rd = (op >> 12) & 15, rs = (op >> 8) & 15, rm = op & 15;
    u32 sh = (op >> 5) & 3;
    if (sh == 0) {
        if (op & (1 << 24)) {                                 // SWP / SWPB
            u32 a = r[rn], src = r[rm];
            if (op & (1 << 22)) { u32 v = bus.read8(a); bus.write8(a, u8(src)); setReg(rd, v); }
            else { u32 v = ldr32(a); bus.write32(a & ~3u, src); setReg(rd, v); }
            return;
        }
        bool s = op & (1 << 20), acc = op & (1 << 21);
        if (!(op & (1 << 23))) {                              // MUL / MLA
            u32 res = r[rm] * r[rs] + (acc ? r[rd] : 0);
            setReg(rn, res);
            if (s) setNZ(res);
        } else {                                              // xMULL / xMLAL
            u64 res = (op & (1 << 22)) ? u64(s64(s32(r[rm])) * s64(s32(r[rs])))
                                       : u64(r[rm]) * u64(r[rs]);
            if (acc) res += u64(r[rn]) << 32 | r[rd];
            setReg(rd, u32(res)); setReg(rn, u32(res >> 32));
            if (s) { flag(FN, res >> 63); flag(FZ, res == 0); }
        }
        return;
    }
    bool pre = op & (1 << 24), up = op & (1 << 23), imm = op & (1 << 22);
    bool wb = op & (1 << 21), load = op & (1 << 20);
    u32 off = imm ? ((op >> 4) & 0xF0) | (op & 0x0F) : r[rm];
    u32 base = r[rn];
    u32 moved = up ? base + off : base - off;
    u32 addr = pre ? moved : base;
    bool writeback = !pre || wb;
    if (load) {
        u32 v = sh == 1 ? ldr16(addr) : sh == 2 ? u32(s32(s8(bus.read8(addr)))) : ldrs16(addr);
        if (writeback) setReg(rn, moved);
        loadReg(rd, v);
    } else if (sh == 1) {                                     // STRH
        bus.write16(addr & ~1u, u16(r[rd] + (rd == 15 ? 4 : 0)));
        if (writeback) setReg(rn, moved);
    } else {                                                  // LDRD (sh=2) / STRD (sh=3)
        if (!v5 || (rd & 1)) return undefined();
        u32 a = addr & ~3u;
        if (sh == 2) {
            u32 lo = bus.read32(a), hi = bus.read32(a + 4);
            if (writeback) setReg(rn, moved);
            r[rd] = lo;
            loadReg(rd + 1, hi);
        } else {
            bus.write32(a, r[rd]);
            bus.write32(a + 4, r[rd + 1]);
            if (writeback) setReg(rn, moved);
        }
    }
}

void Cpu::single(u32 op) {
    u32 rn = (op >> 16) & 15, rd = (op >> 12) & 15;
    bool pre = op & (1 << 24), up = op & (1 << 23), byte = op & (1 << 22);
    bool wb = op & (1 << 21), load = op & (1 << 20);
    u32 off;
    if (op & (1 << 25)) {
        bool c = cpsr & FC;
        off = shift(r[op & 15], (op >> 5) & 3, (op >> 7) & 31, false, c);
    } else off = op & 0xFFF;
    u32 base = r[rn];
    u32 moved = up ? base + off : base - off;
    u32 addr = pre ? moved : base;
    bool writeback = !pre || wb;
    if (load) {
        u32 v = byte ? bus.read8(addr) : ldr32(addr);
        if (writeback) setReg(rn, moved);
        loadReg(rd, v);
    } else {
        u32 v = r[rd] + (rd == 15 ? 4 : 0);
        if (byte) bus.write8(addr, u8(v)); else bus.write32(addr & ~3u, v);
        if (writeback) setReg(rn, moved);
    }
}

void Cpu::block(u32 rn, u32 list, bool load, bool pre, bool up, bool wb, bool sbit) {
    u32 base = r[rn];
    u32 bytes = __builtin_popcount(list) * 4;
    if (!list) {                       // empty list quirk
        bytes = 0x40;
        if (!v5) list = 0x8000;
    }
    u32 low = up ? base : base - bytes;
    u32 final = up ? base + bytes : low;
    u32 addr = (up == pre) ? low + 4 : low;
    bool userBank = sbit && !(load && (list & 0x8000));
    u32 oldCpsr = cpsr;
    if (userBank) setCpsr((cpsr & ~0x1Fu) | 0x1F);

    if (load) {
        u32 pcVal = 0;
        for (int i = 0; i < 16; i++) {
            if (!(list & (1 << i))) continue;
            u32 v = bus.read32(addr & ~3u);
            addr += 4;
            if (i == 15) pcVal = v; else r[i] = v;
        }
        if (userBank) setCpsr(oldCpsr);
        if (wb) {
            bool inList = list & (1 << rn);
            bool doWb = !inList ||
                        (v5 && (list == (1u << rn) || (list >> (rn + 1)) != 0));
            if (doWb) setReg(rn, final);
        }
        if (list & 0x8000) {
            if (sbit) { if (u32* sp = spsr()) setCpsr(*sp); jump(pcVal); }
            else loadReg(15, pcVal);
        }
    } else {
        bool first = true;
        for (int i = 0; i < 16; i++) {
            if (!(list & (1 << i))) continue;
            u32 v = r[i];
            if (i == 15) v += (cpsr & FT) ? 2 : 4;
            if (u32(i) == rn && wb && !v5 && !first) v = final;
            bus.write32(addr & ~3u, v);
            addr += 4;
            first = false;
        }
        if (userBank) setCpsr(oldCpsr);
        if (wb) setReg(rn, final);
    }
}

// ---------------------------------------------------------------- Thumb state

void Cpu::thumb(u16 op) {
    u32 rd = op & 7, rs = (op >> 3) & 7, rh = (op >> 8) & 7;
    switch (op >> 12) {
    case 0x0: case 0x1: {
        u32 kind = (op >> 11) & 3;
        if (kind < 3) {                                       // shift by immediate
            bool c = cpsr & FC;
            u32 res = shift(r[rs], kind, (op >> 6) & 31, false, c);
            r[rd] = res; setNZ(res); flag(FC, c);
        } else {                                              // ADD/SUB reg or imm3
            u32 v = (op & 0x400) ? (op >> 6) & 7 : r[(op >> 6) & 7];
            r[rd] = (op & 0x200) ? addc(r[rs], ~v, 1, true) : addc(r[rs], v, 0, true);
        }
        break;
    }
    case 0x2: case 0x3: {
        u32 imm = op & 0xFF;
        switch ((op >> 11) & 3) {
        case 0: r[rh] = imm; setNZ(imm); break;
        case 1: addc(r[rh], ~imm, 1, true); break;
        case 2: r[rh] = addc(r[rh], imm, 0, true); break;
        case 3: r[rh] = addc(r[rh], ~imm, 1, true); break;
        }
        break;
    }
    case 0x4: {
        if (op & 0x800) {                                     // LDR literal
            r[rh] = bus.read32((r[15] & ~2u) + (op & 0xFF) * 4);
        } else if (op & 0x400) {                              // hi register ops / BX
            u32 d = rd | ((op >> 4) & 8), m = (op >> 3) & 15, v = r[m];
            switch ((op >> 8) & 3) {
            case 0: setReg(d, r[d] + v); break;
            case 1: addc(r[d], ~v, 1, true); break;
            case 2: setReg(d, v); break;
            case 3:
                if (op & 0x80) {
                    if (!v5) return undefined();
                    r[14] = (instrAddr + 2) | 1;
                }
                jumpX(v);
                break;
            }
        } else {                                              // ALU
            u32 a = r[rd], b = r[rs], res = 0;
            bool c = cpsr & FC;
            switch ((op >> 6) & 15) {
            case 0: res = a & b; break;
            case 1: res = a ^ b; break;
            case 2: res = shift(a, 0, b & 0xFF, true, c); flag(FC, c); break;
            case 3: res = shift(a, 1, b & 0xFF, true, c); flag(FC, c); break;
            case 4: res = shift(a, 2, b & 0xFF, true, c); flag(FC, c); break;
            case 5: r[rd] = addc(a, b, c, true); return;
            case 6: r[rd] = addc(a, ~b, c, true); return;
            case 7: res = shift(a, 3, b & 0xFF, true, c); flag(FC, c); break;
            case 8: setNZ(a & b); return;
            case 9: r[rd] = addc(0, ~b, 1, true); return;
            case 10: addc(a, ~b, 1, true); return;
            case 11: addc(a, b, 0, true); return;
            case 12: res = a | b; break;
            case 13: res = a * b; break;
            case 14: res = a & ~b; break;
            case 15: res = ~b; break;
            }
            r[rd] = res; setNZ(res);
        }
        break;
    }
    case 0x5: {                                               // load/store register offset
        u32 a = r[rs] + r[(op >> 6) & 7];
        switch ((op >> 9) & 7) {
        case 0: bus.write32(a & ~3u, r[rd]); break;
        case 1: bus.write16(a & ~1u, u16(r[rd])); break;
        case 2: bus.write8(a, u8(r[rd])); break;
        case 3: r[rd] = u32(s32(s8(bus.read8(a)))); break;
        case 4: r[rd] = ldr32(a); break;
        case 5: r[rd] = ldr16(a); break;
        case 6: r[rd] = bus.read8(a); break;
        case 7: r[rd] = ldrs16(a); break;
        }
        break;
    }
    case 0x6: case 0x7: {
        u32 imm = (op >> 6) & 31;
        bool byte = op & 0x1000, load = op & 0x800;
        u32 a = r[rs] + (byte ? imm : imm * 4);
        if (load) r[rd] = byte ? bus.read8(a) : ldr32(a);
        else if (byte) bus.write8(a, u8(r[rd]));
        else bus.write32(a & ~3u, r[rd]);
        break;
    }
    case 0x8: {
        u32 a = r[rs] + ((op >> 6) & 31) * 2;
        if (op & 0x800) r[rd] = ldr16(a); else bus.write16(a & ~1u, u16(r[rd]));
        break;
    }
    case 0x9: {
        u32 a = r[13] + (op & 0xFF) * 4;
        if (op & 0x800) r[rh] = ldr32(a); else bus.write32(a & ~3u, r[rh]);
        break;
    }
    case 0xA:
        r[rh] = ((op & 0x800) ? r[13] : (r[15] & ~2u)) + (op & 0xFF) * 4;
        break;
    case 0xB:
        if ((op & 0xFF00) == 0xB000) {
            u32 off = (op & 0x7F) * 4;
            r[13] += (op & 0x80) ? 0u - off : off;
        } else if ((op & 0xF600) == 0xB400) {                 // PUSH / POP
            bool pop = op & 0x800;
            u32 list = op & 0xFF;
            if (op & 0x100) list |= pop ? 0x8000 : 0x4000;
            block(13, list, pop, !pop, pop, true, false);
        } else undefined();
        break;
    case 0xC:
        block(rh, op & 0xFF, op & 0x800, false, true, true, false);
        break;
    case 0xD: {
        u32 c = (op >> 8) & 15;
        if (c == 15) softwareInt(op & 0xFF);
        else if (c == 14) undefined();
        else if (cond(c)) jump(r[15] + u32(s32(s8(op & 0xFF)) * 2));
        break;
    }
    case 0xE:
        if (!(op & 0x800)) jump(r[15] + u32(s32(u32(op) << 21) >> 20));
        else {                                                // BLX suffix
            if (!v5 || (op & 1)) return undefined();
            u32 t = (r[14] + ((op & 0x7FF) << 1)) & ~3u;
            r[14] = (instrAddr + 2) | 1;
            cpsr &= ~FT;
            jump(t);
        }
        break;
    case 0xF:
        if (!(op & 0x800)) r[14] = r[15] + u32(s32(u32(op) << 21) >> 9);
        else {
            u32 t = r[14] + ((op & 0x7FF) << 1);
            r[14] = (instrAddr + 2) | 1;
            jump(t);
        }
        break;
    }
}
