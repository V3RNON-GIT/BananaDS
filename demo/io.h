typedef unsigned char u8; typedef unsigned short u16; typedef unsigned u32;
#define R8(a)  (*(volatile u8 *)(a))
#define R16(a) (*(volatile u16*)(a))
#define R32(a) (*(volatile u32*)(a))
#define DISPSTAT R16(0x04000004)
#define IME R32(0x04000208)
#define IE  R32(0x04000210)
#define IF  R32(0x04000214)
#define FIFOCNT R16(0x04000184)
#define FIFOSEND R32(0x04000188)
#define FIFORECV R32(0x04100000)
static inline void vblank_wait(void) {
#ifdef __thumb__
    __asm__ volatile("swi 0x05" ::: "r0","r1","r2","r3","memory");
#else
    __asm__ volatile("swi 0x050000" ::: "r0","r1","r2","r3","memory");
#endif
}
