// BananaDS system: memory map, I/O, timing and 2D video.
#pragma once
#include "cpu.h"
#include <array>
#include <deque>
#include <string>
#include <vector>

enum Key : u32 { KEY_A = 1, KEY_B = 2, KEY_SELECT = 4, KEY_START = 8, KEY_RIGHT = 16, KEY_LEFT = 32,
                 KEY_UP = 64, KEY_DOWN = 128, KEY_R = 256, KEY_L = 512, KEY_X = 1024, KEY_Y = 2048 };
constexpr int SCREEN_W = 256, SCREEN_H = 192;

class Nds;

struct Timer { u16 reload = 0, ctrl = 0; u32 counter = 0, frac = 0; };
struct Dma   { u32 sad = 0, dad = 0, cnt = 0, src = 0, dst = 0; };

// Per-CPU view of the machine. id 0 = ARM9, id 1 = ARM7.
struct CpuBus : Bus {
    Nds& n; const int id;
    CpuBus(Nds& n, int id) : n(n), id(id) {}
    u8 read8(u32 a) override;   u16 read16(u32 a) override;   u32 read32(u32 a) override;
    void write8(u32 a, u8 v) override; void write16(u32 a, u16 v) override; void write32(u32 a, u32 v) override;
    u16 code16(u32 a) override; u32 code32(u32 a) override;
    bool swi(u32 num) override;
    u32 cp15Read(u32 id) override; void cp15Write(u32 id, u32 v) override;
};

class Nds {
public:
    Nds();
    bool loadRom(const std::string& path, std::string& err);
    void reset();
    // Cartridge save memory. Size picks the chip: 512, 8K/64K EEPROM, or 256K+ flash.
    void openSave(const std::string& path, size_t size);
    bool flushSave();
    void runFrame();
    void setInput(u32 keys, bool touching, int tx, int ty);

    u32 fb[2][SCREEN_W * SCREEN_H];       // 0xAARRGGBB; [0] is the top screen
    std::string title;
    CpuBus bus9{*this, 0}, bus7{*this, 1};
    Cpu arm9{bus9, true}, arm7{bus7, false};

private:
    friend struct CpuBus;
    std::vector<u8> save, firmware;
    std::string savePath;
    bool saveDirty = false, saveWel = false;
    std::vector<u8> bkCmd; u8 bkOut = 0;
    std::vector<u8> fwCmd;
    u8 rtcIn = 0, rtcOut = 0, rtcStat1 = 2, rtcStat2 = 0; int rtcBit = 0, rtcByte = 0, rtcCmd = -1;
    std::vector<u8> rom, mainRam, wram, wram7, itcm, dtcm, pal, oam, vram, bios9, bios7;
    u8 io[2][0x1100] = {};               // raw register backing store
    u32 ime[2] = {}, ie[2] = {}, iflag[2] = {};
    Timer timers[2][4];
    Dma dma[2][4];
    u16 ipcSync[2] = {}, ipcCnt[2] = {};
    std::deque<u32> fifo[2];             // fifo[i] is the queue CPU i sends into
    u32 fifoLast[2] = {};
    u32 keys = 0; bool touch = false; int touchX = 0, touchY = 0;
    u16 spiCnt = 0; u8 spiOut = 0, spiCtl = 0; u16 spiVal = 0; int spiByte = 0;
    u32 itcmSize = 0x02000000, dtcmBase = 0x027C0000, dtcmSize = 0x4000, cp15ctl = 0, dtcmReg = 0, itcmReg = 0;
    int line = 0; bool inHblank = false, dmaActive = false;
    u32 cartPos = 0, cartLeft = 0; bool cartId = false;
    s32 affX[2][2] = {}, affY[2][2] = {}; // latched affine reference points, per engine, BG2/3

    // memory
    u8* plain(int cpu, u32 a, bool write, bool code);
    u8* vramPtr(int cpu, u32 a);
    u32 mapVram(u32 a);
    template <class T> T read(int cpu, u32 a, bool code = false);
    template <class T> void write(int cpu, u32 a, T v);
    u32 ioRead(int cpu, u32 reg, int size);
    void ioWrite(int cpu, u32 reg, u32 v, int size);
    u8 ioRead8(int cpu, u32 reg);
    void ioWrite8(int cpu, u32 reg, u8 v);
    u32 reg32(int cpu, u32 r) const; u16 reg16(int cpu, u32 r) const;

    // peripherals
    void raise(int cpu, int bit);
    void checkIrq(int cpu);
    void tickTimers(u32 cycles);
    void runDma(int cpu, int ch);
    void triggerDma(int cpu, int timing);
    void fifoSend(int cpu, u32 v);
    u32 fifoRecv(int cpu);
    void updateMath();
    void spiTransfer(u8 v);
    void cartCommand();
    void cartDma(int cpu);
    void backupTransfer(int cpu, u8 v);
    u8 firmwareByte(u8 v, bool hold);
    void rtcWrite(u8 v);
    void buildFirmware();
    u8* extPal(int eng, bool obj, u32 offset);
    u32 cartData();
    bool hleSwi(int cpu, u32 num);

    // video (video.cpp)
    void renderLine(int y);
    void renderEngine(int eng, int y, u32* out);
    void latchAffine();
};
