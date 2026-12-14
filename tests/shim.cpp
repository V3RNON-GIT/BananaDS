// C interface used by the differential CPU fuzzer.
#include "cpu.h"
#include <cstring>
struct Flat : Bus {
    u8 m[0x10000];
    u32 o(u32 a) { return a & 0xFFFF; }
    u8 read8(u32 a) override { return m[o(a)]; }
    u16 read16(u32 a) override { u16 v; memcpy(&v, m + o(a), 2); return v; }
    u32 read32(u32 a) override { u32 v; memcpy(&v, m + o(a), 4); return v; }
    void write8(u32 a, u8 v) override { m[o(a)] = v; }
    void write16(u32 a, u16 v) override { memcpy(m + o(a), &v, 2); }
    void write32(u32 a, u32 v) override { memcpy(m + o(a), &v, 4); }
};
extern "C" void run_one(u8* mem, u32* regs, u32* cpsr, int v5) {
    static Flat bus;
    memcpy(bus.m, mem, sizeof bus.m);
    Cpu c(bus, v5);
    c.setCpsr(*cpsr);
    for (int i = 0; i < 16; i++) c.r[i] = regs[i];
    c.step();
    for (int i = 0; i < 16; i++) regs[i] = c.r[i];
    *cpsr = c.cpsr;
    memcpy(mem, bus.m, sizeof bus.m);
}
