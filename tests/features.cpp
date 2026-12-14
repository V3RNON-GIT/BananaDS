// Drives the hardware registers directly to check saves, firmware, RTC, cart DMA and 2D effects.
#include "nds.h"
#include <cstdio>
#include <ctime>
#include <memory>
#include <string>

static int fails;
#define CHECK(name, cond) do { bool ok_ = (cond); printf("  %-34s %s\n", name, ok_ ? "ok" : "FAILED"); fails += !ok_; } while (0)

int main(int argc, char** argv) {
    auto n = std::make_unique<Nds>();
    std::string err;
    if (argc < 3 || !n->loadRom(argv[1], err)) { puts("usage: features rom.nds tmp.sav"); return 2; }
    Bus& a9 = n->bus9; Bus& a7 = n->bus7;
    auto idle = [&] {
        n->arm9.halted = n->arm7.halted = true;
        for (Bus* b : {&a9, &a7}) { b->write32(0x04000208, 0); b->write32(0x04000210, 0); }
    };
    idle();

    auto spi = [&](const std::initializer_list<int>& bytes, int extra) {   // save chip
        std::string out;
        int left = int(bytes.size()) + extra;
        auto it = bytes.begin();
        while (left--) {
            a9.write16(0x040001A0, left ? 0xA040 : 0xA000);
            a9.write8(0x040001A2, it != bytes.end() ? u8(*it++) : 0);
            out += char(a9.read8(0x040001A2));
        }
        return out.substr(bytes.size());
    };
    n->openSave(argv[2], 65536);
    spi({0x06}, 0); spi({0x02, 0x12, 0x34, 'O', 'K'}, 0);
    CHECK("EEPROM write then read", spi({0x03, 0x12, 0x34}, 2) == "OK");
    spi({0x02, 0x12, 0x34, 'N', 'O'}, 0);
    CHECK("write needs write-enable", spi({0x03, 0x12, 0x34}, 2) == "OK");
    CHECK("save flushed to disk", n->flushSave());
    n->openSave(argv[2], 512);
    CHECK("save reloads with its own size", spi({0x03, 0x12, 0x34}, 2) == "OK");
    std::remove(argv[2]);
    n->openSave(argv[2], 262144);
    spi({0x06}, 0); spi({0x0A, 0x01, 0x00, 0x00, 'F', 'L'}, 0);
    CHECK("flash page write", spi({0x03, 0x01, 0x00, 0x00}, 2) == "FL");
    CHECK("flash fast read", spi({0x0B, 0x01, 0x00, 0x00, 0}, 2) == "FL");
    spi({0x06}, 0); spi({0xD8, 0x01, 0x00, 0x00}, 0);
    CHECK("flash sector erase", spi({0x03, 0x01, 0x00, 0x00}, 2) == "\xFF\xFF");

    auto fw = [&](u32 addr, int len) {
        std::string out;
        const u8 cmd[4] = {3, u8(addr >> 16), u8(addr >> 8), u8(addr)};
        for (int i = 0; i < 4 + len; i++) {
            a7.write16(0x040001C0, i < 3 + len ? 0x8900 : 0x8100);
            a7.write8(0x040001C2, i < 4 ? cmd[i] : 0);
            if (i >= 4) out += char(a7.read8(0x040001C2));
        }
        return out;
    };
    CHECK("firmware nickname", fw(0x3FE06, 4) == std::string("B\0a\0", 4));

    auto rtcBits = [&](int v, bool write) {
        int in = 0;
        for (int i = 0; i < 8; i++) {
            int bit = write ? (v >> (7 - i)) & 1 : 0, dir = write ? 0x10 : 0;
            a7.write8(0x04000138, u8(0x64 | dir | bit));
            a7.write8(0x04000138, u8(0x66 | dir | bit));
            in |= (a7.read8(0x04000138) & 1) << i;
        }
        return in;
    };
    a7.write8(0x04000138, 0x62); a7.write8(0x04000138, 0x66);
    rtcBits(0x65, true);                               // read date and time
    const int year = rtcBits(0, false);
    a7.write8(0x04000138, 0x62);
    time_t now = time(nullptr);
    const int y = localtime(&now)->tm_year % 100;
    CHECK("real-time clock year", year == ((y / 10) << 4 | y % 10));

    a9.write32(0x040000D4, 0x04100010); a9.write32(0x040000D8, 0x02100000);
    a9.write32(0x040000DC, 0xAF000001);                // card DMA, repeat, one word
    a9.write8(0x040001A1, 0x80);
    a9.write8(0x040001A8, 0xB7); a9.write8(0x040001AA, 0); a9.write8(0x040001AB, 0x80); // address 0x8000
    a9.write32(0x040001A4, 0xA1000000);                // 0x200-byte block
    FILE* f = fopen(argv[1], "rb");
    u32 want = 0;
    fseek(f, 0x8000 + 0x1FC, SEEK_SET);
    const bool got = fread(&want, 4, 1, f) == 1;
    fclose(f);
    CHECK("cartridge DMA moves whole block", got && a9.read32(0x021001FC) == want && !(a9.read32(0x040001A4) >> 31));
    a9.write32(0x040000DC, 0);

    // --- video: engine A on top, BG0 text, 256 colours
    auto frame = [&] { n->runFrame(); idle(); };
    auto pixel = [&](int x, int yy) { return n->fb[0][yy * 256 + x] & 0xF8F8F8; };
    auto clearVideo = [&] {
        for (u32 r = 0; r < 0x58; r += 4) a9.write32(0x04000000 + r, 0);
        for (u32 i = 0; i < 0x400; i += 2) { a9.write16(0x07000000 + i, i % 8 == 0 ? 0x200 : 0); a9.write16(0x05000000 + i, 0); }
    };
    a9.write16(0x04000304, 0x820F);
    a9.write8(0x04000240, 0x81);                       // bank A: BG
    a9.write8(0x04000241, 0x82);                       // bank B: OBJ
    clearVideo();
    for (u32 i = 0; i < 64; i += 2) a9.write16(0x06000040 + i, 0x0101);   // tile 1
    for (u32 i = 0; i < 0x800; i += 2) a9.write16(0x06000800 + i, 0x0001);
    a9.write16(0x05000002, 0x001F);                    // colour 1: red
    a9.write16(0x04000008, 0x0180);                    // screen base 1, 256 colours
    a9.write32(0x04000000, 0x00010100);
    frame();
    CHECK("text background", pixel(10, 10) == 0xF80000);

    a9.write16(0x05000000, 0x7C00);                    // blue backdrop
    a9.write16(0x04000050, 0x2041); a9.write16(0x04000052, 0x0808);
    frame();
    CHECK("alpha blending", pixel(10, 10) == 0x780078);

    a9.write16(0x04000050, 0);
    a9.write32(0x04000000, 0x00012100);                // window 0
    a9.write16(0x04000040, 0x0040); a9.write16(0x04000044, 0x00C0);
    a9.write16(0x04000048, 0x003F); a9.write16(0x0400004A, 0x0000);
    frame();
    CHECK("window", pixel(10, 10) == 0xF80000 && pixel(100, 10) == 0x0000F8);

    a9.write8(0x04000244, 0x80);                       // bank E: fill the ext palette via LCDC
    a9.write16(0x06880002, 0x03E0);
    a9.write8(0x04000244, 0x84);
    a9.write32(0x04000000, 0x40010100);
    frame();
    CHECK("extended palette", pixel(10, 10) == 0x00F800);

    clearVideo();
    for (u32 i = 0; i < 512; i += 2) a9.write16(0x06400000 + i, 0xFFFF);  // white 16x16 bitmap
    a9.write16(0x07000000, 0x0C00); a9.write16(0x07000002, 0x4000); a9.write16(0x07000004, 0xF000);
    a9.write32(0x04000000, 0x00011040);
    frame();
    CHECK("direct-colour bitmap sprite", pixel(8, 8) == 0xF8F8F8 && pixel(40, 8) == 0);

    printf("%s\n", fails ? "feature tests FAILED" : "feature tests passed");
    return fails ? 1 : 0;
}
