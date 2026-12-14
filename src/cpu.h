// BananaDS CPU core: one interpreter for ARMv5TE (ARM946E-S) and ARMv4T (ARM7TDMI).
#pragma once
#include <cstdint>

using u8 = uint8_t;   using u16 = uint16_t; using u32 = uint32_t; using u64 = uint64_t;
using s8 = int8_t;    using s16 = int16_t;  using s32 = int32_t;  using s64 = int64_t;

struct Bus {
    virtual ~Bus() = default;
    virtual u8   read8 (u32 a) = 0;
    virtual u16  read16(u32 a) = 0;            // a is already aligned
    virtual u32  read32(u32 a) = 0;
    virtual void write8 (u32 a, u8 v) = 0;
    virtual void write16(u32 a, u16 v) = 0;
    virtual void write32(u32 a, u32 v) = 0;
    virtual u16  code16(u32 a) { return read16(a); }   // instruction fetch
    virtual u32  code32(u32 a) { return read32(a); }
    virtual bool swi(u32 num) { (void)num; return false; }  // HLE hook
    virtual u32  cp15Read(u32 id) { (void)id; return 0; }
    virtual void cp15Write(u32 id, u32 v) { (void)id; (void)v; }
};

enum : u32 { FN = 1u << 31, FZ = 1u << 30, FC = 1u << 29, FV = 1u << 28, FQ = 1u << 27,
             FI = 1u << 7, FF = 1u << 6, FT = 1u << 5 };

class Cpu {
public:
    Cpu(Bus& bus, bool v5) : bus(bus), v5(v5) {}
    void reset(u32 entry, u32 spSys, u32 spIrq, u32 spSvc);
    void step();                 // execute one instruction
    void irq();                  // take an IRQ exception if CPSR.I allows it
    void setCpsr(u32 v);
    void jump(u32 addr);         // branch without changing state
    void jumpX(u32 addr);        // branch, bit0 selects Thumb

    u32 r[16] = {};
    u32 cpsr = 0x1F;
    u32 vectorBase = 0;
    bool halted = false;
    bool waitingIrq = false;     // used by the HLE IntrWait
    u32 instrAddr = 0;           // address of the instruction being executed
    Bus& bus;
    const bool v5;

private:
    bool branched = false;
    u32 bank13[6] = {}, bank14[6] = {}, spsrBank[6] = {};
    u32 usrHi[5] = {}, fiqHi[5] = {};

    static int bankOf(u32 mode);
    u32* spsr();
    void exception(u32 mode, u32 vector, u32 lr);
    bool cond(u32 c) const;
    void arm(u32 op);
    void thumb(u16 op);
    void unconditional(u32 op);
    void dataProc(u32 op);
    void misc(u32 op);
    void mulExtra(u32 op);
    void single(u32 op);
    void block(u32 base, u32 list, bool load, bool pre, bool up, bool wb, bool sbit);
    void undefined();
    void softwareInt(u32 num);

    void setReg(u32 n, u32 v) { if (n == 15) jump(v); else r[n] = v; }
    void loadReg(u32 n, u32 v) { if (n != 15) r[n] = v; else if (v5) jumpX(v); else jump(v); }
    void flag(u32 f, bool on) { cpsr = on ? cpsr | f : cpsr & ~f; }
    void setNZ(u32 v) { flag(FN, v >> 31); flag(FZ, v == 0); }
    u32 addc(u32 a, u32 b, u32 carry, bool s);
    u32 ldr32(u32 a);
    u32 ldr16(u32 a);
    u32 ldrs16(u32 a);
    u32 sat(s64 v);
};
