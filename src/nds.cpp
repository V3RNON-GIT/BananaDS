#include "nds.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>

enum { IRQ_VBLANK = 0, IRQ_HBLANK, IRQ_VCOUNT, IRQ_TIMER0, IRQ_DMA0 = 8, IRQ_KEYPAD = 12,
       IRQ_IPCSYNC = 16, IRQ_SEND_EMPTY, IRQ_RECV_NOT_EMPTY, IRQ_CARD = 19 };

// A tiny replacement BIOS: exception vectors plus the IRQ dispatcher that games expect.
static void buildBios(std::vector<u8>& b, bool arm9) {
    b.assign(0x4000, 0);
    auto put = [&](u32 off, u32 v) { memcpy(&b[off], &v, 4); };
    for (u32 v = 0; v < 0x20; v += 4) put(v, 0xEAFFFFFE);      // hang on unexpected exceptions
    put(0x08, 0xE1B0F00E);                                     // movs pc, lr
    put(0x18, 0xEA000000);                                     // b 0x20
    u32 p = 0x20;
    put(p, 0xE92D500F); p += 4;                                // push {r0-r3, r12, lr}
    if (arm9) {
        put(p, 0xEE190F11); p += 4;                            // mrc p15,0,r0,c9,c1,0
        put(p, 0xE1A00620); p += 4;                            // mov r0, r0, lsr #12
        put(p, 0xE1A00600); p += 4;                            // mov r0, r0, lsl #12
        put(p, 0xE2800901); p += 4;                            // add r0, r0, #0x4000
    } else {
        put(p, 0xE3A00301); p += 4;                            // mov r0, #0x04000000
    }
    put(p, 0xE28FE000); p += 4;                                // add lr, pc, #0
    put(p, 0xE510F004); p += 4;                                // ldr pc, [r0, #-4]
    put(p, 0xE8BD500F); p += 4;                                // pop {r0-r3, r12, lr}
    put(p, 0xE25EF004);                                        // subs pc, lr, #4
}

Nds::Nds() : mainRam(0x400000), wram(0x8000), wram7(0x10000), itcm(0x8000), dtcm(0x4000),
             pal(0x800), oam(0x800), vram(0xA4000) {
    buildBios(bios9, true);
    buildBios(bios7, false);
    memset(fb, 0, sizeof fb);
}

static u32 le32(const u8* p) { u32 v; memcpy(&v, p, 4); return v; }

bool Nds::loadRom(const std::string& path, std::string& err) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) { err = "cannot open " + path; return false; }
    auto size = f.tellg();
    if (size < 0x200 || size > (512 << 20)) { err = "not a DS ROM (bad size)"; return false; }
    std::vector<u8> data(static_cast<size_t>(size));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(data.data()), size);
    for (int i = 0; i < 2; i++) {
        const u8* h = data.data() + 0x20 + i * 0x10;
        u32 off = le32(h), entry = le32(h + 4), dst = le32(h + 8), len = le32(h + 12);
        (void)entry;
        bool okDst = (dst >> 24) == 0x02 || (i == 1 && (dst >> 24) == 0x03);
        if (u64(off) + len > data.size() || len > 0x3BFE00 || !okDst) {
            err = std::string("invalid ARM") + (i ? "7" : "9") + " binary in header";
            return false;
        }
    }
    rom = std::move(data);
    title.assign(reinterpret_cast<char*>(rom.data()), strnlen(reinterpret_cast<char*>(rom.data()), 12));
    reset();
    return true;
}

void Nds::reset() {
    for (auto* v : {&mainRam, &wram, &wram7, &itcm, &dtcm, &pal, &oam, &vram}) std::fill(v->begin(), v->end(), 0);
    memset(io, 0, sizeof io);
    for (int c = 0; c < 2; c++) {
        ime[c] = ie[c] = iflag[c] = 0;
        for (auto& t : timers[c]) t = Timer{};
        for (auto& d : dma[c]) d = Dma{};
        ipcSync[c] = ipcCnt[c] = 0; fifo[c].clear(); fifoLast[c] = 0;
    }
    memset(affX, 0, sizeof affX); memset(affY, 0, sizeof affY);
    line = 0; inHblank = false; dmaActive = false; cartLeft = 0; spiByte = 0; spiCnt = 0;
    dtcmBase = 0x03000000; dtcmSize = 0x4000; itcmSize = 0x02000000;
    dtcmReg = 0x0300000A; itcmReg = 0x20; cp15ctl = 0x00052078;
    io[0][0x247] = io[1][0x247] = 3;          // shared WRAM belongs to ARM7
    io[0][0x304] = 0x0F; io[0][0x305] = 0x82; // POWCNT1
    io[1][0x300] = io[0][0x300] = 1;          // POSTFLG
    io[1][0x504] = 0x00; io[1][0x505] = 0x02; // SOUNDBIAS

    // Direct boot: what the firmware would have left behind.
    const u8* h = rom.data();
    for (int i = 0; i < 2; i++) {
        const u8* e = h + 0x20 + i * 0x10;
        u32 off = le32(e), dst = le32(e + 8), len = le32(e + 12);
        for (u32 k = 0; k < len; k++) write<u8>(i, dst + k, rom[off + k]);
    }
    memcpy(&mainRam[0x3FFE00], h, 0x170);
    const u32 chipId = 0x00000FC2;
    for (u32 a : {0x3FF800u, 0x3FF804u, 0x3FFC00u, 0x3FFC04u}) memcpy(&mainRam[a], &chipId, 4);
    buildFirmware();
    bkCmd.clear(); fwCmd.clear(); saveWel = false; rtcCmd = -1; rtcBit = rtcByte = 0; rtcIn = 0;
    arm9.vectorBase = 0xFFFF0000; arm7.vectorBase = 0;
    arm9.reset(le32(h + 0x24), 0x03002F7C, 0x03003F80, 0x03003FC0);
    arm7.reset(le32(h + 0x34), 0x0380FD80, 0x0380FF80, 0x0380FFC0);
}

// ------------------------------------------------------------------ memory

// VRAM bank -> offset inside `vram` for a given ARM9 (or ARM7) address. ~0 if unmapped.
u32 Nds::mapVram(u32 a) {
    static const u32 base[9] = {0, 0x20000, 0x40000, 0x60000, 0x80000, 0x90000, 0x94000, 0x98000, 0xA0000};
    static const u32 size[9] = {0x20000, 0x20000, 0x20000, 0x20000, 0x10000, 0x4000, 0x4000, 0x8000, 0x4000};
    static const u32 lcdc[9] = {0x00000, 0x20000, 0x40000, 0x60000, 0x80000, 0x90000, 0x94000, 0x98000, 0xA0000};
    u32 region = (a >> 21) & 7;              // 0 ABG, 1 BBG, 2 AOBJ, 3 BOBJ, 4+ LCDC
    u32 off = a & 0x1FFFFF;
    for (int b = 0; b < 9; b++) {
        u8 c = io[0][b < 7 ? 0x240 + b : 0x241 + b];   // 0x247 is WRAMCNT
        if (!(c & 0x80)) continue;
        u32 mst = c & (b < 2 || b > 6 ? 3 : 7), ofs = (c >> 3) & 3;
        u32 start = ~0u; u32 want = 0;
        if (mst == 0) { if (region >= 4 && (a & 0xFFFFF) - lcdc[b] < size[b]) return base[b] + (a & 0xFFFFF) - lcdc[b]; continue; }
        u32 fg = (ofs & 1) * 0x4000 + (ofs >> 1) * 0x10000;
        switch (b) {
        case 0: case 1:
            if (mst == 1) { want = 0; start = ofs * 0x20000; }
            else if (mst == 2) { want = 2; start = (ofs & 1) * 0x20000; }
            break;
        case 2: case 3:
            if (mst == 1) { want = 0; start = ofs * 0x20000; }
            else if (mst == 4) { want = b == 2 ? 1 : 3; start = 0; }
            break;
        case 4:
            if (mst == 1) { want = 0; start = 0; } else if (mst == 2) { want = 2; start = 0; }
            break;
        case 5: case 6:
            if (mst == 1) { want = 0; start = fg; } else if (mst == 2) { want = 2; start = fg; }
            break;
        case 7: if (mst == 1) { want = 1; start = 0; } break;
        case 8: if (mst == 1) { want = 1; start = 0x8000; } else if (mst == 2) { want = 3; start = 0; } break;
        }
        if (start != ~0u && region == want && off - start < size[b]) return base[b] + off - start;
    }
    return ~0u;
}

u8* Nds::vramPtr(int cpu, u32 a) {
    if (cpu == 1) {                          // banks C/D lent to the ARM7
        for (int b = 2; b <= 3; b++) {
            u8 c = io[0][0x240 + b];
            u32 start = ((c >> 3) & 1) * 0x20000, off = a & 0x3FFFF;
            if ((c & 0x87) == 0x82 && off - start < 0x20000) return &vram[b * 0x20000 + off - start];
        }
        return nullptr;
    }
    u32 o = mapVram(a);
    return o == ~0u ? nullptr : &vram[o];
}

u8* Nds::plain(int cpu, u32 a, bool write, bool code) {
    if (cpu == 0 && !dmaActive) {
        // CP15 control: bit 16/18 enable DTCM/ITCM, bit 17/19 "load mode" (write-only).
        if (a < itcmSize && (cp15ctl & (1u << 18)) && (write || !(cp15ctl & (1u << 19)))) return &itcm[a & 0x7FFF];
        if (!code && a - dtcmBase < dtcmSize && (cp15ctl & (1u << 16)) && (write || !(cp15ctl & (1u << 17))))
            return &dtcm[(a - dtcmBase) & 0x3FFF];
    }
    switch (a >> 24) {
    case 0x00: return (cpu == 1 && a < 0x4000 && !write) ? &bios7[a] : nullptr;
    case 0x02: return &mainRam[a & 0x3FFFFF];
    case 0x03: {
        u32 cnt = io[0][0x247] & 3;
        if (cpu == 0) {
            if (cnt == 0) return &wram[a & 0x7FFF];
            if (cnt == 1) return &wram[0x4000 + (a & 0x3FFF)];
            if (cnt == 2) return &wram[a & 0x3FFF];
            return nullptr;
        }
        if (a >= 0x03800000 || cnt == 0) return &wram7[a & 0xFFFF];
        if (cnt == 1) return &wram[a & 0x3FFF];
        if (cnt == 2) return &wram[0x4000 + (a & 0x3FFF)];
        return &wram[a & 0x7FFF];
    }
    case 0x05: return cpu == 0 ? &pal[a & 0x7FF] : nullptr;
    case 0x06: return vramPtr(cpu, a);
    case 0x07: return cpu == 0 ? &oam[a & 0x7FF] : nullptr;
    case 0xFF: return (cpu == 0 && a >= 0xFFFF0000 && !write) ? &bios9[a & 0x3FFF] : nullptr;
    default: return nullptr;
    }
}

template <class T> inline T Nds::read(int cpu, u32 a, bool code) {
    // Fast path: main RAM that no TCM is covering (almost every instruction fetch).
    if ((a >> 24) == 0x02 && (cpu == 1 || (a >= itcmSize && (code || a - dtcmBase >= dtcmSize)))) {
        T v; memcpy(&v, &mainRam[a & 0x3FFFFF], sizeof v); return v;
    }
    if (u8* p = plain(cpu, a, false, code)) { T v; memcpy(&v, p, sizeof v); return v; }
    if ((a >> 24) == 0x04) return T(ioRead(cpu, a & 0xFFFFFF, sizeof(T)));
    return 0;
}
template <class T> void Nds::write(int cpu, u32 a, T v) {
    if ((a >> 24) == 0x04) { ioWrite(cpu, a & 0xFFFFFF, v, sizeof(T)); return; }
    // The ARM9 cannot make byte writes to palette, VRAM or OAM.
    if (sizeof(T) == 1 && cpu == 0 && (a >> 24) >= 5 && (a >> 24) <= 7) return;
    if (u8* p = plain(cpu, a, true, false)) memcpy(p, &v, sizeof v);
}

u8  CpuBus::read8(u32 a)  { return n.read<u8>(id, a); }
u16 CpuBus::read16(u32 a) { return n.read<u16>(id, a); }
u32 CpuBus::read32(u32 a) { return n.read<u32>(id, a); }
u16 CpuBus::code16(u32 a) { return n.read<u16>(id, a, true); }
u32 CpuBus::code32(u32 a) { return n.read<u32>(id, a, true); }
void CpuBus::write8(u32 a, u8 v)   { n.write<u8>(id, a, v); }
void CpuBus::write16(u32 a, u16 v) { n.write<u16>(id, a, v); }
void CpuBus::write32(u32 a, u32 v) { n.write<u32>(id, a, v); }
bool CpuBus::swi(u32 num) { return n.hleSwi(id, num); }

u32 CpuBus::cp15Read(u32 r) {
    switch (r) {
    case 0x000: return 0x41059461;
    case 0x001: return 0x0F0D2112;
    case 0x100: return n.cp15ctl;
    case 0x910: return n.dtcmReg;
    case 0x911: return n.itcmReg;
    default: return 0;
    }
}
void CpuBus::cp15Write(u32 r, u32 v) {
    auto sizeOf = [](u32 reg) { u32 s = (reg >> 1) & 31; return s > 22 ? 0x80000000u : 512u << s; };
    switch (r) {
    case 0x100: n.cp15ctl = v; n.arm9.vectorBase = (v & 0x2000) ? 0xFFFF0000 : 0; break;
    case 0x910: n.dtcmReg = v; n.dtcmBase = v & 0xFFFFF000; n.dtcmSize = sizeOf(v); break;
    case 0x911: n.itcmReg = v; n.itcmSize = sizeOf(v); break;
    case 0x704: case 0x782: n.arm9.halted = true; break;       // wait for interrupt
    default: break;
    }
}

// ------------------------------------------------------------------ interrupts, timers, DMA, IPC

void Nds::raise(int cpu, int bit) { iflag[cpu] |= 1u << bit; }

void Nds::checkIrq(int cpu) {
    Cpu& c = cpu ? arm7 : arm9;
    if (!(ie[cpu] & iflag[cpu])) return;
    if (cpu == 1) c.halted = false;
    if (!(ime[cpu] & 1)) return;
    c.irq();
}

void Nds::tickTimers(u32 cycles) {
    for (int c = 0; c < 2; c++) {
        u32 overflow = 0;
        for (int i = 0; i < 4; i++) {
            Timer& t = timers[c][i];
            u32 ticks = 0;
            if (t.ctrl & 0x80) {
                if (i && (t.ctrl & 4)) ticks = overflow;
                else {
                    static const int sh[4] = {0, 6, 8, 10};
                    t.frac += cycles;
                    ticks = t.frac >> sh[t.ctrl & 3];
                    t.frac &= (1u << sh[t.ctrl & 3]) - 1;
                }
            }
            overflow = 0;
            while (ticks) {
                u32 room = 0x10000 - t.counter;
                if (ticks < room) { t.counter += ticks; break; }
                ticks -= room;
                t.counter = t.reload;
                overflow++;
            }
            if (overflow && (t.ctrl & 0x40)) raise(c, IRQ_TIMER0 + i);
        }
    }
}

void Nds::runDma(int cpu, int ch) {
    Dma& d = dma[cpu][ch];
    u32 cnt = d.cnt;
    u32 count = cnt & (cpu == 0 ? 0x1FFFFF : (ch == 3 ? 0xFFFF : 0x3FFF));
    if (!count) count = cpu == 0 ? 0x200000 : (ch == 3 ? 0x10000 : 0x4000);
    bool word = cnt & (1u << 26);
    int unit = word ? 4 : 2;
    int dmode = (cnt >> 21) & 3, smode = (cnt >> 23) & 3;
    int dstep = dmode == 1 ? -unit : dmode == 2 ? 0 : unit;
    int sstep = smode == 1 ? -unit : smode == 2 ? 0 : unit;
    dmaActive = true;                 // DMA cannot see the TCMs
    for (u32 i = 0; i < count; i++) {
        if (word) write<u32>(cpu, d.dst & ~3u, read<u32>(cpu, d.src & ~3u));
        else write<u16>(cpu, d.dst & ~1u, read<u16>(cpu, d.src & ~1u));
        d.src += sstep; d.dst += dstep;
    }
    dmaActive = false;
    if (dmode == 3) d.dst = d.dad;
    int timing = cpu == 0 ? (cnt >> 27) & 7 : (cnt >> 28) & 3;
    if (!(cnt & (1u << 25)) || timing == 0) d.cnt &= ~(1u << 31);
    if (cnt & (1u << 30)) raise(cpu, IRQ_DMA0 + ch);
}

// timing: 1 = vblank, 2 = hblank, 5 = cartridge (ARM9 encoding)
void Nds::triggerDma(int cpu, int timing) {
    for (int ch = 0; ch < 4; ch++) {
        u32 cnt = dma[cpu][ch].cnt;
        if (!(cnt & (1u << 31))) continue;
        int t = cpu == 0 ? (cnt >> 27) & 7 : (cnt >> 28) & 3;
        if (cpu == 1 && t == 2) t = 5;
        if (t == timing) runDma(cpu, ch);
    }
}

void Nds::fifoSend(int cpu, u32 v) {
    if (!(ipcCnt[cpu] & 0x8000)) return;
    if (fifo[cpu].size() >= 16) { ipcCnt[cpu] |= 0x4000; return; }
    bool wasEmpty = fifo[cpu].empty();
    fifo[cpu].push_back(v);
    if (wasEmpty && (ipcCnt[cpu ^ 1] & 0x400)) raise(cpu ^ 1, IRQ_RECV_NOT_EMPTY);
}
u32 Nds::fifoRecv(int cpu) {
    auto& q = fifo[cpu ^ 1];
    if (!(ipcCnt[cpu] & 0x8000)) return q.empty() ? fifoLast[cpu] : q.front();
    if (q.empty()) { ipcCnt[cpu] |= 0x4000; return fifoLast[cpu]; }
    fifoLast[cpu] = q.front();
    q.pop_front();
    if (q.empty() && (ipcCnt[cpu ^ 1] & 4)) raise(cpu ^ 1, IRQ_SEND_EMPTY);
    return fifoLast[cpu];
}

// ------------------------------------------------------------------ math unit, SPI, cartridge

u32 Nds::reg32(int cpu, u32 r) const { u32 v; memcpy(&v, &io[cpu][r], 4); return v; }
u16 Nds::reg16(int cpu, u32 r) const { u16 v; memcpy(&v, &io[cpu][r], 2); return v; }

static u64 isqrt64(u64 v) {
    u64 r = u64(std::sqrt(double(v)));
    while (r && (r > 0xFFFFFFFFull || r * r > v)) r--;
    while (r < 0xFFFFFFFFull && (r + 1) * (r + 1) <= v) r++;
    return r;
}

void Nds::updateMath() {
    int mode = reg16(0, 0x280) & 3;
    s64 num = s64(u64(reg32(0, 0x290)) | u64(reg32(0, 0x294)) << 32);
    s64 den = s64(u64(reg32(0, 0x298)) | u64(reg32(0, 0x29C)) << 32);
    bool zero64 = den == 0;
    if (mode == 0) { num = s32(num); den = s32(den); }
    else if (mode != 2) den = s32(den);
    s64 q, r;
    if (den == 0) { q = num < 0 ? 1 : -1; r = num; if (mode == 0) q = s64(u64(q) ^ 0xFFFFFFFF00000000ull); }
    else if (den == -1 && num == INT64_MIN) { q = num; r = 0; }
    else { q = num / den; r = num % den; }
    memcpy(&io[0][0x2A0], &q, 8);
    memcpy(&io[0][0x2A8], &r, 8);
    io[0][0x281] = zero64 ? 0x40 : 0;
    u64 in = u64(reg32(0, 0x2B8)) | u64(reg32(0, 0x2BC)) << 32;
    if (!(reg16(0, 0x2B0) & 1)) in = u32(in);
    u32 root = u32(isqrt64(in));
    memcpy(&io[0][0x2B4], &root, 4);
}

static u16 crc16(const u8* p, size_t n, u16 crc) {
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
    }
    return crc;
}

// A blank firmware image holding just the user settings games ask for.
void Nds::buildFirmware() {
    firmware.assign(0x40000, 0);
    firmware[0x20] = 0xC0; firmware[0x21] = 0x7F;                 // settings offset / 8
    u8 u[0x100] = {};
    u[0] = 5;                                                     // version
    u[3] = 1; u[4] = 1;                                           // birthday
    const char* name = "Banana";
    for (int i = 0; name[i]; i++) u[6 + i * 2] = u8(name[i]);
    u[0x1A] = 6;
    const u16 adc2[2] = {255 * 16, 191 * 16};
    memcpy(u + 0x5E, adc2, 4); u[0x62] = 255; u[0x63] = 191;
    u[0x64] = 1;                                                  // language: English
    u16 crc = crc16(u, 0x70, 0xFFFF);
    memcpy(u + 0x72, &crc, 2);
    memcpy(&firmware[0x3FE00], u, 0x100);
    memcpy(&firmware[0x3FF00], u, 0x100);
    memcpy(&mainRam[0x3FFC80], u, 0x70);
}

u8 Nds::firmwareByte(u8 v, bool hold) {
    u8 out = 0;
    fwCmd.push_back(v);
    size_t n = fwCmd.size();
    if (fwCmd[0] == 0x03 && n > 4) {
        u32 addr = u32(fwCmd[1]) << 16 | u32(fwCmd[2]) << 8 | fwCmd[3];
        out = firmware[(addr + u32(n - 5)) & 0x3FFFF];
        fwCmd.pop_back();                                         // keep the buffer small
        u32 next = addr + 1;
        fwCmd[1] = u8(next >> 16); fwCmd[2] = u8(next >> 8); fwCmd[3] = u8(next);
    } else if (fwCmd[0] == 0x9F && n > 1) {
        static const u8 id[3] = {0x20, 0x40, 0x12};
        out = id[(n - 2) % 3];
    }
    if (n > 16) fwCmd.resize(1);
    if (!hold) fwCmd.clear();
    return out;
}

// Real-time clock: a 3-wire serial chip on the ARM7, bytes sent LSB first.
void Nds::rtcWrite(u8 v) {
    u8 old = io[1][0x138];
    io[1][0x138] = v;
    if (!(v & 4)) { rtcBit = rtcByte = 0; rtcCmd = -1; rtcIn = 0; return; }   // chip deselected
    if (!(old & 4)) return;
    if (!((v & 2) && !(old & 2))) return;                                      // rising clock edge
    bool writing = v & 0x10;
    if (writing) rtcIn |= u8((v & 1) << rtcBit);
    else {
        if (rtcBit == 0) {
            auto bcd = [](int x) { return u8((x / 10) << 4 | (x % 10)); };
            time_t now = time(nullptr);
            tm t{}; localtime_r(&now, &t);
            u8 hour = u8(bcd(t.tm_hour) | (t.tm_hour >= 12 ? 0x40 : 0));
            const u8 dt[7] = {bcd(t.tm_year % 100), bcd(t.tm_mon + 1), bcd(t.tm_mday), u8(t.tm_wday),
                              hour, bcd(t.tm_min), bcd(t.tm_sec)};
            switch (rtcCmd >= 0 ? (rtcCmd >> 1) & 7 : -1) {
            case 0: rtcOut = rtcStat1; break;
            case 1: rtcOut = rtcStat2; break;
            case 2: rtcOut = dt[rtcByte % 7]; break;
            case 3: rtcOut = dt[4 + rtcByte % 3]; break;
            default: rtcOut = 0;
            }
        }
        io[1][0x138] = u8((v & ~1) | ((rtcOut >> rtcBit) & 1));
    }
    if (++rtcBit < 8) return;
    rtcBit = 0;
    if (writing) {
        if (rtcCmd < 0) {
            u8 c = rtcIn;
            if ((c & 0x0F) == 0x06) {                                          // sent MSB first
                u8 rev = 0;
                for (int i = 0; i < 8; i++) rev |= u8(((c >> i) & 1) << (7 - i));
                c = rev;
            }
            rtcCmd = c; rtcByte = 0;
        } else {
            if (((rtcCmd >> 1) & 7) == 0) rtcStat1 = rtcIn & 0x0E;
            if (((rtcCmd >> 1) & 7) == 1) rtcStat2 = rtcIn;
            rtcByte++;
        }
        rtcIn = 0;
    } else rtcByte++;
}

void Nds::openSave(const std::string& path, size_t size) {
    savePath = path;
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (f) {
        auto n = size_t(f.tellg());
        if (n == 512 || n == 8192 || n == 65536 || (n >= 0x40000 && n <= 0x800000 && !(n & (n - 1)))) size = n;
    }
    save.assign(size, 0xFF);
    if (f) { f.seekg(0); f.read(reinterpret_cast<char*>(save.data()), std::streamsize(size)); }
    saveDirty = false;
}

bool Nds::flushSave() {
    if (!saveDirty || savePath.empty()) return true;
    const std::string tmp = savePath + ".tmp";       // never leave a half-written save
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(save.data()), std::streamsize(save.size()));
        if (!f.flush()) return false;
    }
    if (std::rename(tmp.c_str(), savePath.c_str()) != 0) return false;
    saveDirty = false;
    return true;
}

// One byte over the cartridge SPI bus to the save chip.
void Nds::backupTransfer(int cpu, u8 v) {
    u16 cnt = reg16(cpu, 0x1A0);
    if ((cnt & 0xA000) != 0xA000 || save.empty()) { bkOut = 0; return; }
    const size_t size = save.size();
    const bool flash = size >= 0x40000, tiny = size == 512;
    const size_t addrBytes = flash ? 3 : tiny ? 1 : 2;
    bkOut = 0xFF;
    const size_t i = bkCmd.size();                    // index of this byte in the command
    if (i < 8) bkCmd.push_back(v); else bkCmd.push_back(0);
    const u8 cmd = bkCmd[0];
    if (i == 0) {
        if (cmd == 0x06) saveWel = true;
        if (cmd == 0x04) saveWel = false;
    } else if (cmd == 0x05) {
        bkOut = u8((saveWel ? 2 : 0) | (tiny ? 0xF0 : 0));
    } else if (cmd == 0x9F && flash) {
        static const u8 id[3] = {0x20, 0x40, 0x13};
        bkOut = id[(i - 1) % 3];
    } else if (i > addrBytes) {
        size_t addr = 0;
        for (size_t k = 1; k <= addrBytes; k++) addr = addr << 8 | bkCmd[k];
        if (tiny && (cmd == 0x0A || cmd == 0x0B)) addr += 0x100;
        const size_t n = i - addrBytes - 1;
        const bool read = cmd == 0x03 || (cmd == 0x0B && !flash) || (cmd == 0x0B && flash && n > 0);
        const bool write = cmd == 0x02 || (cmd == 0x0A && (flash || tiny));
        if (read) bkOut = save[(addr + n - (cmd == 0x0B && flash ? 1 : 0)) % size];
        else if (write && saveWel) {
            const size_t page = flash ? 256 : tiny ? 16 : size == 8192 ? 32 : 128;
            const size_t at = (addr - addr % page + (addr + n) % page) % size;
            save[at] = v; saveDirty = true;
        } else if ((cmd == 0xD8 || cmd == 0xDB) && flash) bkOut = 0xFF;
    }
    // Erases take effect once the address has arrived.
    if (flash && saveWel && i == 3 && (cmd == 0xD8 || cmd == 0xDB)) {
        size_t len = cmd == 0xD8 ? 0x10000 : 0x100;
        size_t at = (size_t(bkCmd[1]) << 16 | size_t(bkCmd[2]) << 8 | bkCmd[3]) % size;
        at -= at % len;
        std::fill(save.begin() + at, save.begin() + std::min(size, at + len), 0xFF);
        saveDirty = true;
    }
    if (!(cnt & 0x40)) {                              // chip select released
        if (cmd == 0x02 || cmd == 0x0A || cmd == 0xD8 || cmd == 0xDB) saveWel = false;
        bkCmd.clear();
    }
}

// Touchscreen and firmware flash; power management reads return zero.
void Nds::spiTransfer(u8 v) {
    if (!(spiCnt & 0x8000)) return;
    int device = (spiCnt >> 8) & 3;
    spiOut = 0;
    if (device == 1) spiOut = firmwareByte(v, spiCnt & 0x800);
    else if (device == 2) {
        if (v & 0x80) {
            spiCtl = v; spiByte = 0;
            int ch = (v >> 4) & 7;
            spiVal = 0;
            if (ch == 1) spiVal = touch ? u16(touchY * 16) : 0xFFF;
            else if (ch == 5) spiVal = touch ? u16(touchX * 16) : 0;
            else if (ch == 3) spiVal = touch ? 0x400 : 0;
            else if (ch == 4) spiVal = touch ? 0xA00 : 0xFFF;
            spiVal <<= 3;
        } else {
            spiOut = spiByte == 0 ? u8(spiVal >> 8) : u8(spiVal);
            spiByte++;
        }
    }
    if (spiCnt & 0x4000) raise(1, 23);
}

void Nds::cartCommand() {
    int cpu = (io[0][0x205] & 0x08) ? 1 : 0;    // EXMEMCNT bit 11: card owner
    u32 ctrl = reg32(cpu, 0x1A4);
    const u8* c = &io[cpu][0x1A8];
    u32 bs = (ctrl >> 24) & 7;
    u32 len = bs == 0 ? 0 : bs == 7 ? 4 : 0x100u << bs;
    cartId = c[0] == 0xB8 || c[0] == 0x90;
    if (c[0] == 0xB7) {
        cartPos = u32(c[1]) << 24 | u32(c[2]) << 16 | u32(c[3]) << 8 | c[4];
        if (cartPos < 0x8000) cartPos = 0x8000 + (cartPos & 0x1FF);
    } else cartPos = ~0u;
    cartLeft = len;
    if (!len) {
        io[cpu][0x1A7] &= 0x7F;
        if (io[cpu][0x1A1] & 0x40) raise(cpu, IRQ_CARD);
    } else {
        cartDma(cpu);
    }
}

void Nds::cartDma(int cpu) {
    while (cartLeft) {
        u32 before = cartLeft;
        triggerDma(cpu, 5);
        if (cartLeft == before) break;          // nobody is draining it by DMA
    }
}

u32 Nds::cartData() {
    if (!cartLeft) return 0xFFFFFFFF;
    u32 v = 0xFFFFFFFF;
    if (cartId) v = 0x00000FC2;
    else if (cartPos != ~0u && u64(cartPos) + 4 <= rom.size()) { memcpy(&v, &rom[cartPos], 4); }
    if (cartPos != ~0u) cartPos += 4;
    cartLeft -= 4;
    if (!cartLeft) {
        for (int cpu = 0; cpu < 2; cpu++) {
            io[cpu][0x1A7] &= 0x7F;
        }
        int cpu = (io[0][0x205] & 0x08) ? 1 : 0;
        if (io[cpu][0x1A1] & 0x40) raise(cpu, IRQ_CARD);
    }
    return v;
}

// ------------------------------------------------------------------ I/O registers

u32 Nds::ioRead(int cpu, u32 r, int size) {
    if (r == 0x100000) return fifoRecv(cpu);
    if (r == 0x100010) return cartData();
    u32 v = 0;
    for (int i = 0; i < size; i++) v |= u32(ioRead8(cpu, r + i)) << (8 * i);
    return v;
}

u8 Nds::ioRead8(int cpu, u32 r) {
    if (r >= 0x1100) return 0;
    auto byteOf = [r](u32 v) { return u8(v >> (8 * (r & 3))); };
    if (r == 4 || r == 5) {
        u16 st = reg16(cpu, 4) & 0xFFB8;
        int cmp = (st >> 8) | ((st & 0x80) << 1);
        if (line >= 192 && line < 262) st |= 1;
        if (inHblank) st |= 2;
        if (line == cmp) st |= 4;
        return u8(st >> (8 * (r & 1)));
    }
    if (r == 6) return u8(line);
    if (r == 7) return u8(line >> 8);
    if (r >= 0x100 && r < 0x110) {
        Timer& t = timers[cpu][(r - 0x100) / 4];
        return byteOf((t.counter & 0xFFFF) | u32(t.ctrl) << 16);
    }
    if (r >= 0xB0 && r < 0xE0) {
        Dma& d = dma[cpu][(r - 0xB0) / 12];
        u32 w = (r - 0xB0) % 12;
        u32 v = w < 4 ? d.sad : w < 8 ? d.dad : d.cnt;
        return u8(v >> (8 * (w & 3)));
    }
    switch (r) {
    case 0x130: return u8(~keys);
    case 0x131: return u8((~keys >> 8) & 3);
    case 0x136: return cpu ? u8(((keys & KEY_X) ? 0 : 1) | ((keys & KEY_Y) ? 0 : 2) | 0x34 | (touch ? 0 : 0x40)) : 0;
    case 0x180: return u8(ipcSync[cpu ^ 1] >> 8) & 0x0F;
    case 0x181: return u8(ipcSync[cpu] >> 8) & 0x4F;
    case 0x184: case 0x185: {
        const auto &tx = fifo[cpu], &rx = fifo[cpu ^ 1];
        u16 s = ipcCnt[cpu] & 0xC404;
        if (tx.empty()) s |= 1;
        if (tx.size() >= 16) s |= 2;
        if (rx.empty()) s |= 0x100;
        if (rx.size() >= 16) s |= 0x200;
        return u8(s >> (8 * (r & 1)));
    }
    case 0x1C0: return u8(spiCnt);
    case 0x1C1: return u8(spiCnt >> 8);
    case 0x1C2: return spiOut;
    case 0x1A2: return bkOut;
    case 0x603: return cpu == 0 ? 0x06 : 0;   // GXSTAT: 3D FIFO empty and idle, so games don't hang
    case 0x1A6: return io[cpu][r] | ((cartLeft ? 0x80 : 0));
    case 0x208: return u8(ime[cpu]);
    case 0x210: case 0x211: case 0x212: case 0x213: return byteOf(ie[cpu]);
    case 0x214: case 0x215: case 0x216: case 0x217: return byteOf(iflag[cpu]);
    case 0x240: if (cpu == 1) {     // VRAMSTAT
            return u8(((io[0][0x242] & 0x87) == 0x82) | (((io[0][0x243] & 0x87) == 0x82) << 1));
        }
        break;
    case 0x241: if (cpu == 1) return io[0][0x247]; break;
    }
    return io[cpu][r];
}

void Nds::ioWrite(int cpu, u32 r, u32 v, int size) {
    if (r == 0x188) { fifoSend(cpu, size == 4 ? v : size == 2 ? v * 0x10001u : v * 0x01010101u); return; }
    for (int i = 0; i < size; i++) ioWrite8(cpu, r + i, u8(v >> (8 * i)));
    // Side effects that need the whole access to have landed.
    u32 end = r + size;
    if (cpu == 0 && r < 0x2C0 && end > 0x280) updateMath();
    if (r <= 0x1C2 && end > 0x1C2 && cpu == 1) spiTransfer(u8(v >> (8 * (0x1C2 - r))));
    if (r <= 0x1A7 && end > 0x1A7 && (io[cpu][0x1A7] & 0x80)) cartCommand();
}

void Nds::ioWrite8(int cpu, u32 r, u8 v) {
    if (r >= 0x1100) return;
    u32 sh = 8 * (r & 3);
    auto merge = [&](u32& t) { t = (t & ~(0xFFu << sh)) | (u32(v) << sh); };
    if (r >= 0x100 && r < 0x110) {
        Timer& t = timers[cpu][(r - 0x100) / 4];
        if ((r & 3) == 0) t.reload = (t.reload & 0xFF00) | v;
        else if ((r & 3) == 1) t.reload = u16((t.reload & 0x00FF) | v << 8);
        else if ((r & 3) == 2) {
            if (!(t.ctrl & 0x80) && (v & 0x80)) { t.counter = t.reload; t.frac = 0; }
            t.ctrl = v;
        }
        return;
    }
    if (r >= 0xB0 && r < 0xE0) {
        int ch = (r - 0xB0) / 12;
        Dma& d = dma[cpu][ch];
        u32 w = (r - 0xB0) % 12, s = 8 * (w & 3);
        u32& t = w < 4 ? d.sad : w < 8 ? d.dad : d.cnt;
        bool was = d.cnt >> 31;
        t = (t & ~(0xFFu << s)) | (u32(v) << s);
        if (w == 11 && !was && (d.cnt >> 31)) {
            d.src = d.sad; d.dst = d.dad;
            int timing = cpu == 0 ? (d.cnt >> 27) & 7 : (d.cnt >> 28) & 3;
            if (timing == 0) runDma(cpu, ch);
            else if (timing == (cpu == 0 ? 5 : 2) && cartLeft) cartDma(cpu);
        }
        return;
    }
    // Affine reference points are re-latched when written.
    u32 eng = r >> 12, lr = r & 0xFFF;
    if (cpu == 0 && eng < 2 && ((lr >= 0x28 && lr < 0x30) || (lr >= 0x38 && lr < 0x40))) {
        io[cpu][r] = v;
        int bg = lr >= 0x38;
        u32 base = (eng << 12) + 0x28 + bg * 0x10;
        s32 x = s32(reg32(0, base) << 4) >> 4, y = s32(reg32(0, base + 4) << 4) >> 4;
        if (lr & 4) affY[eng][bg] = y; else affX[eng][bg] = x;
        return;
    }
    switch (r) {
    case 0x181: {
        ipcSync[cpu] = u16((ipcSync[cpu] & 0x00FF) | (v & 0x4F) << 8);
        if ((v & 0x20) && (ipcSync[cpu ^ 1] & 0x4000)) raise(cpu ^ 1, IRQ_IPCSYNC);
        return;
    }
    case 0x184:
        if ((v & 4) && !(ipcCnt[cpu] & 4) && fifo[cpu].empty()) raise(cpu, IRQ_SEND_EMPTY);
        ipcCnt[cpu] = u16((ipcCnt[cpu] & ~0x0004) | (v & 4));
        if (v & 8) { fifo[cpu].clear(); fifoLast[cpu ^ 1] = 0; }
        return;
    case 0x185:
        if ((v & 4) && !(ipcCnt[cpu] & 0x400) && !fifo[cpu ^ 1].empty()) raise(cpu, IRQ_RECV_NOT_EMPTY);
        ipcCnt[cpu] = u16((ipcCnt[cpu] & 0x4004) | (v & 0x84) << 8);
        if (v & 0x40) ipcCnt[cpu] &= ~0x4000;
        return;
    case 0x1C0: spiCnt = u16((spiCnt & 0xFF00) | (v & 0x03)); return;
    case 0x1C1: spiCnt = u16((spiCnt & 0x00FF) | v << 8); return;
    case 0x138: if (cpu == 1) rtcWrite(v); return;
    case 0x1A2: backupTransfer(cpu, v); return;
    case 0x208: ime[cpu] = v & 1; return;
    case 0x210: case 0x211: case 0x212: case 0x213: merge(ie[cpu]); return;
    case 0x214: case 0x215: case 0x216: case 0x217: iflag[cpu] &= ~(u32(v) << sh); return;
    case 0x240: case 0x241: case 0x242: case 0x243: case 0x244: case 0x245: case 0x246:
    case 0x247: case 0x248: case 0x249:
        if (cpu == 1) return;                        // read-only mirrors on the ARM7
        break;
    case 0x301:
        if (cpu == 1 && (v & 0xC0) == 0x80) arm7.halted = true;
        return;
    }
    io[cpu][r] = v;
}

// ------------------------------------------------------------------ BIOS calls (high level)

bool Nds::hleSwi(int cpu, u32 num) {
    Cpu& c = cpu ? arm7 : arm9;
    u32* r = c.r;
    switch (num) {
    case 0x00: c.halted = true; return true;                       // SoftReset: just stop
    case 0x03: return true;                                        // WaitByLoop
    case 0x04: case 0x05: {                                        // IntrWait / VBlankIntrWait
        u32 mask = num == 5 ? 1 : r[1];
        bool discard = num == 5 || r[0];
        u32 addr = cpu ? 0x0380FFF8 : dtcmBase + 0x3FF8;
        u32 flags = read<u32>(cpu, addr);
        ime[cpu] = 1;
        if ((flags & mask) && !(discard && !c.waitingIrq)) {
            write<u32>(cpu, addr, flags & ~mask);
            c.waitingIrq = false;
        } else {
            if (discard && !c.waitingIrq) write<u32>(cpu, addr, flags & ~mask);
            c.waitingIrq = true;
            c.halted = true;
            c.jump(c.instrAddr);                                   // retry after the IRQ
        }
        return true;
    }
    case 0x06: c.halted = true; return true;                       // Halt
    case 0x07: c.halted = true; return true;                       // Sleep / Stop
    case 0x08: return true;                                        // SoundBias
    case 0x09: {                                                   // Div
        s32 a = s32(r[0]), b = s32(r[1]);
        s32 q, m;
        if (b == 0) { q = a < 0 ? -1 : 1; m = a; }
        else if (b == -1 && a == INT32_MIN) { q = a; m = 0; }
        else { q = a / b; m = a % b; }
        r[0] = u32(q); r[1] = u32(m); r[3] = q < 0 ? 0u - u32(q) : u32(q);
        return true;
    }
    case 0x0B: case 0x0C: {                                        // CpuSet / CpuFastSet
        u32 src = r[0], dst = r[1], ctl = r[2];
        u32 count = ctl & 0x1FFFFF;
        bool fixed = ctl & (1 << 24), word = num == 0x0C || (ctl & (1 << 26));
        for (u32 i = 0; i < count; i++) {
            if (word) write<u32>(cpu, (dst + i * 4) & ~3u, read<u32>(cpu, (src + (fixed ? 0 : i * 4)) & ~3u));
            else write<u16>(cpu, (dst + i * 2) & ~1u, read<u16>(cpu, (src + (fixed ? 0 : i * 2)) & ~1u));
        }
        return true;
    }
    case 0x0D: r[0] = u32(isqrt64(r[0])); return true;             // Sqrt
    case 0x0E: {                                                   // CRC16
        u16 crc = u16(r[0]);
        for (u32 i = 0; i < r[2] / 2 && i < 0x200000; i++) {
            crc ^= read<u16>(cpu, r[1] + i * 2);
            for (int b = 0; b < 16; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
        }
        r[0] = crc;
        return true;
    }
    case 0x0F: r[0] = 0; return true;                              // IsDebugger
    case 0x11: case 0x12: case 0x14: case 0x15: {                  // LZ77 and RLE decompression
        u32 src = r[0], dst = r[1];
        u32 size = read<u32>(cpu, src) >> 8;
        src += 4;
        std::vector<u8> out;
        out.reserve(size);
        while (out.size() < size) {
            if (num <= 0x12) {
                u8 flags = read<u8>(cpu, src++);
                for (int i = 0; i < 8 && out.size() < size; i++, flags <<= 1) {
                    if (!(flags & 0x80)) { out.push_back(read<u8>(cpu, src++)); continue; }
                    u8 a = read<u8>(cpu, src), b = read<u8>(cpu, src + 1);
                    src += 2;
                    u32 len = (a >> 4) + 3, disp = ((a & 15) << 8 | b) + 1;
                    for (u32 k = 0; k < len && out.size() < size; k++)
                        out.push_back(disp <= out.size() ? out[out.size() - disp] : 0);
                }
            } else {
                u8 f = read<u8>(cpu, src++);
                if (f & 0x80) {
                    u8 value = read<u8>(cpu, src++);
                    for (int k = 0; k < (f & 0x7F) + 3 && out.size() < size; k++) out.push_back(value);
                } else {
                    for (int k = 0; k < (f & 0x7F) + 1 && out.size() < size; k++) out.push_back(read<u8>(cpu, src++));
                }
            }
        }
        out.resize((out.size() + 3) & ~size_t(3));
        for (size_t i = 0; i < out.size(); i += 2)
            write<u16>(cpu, dst + u32(i), u16(out[i] | out[i + 1] << 8));
        return true;
    }
    case 0x10: {                                                   // BitUnPack
        u32 src = r[0], dst = r[1], info = r[2];
        u32 len = read<u16>(cpu, info), sw = read<u8>(cpu, info + 2), dw = read<u8>(cpu, info + 3);
        u32 off = read<u32>(cpu, info + 4), out = 0, bits = 0;
        if (!(sw == 1 || sw == 2 || sw == 4 || sw == 8) || !dw || dw > 32 || (dw & (dw - 1))) return true;
        for (u32 i = 0; i < len; i++) {
            u8 byte = read<u8>(cpu, src + i);
            for (u32 b = 0; b < 8; b += sw) {
                u32 v = (byte >> b) & ((1u << sw) - 1);
                if (v || (off >> 31)) v += off & 0x7FFFFFFF;
                out |= v << bits; bits += dw;
                if (bits >= 32) { write<u32>(cpu, dst, out); dst += 4; out = bits = 0; }
            }
        }
        return true;
    }
    case 0x13: {                                                   // Huffman
        u32 src = r[0], dst = r[1], head = read<u32>(cpu, src);
        u32 width = head & 15, size = head >> 8;
        if (width != 4 && width != 8) return true;
        u32 tree = src + 5, stream = src + 4 + (read<u8>(cpu, src + 4) + 1) * 2;
        u32 node = tree, out = 0, bits = 0, done = 0, limit = size * 8 + 1024;
        while (done < size && limit) {
            u32 word = read<u32>(cpu, stream); stream += 4;
            for (int i = 31; i >= 0 && done < size && limit; i--, limit--) {
                u8 n = read<u8>(cpu, node);
                u32 bit = (word >> i) & 1;
                u32 child = (node & ~1u) + (n & 0x3F) * 2 + 2 + bit;
                if (n & (bit ? 0x40 : 0x80)) {
                    out |= u32(read<u8>(cpu, child)) << bits; bits += width; node = tree;
                    if (bits >= 32) { write<u32>(cpu, dst, out); dst += 4; done += 4; out = bits = 0; }
                } else node = child;
            }
        }
        return true;
    }
    case 0x16: case 0x18: {                                        // difference filters
        u32 src = r[0], dst = r[1], size = read<u32>(cpu, src) >> 8;
        src += 4;
        u16 acc = 0; u8 lo = 0;
        for (u32 i = 0; i < size; i += (num == 0x18 ? 2 : 1)) {
            if (num == 0x18) { acc = u16(acc + read<u16>(cpu, src + i)); write<u16>(cpu, dst + i, acc); }
            else {
                acc = u8(acc + read<u8>(cpu, src + i));
                if (i & 1) write<u16>(cpu, dst + i - 1, u16(lo | acc << 8)); else lo = u8(acc);
            }
        }
        return true;
    }
    default: return true;                                          // unimplemented calls are no-ops
    }
}

// ------------------------------------------------------------------ main loop

void Nds::setInput(u32 k, bool t, int x, int y) {
    keys = k; touch = t;
    touchX = std::clamp(x, 0, SCREEN_W - 1); touchY = std::clamp(y, 0, SCREEN_H - 1);
}

void Nds::runFrame() {
    constexpr int SLICE = 32, LINE_CYCLES = 2130, DRAW_CYCLES = 1606;
    for (line = 0; line < 263; line++) {
        for (int c = 0; c < 2; c++) {
            u16 st = reg16(c, 4);
            int cmp = (st >> 8) | ((st & 0x80) << 1);
            if (line == cmp && (st & 0x20)) raise(c, IRQ_VCOUNT);
        }
        if (line == 0) latchAffine();
        if (line == 192) {
            for (int c = 0; c < 2; c++) {
                if (reg16(c, 4) & 8) raise(c, IRQ_VBLANK);
                triggerDma(c, 1);
                u16 kc = reg16(c, 0x132);
                if (kc & 0x4000) {
                    u32 m = kc & 0x3FF, k = keys & 0x3FF;
                    if ((kc & 0x8000) ? (k & m) == m : (k & m) != 0) raise(c, IRQ_KEYPAD);
                }
            }
        }
        inHblank = false;
        for (int done = 0; done < LINE_CYCLES; done += SLICE) {
            int step = std::min(SLICE, LINE_CYCLES - done);
            if (!inHblank && done >= DRAW_CYCLES) {
                inHblank = true;
                if (line < 192) { renderLine(line); triggerDma(0, 2); }
                for (int c = 0; c < 2; c++) if (reg16(c, 4) & 0x10) raise(c, IRQ_HBLANK);
            }
            // Timing is approximate: ARM9 one instruction per 66 MHz cycle, no wait states.
            checkIrq(0);
            for (int i = 0; i < step * 2 && !arm9.halted; i++) {
                arm9.step();
                if (ie[0] & iflag[0] && ime[0] && !(arm9.cpsr & FI)) arm9.irq();
            }
            checkIrq(1);
            // The ARM7 averages about two bus cycles per instruction from main RAM.
            for (int i = 0; i < step / 2 && !arm7.halted; i++) {
                arm7.step();
                if (ie[1] & iflag[1] && ime[1] && !(arm7.cpsr & FI)) arm7.irq();
            }
            tickTimers(step);
        }
    }
}
