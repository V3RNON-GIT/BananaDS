/* ARM7: reads X/Y and the touchscreen, and sends them to the ARM9 every frame. */
#include "io.h"
static void irq(void) { u32 f = IF & IE; IF = f; R32(0x0380FFF8) |= f; }
static u32 spi_read(u8 cmd) {
    R16(0x040001C0) = 0x8A01; R8(0x040001C2) = cmd;
    R8(0x040001C2) = 0; u32 hi = R8(0x040001C2);
    R16(0x040001C0) = 0x8201; R8(0x040001C2) = 0; u32 lo = R8(0x040001C2);
    return ((hi << 8 | lo) >> 3) & 0xFFF;
}
int main(void) {
    R32(0x0380FFFC) = (u32)irq;
    FIFOCNT = 0x8008;
    DISPSTAT = 8; IE = 1; IME = 1;
    for (;;) {
        vblank_wait();
        u32 ext = R8(0x04000136), msg = 0;
        if (!(ext & 1)) msg |= 1;
        if (!(ext & 2)) msg |= 2;
        if (!(ext & 0x40)) {
            u32 x = spi_read(0xD0) / 16, y = spi_read(0x90) / 16;
            msg |= 4 | x << 8 | y << 16;
        }
        FIFOSEND = msg;
    }
}
