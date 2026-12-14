/* BananaDS demo and self-test. Top: test results. Bottom: move the banana. */
#include "io.h"
#include "font.h"
#define DTCM 0x03000000
static volatile u32 vblanks, timer_irqs, last_msg, msgs;
static void irq(void) {
    u32 f = IF & IE; IF = f;
    if (f & 1) vblanks++;
    if (f & 8) timer_irqs++;
    if (f & (1 << 18)) while (!(FIFOCNT & 0x100)) { last_msg = FIFORECV; msgs++; }
    R32(DTCM + 0x3FF8) |= f;
}
static u16 *const bg = (u16*)0x06000000;          /* top screen, 16-bit bitmap */
static void text(int x, int y, const char *s, u16 col) {
    for (; *s; s++, x += 6)
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 5; c++)
                if (font[*s - 32][r] >> (4 - c) & 1) bg[(y + r) * 256 + x + c] = col | 0x8000;
}
static int row = 34, fails;
static void check(const char *name, int ok) {
    text(16, row, name, 0x7FFF);
    text(200, row, ok ? "PASS" : "FAIL", ok ? 0x03E0 : 0x001F);
    row += 11; if (!ok) fails++;
}
static u32 src[64], dst[64];
__attribute__((target("thumb"), noinline)) static u32 thumb_sum(u32 n) { u32 s = 0; for (u32 i = 1; i <= n; i++) s += i; return s; }

int main(void) {
    R32(DTCM + 0x3FFC) = (u32)irq;
    R16(0x04000304) = 0x820F;                     /* engine A on the top screen */
    R8(0x04000240) = 0x81;                        /* bank A: main BG */
    R8(0x04000242) = 0x84;                        /* bank C: sub BG */
    R8(0x04000243) = 0x84;                        /* bank D: sub OBJ */
    R32(0x04000000) = 0x00010000 | 5 | 0x800;     /* mode 5, BG3 */
    R16(0x0400000E) = 0x4084;                     /* 256x256 direct colour */
    R16(0x04000030) = 256; R16(0x04000036) = 256;
    for (int i = 0; i < 256 * 192; i++) bg[i] = 0x8000 | (4 << 10);

    FIFOCNT = 0x8408;
    DISPSTAT = 8; IE = 1 | 8 | (1 << 18); IME = 1;

    text(16, 10, "BANANADS SELF TEST", 0x03FF);
    vblank_wait();
    u32 v0 = vblanks; vblank_wait(); vblank_wait();
    check("VBLANK IRQ", vblanks - v0 == 2);
    check("THUMB INTERWORK", thumb_sum(100) == 5050);

    for (int i = 0; i < 64; i++) src[i] = i * 0x01010101u;
    R32(0x040000D4) = (u32)src; R32(0x040000D8) = (u32)dst; R32(0x040000DC) = 0x84000000 | 64;
    int same = 1; for (int i = 0; i < 64; i++) same &= dst[i] == src[i];
    check("DMA COPY", same);

    R16(0x04000100) = 0xFF00; R16(0x04000102) = 0x00C0;
    vblank_wait();
    R16(0x04000102) = 0;
    check("TIMER IRQ", timer_irqs > 100);

    R16(0x04000280) = 0; R32(0x04000290) = (u32)-1000; R32(0x04000298) = 7;
    check("HARDWARE DIVIDE", (int)R32(0x040002A0) == -142 && (int)R32(0x040002A8) == -6);
    R16(0x040002B0) = 0; R32(0x040002B8) = 1000000;
    check("HARDWARE SQRT", R32(0x040002B4) == 1000);

    register u32 r0 __asm__("r0") = 100, r1 __asm__("r1") = 7;
    __asm__ volatile("swi 0x090000" : "+r"(r0), "+r"(r1) :: "r2", "r3");
    check("BIOS DIVIDE", r0 == 14 && r1 == 2);

    for (int i = 0; i < 5; i++) vblank_wait();
    check("ARM7 IPC FIFO", msgs >= 3);
    text(16, 130, fails ? "SOME TESTS FAILED" : "ALL TESTS PASSED", fails ? 0x001F : 0x03E0);
    text(16, 160, "D-PAD OR STYLUS MOVES THE BANANA", 0x03FF);

    /* bottom screen: tiled background and a banana sprite on engine B */
    u16 *tiles = (u16*)0x06204000, *map = (u16*)0x06200000, *pal = (u16*)0x05000400;
    pal[0] = 0x2000; pal[1] = 0x3C61; pal[2] = 0x4CA2;
    for (int i = 0; i < 16; i++) tiles[i] = 0x1111, tiles[16 + i] = 0x2222;
    for (int y = 0; y < 32; y++) for (int x = 0; x < 32; x++) map[y * 32 + x] = ((x / 2 + y / 2) & 1);
    R32(0x04001000) = 0x00010000 | 0x100 | 0x1000 | 0x10;
    R16(0x04001008) = 0x0004;                     /* char base 0x4000 */

    static const char *shape[16] = {
        "............33..", "...........3113.", "...........2113.", "..........21113.",
        "..........21113.", ".........211113.", ".........211113.", "........2111113.",
        ".......21111113.", "......211111123.", "...222111111123.", ".22111111111233.",
        "3111111111123...", ".3311111122333..", "...3333333......", "................"};
    u16 *gfx = (u16*)0x06600000, *opal = (u16*)0x05000600;
    opal[1] = 0x03FF; opal[2] = 0x02BF; opal[3] = 0x0D4C;
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x += 4) {
        u16 v = 0;
        for (int i = 0; i < 4; i++) { char ch = shape[y][x + i]; v |= (ch == '.' ? 0 : ch - '0') << (i * 4); }
        gfx[((y / 8) * 2 + x / 8) * 16 + (y % 8) * 2 + (x % 8) / 4] = v;
    }
    u16 *oam = (u16*)0x07000400;
    for (int i = 0; i < 128; i++) oam[i * 4] = 0x200;
    /* affine, double size, 2x zoom */
    oam[3] = 128; oam[7] = 0; oam[11] = 0; oam[15] = 128;

    int x = 128, y = 96;
    for (;;) {
        vblank_wait();
        u32 k = ~R16(0x04000130), m = last_msg;
        if (k & 16) x += 2;
        if (k & 32) x -= 2;
        if (k & 64) y -= 2;
        if (k & 128) y += 2;
        if (m & 4) { x = (m >> 8) & 255; y = (m >> 16) & 255; }
        oam[0] = ((y - 32) & 255) | 0x300;
        oam[1] = ((x - 32) & 511) | 0x4000;
        oam[2] = 0;
    }
}
