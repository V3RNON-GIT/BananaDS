// Scanline renderer for both 2D engines.
#include "nds.h"
#include <algorithm>
#include <cstring>

namespace {
constexpr u16 TRANSPARENT = 0x8000;
inline u16 le16(const u8* p) { u16 v; memcpy(&v, p, 2); return v; }
inline u32 rgb(u16 c, int bright) {
    int ch[3] = {c & 31, (c >> 5) & 31, (c >> 10) & 31};
    u32 out = 0xFF000000;
    for (int i = 0; i < 3; i++) {
        int v = (ch[i] << 3) | (ch[i] >> 2);
        if (bright > 0) v += (255 - v) * bright / 16;
        else if (bright < 0) v -= v * -bright / 16;
        out |= u32(v) << (16 - 8 * i);
    }
    return out;
}
}

void Nds::latchAffine() {
    for (int e = 0; e < 2; e++)
        for (int bg = 0; bg < 2; bg++) {
            u32 base = (e << 12) + 0x28 + bg * 0x10;
            affX[e][bg] = s32(reg32(0, base) << 4) >> 4;
            affY[e][bg] = s32(reg32(0, base + 4) << 4) >> 4;
        }
}

// VRAM lent to extended palettes. `offset` is bytes into the BG (32K) or OBJ (8K) palette space.
u8* Nds::extPal(int eng, bool obj, u32 offset) {
    auto cnt = [&](int b) { return io[0][b < 7 ? 0x240 + b : 0x241 + b]; };
    auto is = [&](int b, int mst) { return (cnt(b) & 0x87) == (0x80 | mst); };
    static const u32 base[9] = {0, 0x20000, 0x40000, 0x60000, 0x80000, 0x90000, 0x94000, 0x98000, 0xA0000};
    if (eng == 1) {
        if (!obj && is(7, 2)) return &vram[base[7] + offset];
        if (obj && is(8, 3)) return &vram[base[8] + offset];
        return nullptr;
    }
    for (int b = 5; b <= 6; b++) {
        if (obj && is(b, 5)) return &vram[base[b] + offset];
        u32 start = ((cnt(b) >> 3) & 1) * 0x4000;
        if (!obj && is(b, 4) && offset - start < 0x4000) return &vram[base[b] + offset - start];
    }
    if (!obj && is(4, 4)) return &vram[base[4] + offset];
    return nullptr;
}

void Nds::renderEngine(int eng, int y, u32* out) {
    const u32 rb = eng << 12;
    const u32 dispcnt = reg32(0, rb);
    const u32 mode = eng == 0 ? (dispcnt >> 16) & 3 : (dispcnt >> 16) & 1;
    const u16 mb = reg16(0, rb + 0x6C);
    int bright = 0;
    if ((mb >> 14) == 1 || (mb >> 14) == 2) {
        bright = mb & 31; if (bright > 16) bright = 16;
        if ((mb >> 14) == 2) bright = -bright;
    }
    if (mode == 0) { for (int x = 0; x < 256; x++) out[x] = 0xFFFFFFFF; return; }
    if (mode == 2) {                                  // show a VRAM bank directly
        const u8* src = &vram[((dispcnt >> 18) & 3) * 0x20000 + y * 512];
        for (int x = 0; x < 256; x++) out[x] = rgb(le16(src + x * 2), bright);
        return;
    }
    if (mode == 3 || (dispcnt & 0x80)) { for (int x = 0; x < 256; x++) out[x] = 0xFF000000; return; }

    const u32 bgBase = eng ? 0x06200000 : 0x06000000;
    const u32 objBase = eng ? 0x06600000 : 0x06400000;
    const u8* bgPal = &pal[eng * 0x400];
    const u8* objPal = bgPal + 0x200;
    auto v8 = [&](u32 a) -> u8 { u32 o = mapVram(a); return o == ~0u ? 0 : vram[o]; };
    auto v16 = [&](u32 a) -> u16 { u32 o = mapVram(a); return o == ~0u ? 0 : le16(&vram[o]); };

    u16 layer[4][256];
    u16 obj[256]; u8 objPrio[256];
    u8 objAlpha[256] = {};            // 0 normal, 1 semi-transparent, 2..17 bitmap alpha + 1
    bool objWin[256] = {};
    for (auto& l : layer) for (u16& p : l) p = TRANSPARENT;
    for (int x = 0; x < 256; x++) { obj[x] = TRANSPARENT; objPrio[x] = 4; }

    const u32 bgMode = dispcnt & 7;
    const u32 charOfs = eng ? 0 : ((dispcnt >> 24) & 7) * 0x10000;
    const u32 scrOfs = eng ? 0 : ((dispcnt >> 27) & 7) * 0x10000;

    for (int bg = 0; bg < 4; bg++) {
        if (!(dispcnt & (0x100 << bg))) continue;
        enum { TEXT, AFFINE, EXTENDED, NONE } type = TEXT;
        if (bg == 2) type = bgMode == 2 || bgMode == 4 ? AFFINE : bgMode == 5 ? EXTENDED : bgMode >= 6 ? NONE : TEXT;
        if (bg == 3) type = bgMode == 0 ? TEXT : bgMode <= 2 ? AFFINE : bgMode <= 5 ? EXTENDED : NONE;
        if (bg < 2 && bgMode >= 6) type = NONE;
        if (bg == 0 && eng == 0 && (dispcnt & 8)) type = NONE;     // 3D layer: not emulated
        if (type == NONE) continue;

        const u16 cnt = reg16(0, rb + 8 + bg * 2);
        const u32 charBase = bgBase + ((cnt >> 2) & 15) * 0x4000 + charOfs;
        const u32 screenBase = bgBase + ((cnt >> 8) & 31) * 0x800 + scrOfs;
        const u32 size = cnt >> 14;

        if (type == TEXT) {
            const u32 w = (size & 1) ? 512 : 256, h = (size & 2) ? 512 : 256;
            const u32 hofs = reg16(0, rb + 0x10 + bg * 4), vofs = reg16(0, rb + 0x12 + bg * 4);
            const u32 py = (y + vofs) & (h - 1);
            const bool c256 = cnt & 0x80;
            for (int x = 0; x < 256; x++) {
                const u32 px = (x + hofs) & (w - 1);
                u32 block = (px >> 8) + (py >> 8) * (w >> 8);
                const u16 e = v16(screenBase + block * 0x800 + ((py & 255) / 8 * 32 + (px & 255) / 8) * 2);
                u32 tx = px & 7, ty = py & 7;
                if (e & 0x400) tx = 7 - tx;
                if (e & 0x800) ty = 7 - ty;
                if (c256) {
                    u8 i = v8(charBase + (e & 0x3FF) * 64 + ty * 8 + tx);
                    if (i) {
                        const u8* pl = bgPal + i * 2;
                        if (dispcnt & (1u << 30)) {
                            u32 slot = bg + ((bg < 2 && (cnt & 0x2000)) ? 2 : 0);
                            u8* ep = extPal(eng, false, slot * 0x2000 + ((e >> 12) * 256 + i) * 2);
                            if (ep) pl = ep;
                        }
                        layer[bg][x] = le16(pl) & 0x7FFF;
                    }
                } else {
                    u8 i = v8(charBase + (e & 0x3FF) * 32 + ty * 4 + tx / 2);
                    i = (tx & 1) ? i >> 4 : i & 15;
                    if (i) layer[bg][x] = le16(bgPal + ((e >> 12) * 16 + i) * 2) & 0x7FFF;
                }
            }
            continue;
        }

        const int k = bg - 2;
        const u32 pb = rb + 0x20 + k * 0x10;
        const s32 pa = s16(reg16(0, pb)), pc = s16(reg16(0, pb + 4));
        const bool wrap = cnt & 0x2000;
        u32 w = 128u << size, h = w;
        const bool bitmap = type == EXTENDED && (cnt & 0x80);
        if (bitmap) {
            static const u32 ws[4] = {128, 256, 512, 512}, hs[4] = {128, 256, 256, 512};
            w = ws[size]; h = hs[size];
        }
        const u32 bmpBase = bgBase + ((cnt >> 8) & 31) * 0x4000;
        s32 cx = affX[eng][k], cy = affY[eng][k];
        for (int x = 0; x < 256; x++, cx += pa, cy += pc) {
            s32 px = cx >> 8, py = cy >> 8;
            if (wrap) { px &= w - 1; py &= h - 1; }
            else if (u32(px) >= w || u32(py) >= h) continue;
            if (bitmap) {
                if (cnt & 4) {
                    u16 c = v16(bmpBase + (py * w + px) * 2);
                    if (c & 0x8000) layer[bg][x] = c & 0x7FFF;
                } else {
                    u8 i = v8(bmpBase + py * w + px);
                    if (i) layer[bg][x] = le16(bgPal + i * 2) & 0x7FFF;
                }
                continue;
            }
            u32 tile, tx = px & 7, ty = py & 7, palNum = 0;
            if (type == AFFINE) tile = v8(screenBase + (py / 8) * (w / 8) + px / 8);
            else {
                u16 e = v16(screenBase + ((py / 8) * (w / 8) + px / 8) * 2);
                tile = e & 0x3FF;
                palNum = e >> 12;
                if (e & 0x400) tx = 7 - tx;
                if (e & 0x800) ty = 7 - ty;
            }
            u8 i = v8(charBase + tile * 64 + ty * 8 + tx);
            if (!i) continue;
            const u8* pl = bgPal + i * 2;
            if (type == EXTENDED && (dispcnt & (1u << 30))) {
                if (u8* ep = extPal(eng, false, bg * 0x2000 + (palNum * 256 + i) * 2)) pl = ep;
            }
            layer[bg][x] = le16(pl) & 0x7FFF;
        }
    }

    // Affine reference points advance once per line.
    for (int k = 0; k < 2; k++) {
        u32 pb = rb + 0x20 + k * 0x10;
        affX[eng][k] += s16(reg16(0, pb + 2));
        affY[eng][k] += s16(reg16(0, pb + 6));
    }

    if (dispcnt & 0x1000) {
        const u8* table = &oam[eng * 0x400];
        static const int dims[3][4][2] = {
            {{8, 8}, {16, 16}, {32, 32}, {64, 64}},
            {{16, 8}, {32, 8}, {32, 16}, {64, 32}},
            {{8, 16}, {8, 32}, {16, 32}, {32, 64}}};
        for (int n = 0; n < 128; n++) {
            const u16 a0 = le16(table + n * 8), a1 = le16(table + n * 8 + 2), a2 = le16(table + n * 8 + 4);
            const bool affine = a0 & 0x100;
            if (!affine && (a0 & 0x200)) continue;
            const int shape = a0 >> 14, objMode = (a0 >> 10) & 3;
            if (shape == 3 || (objMode == 3 && (a2 >> 12) == 0)) continue;
            const int w = dims[shape][a1 >> 14][0], h = dims[shape][a1 >> 14][1];
            const int bw = affine && (a0 & 0x200) ? w * 2 : w, bh = affine && (a0 & 0x200) ? h * 2 : h;
            const int row = (y - (a0 & 0xFF)) & 0xFF;
            if (row >= bh) continue;
            int sx = a1 & 0x1FF; if (sx >= 256) sx -= 512;
            const bool c256 = a0 & 0x2000;
            const int prio = (a2 >> 10) & 3;
            s32 pa = 256, pb = 0, pc = 0, pd = 256;
            if (affine) {
                const u8* m = table + ((a1 >> 9) & 31) * 32;
                pa = s16(le16(m + 6)); pb = s16(le16(m + 14)); pc = s16(le16(m + 22)); pd = s16(le16(m + 30));
            }
            for (int i = 0; i < bw; i++) {
                const int x = sx + i;
                if (x < 0 || x >= 256 || (objMode != 2 && prio >= objPrio[x])) continue;
                int tx, ty;
                if (affine) {
                    const int dx = i - bw / 2, dy = row - bh / 2;
                    tx = ((pa * dx + pb * dy) >> 8) + w / 2;
                    ty = ((pc * dx + pd * dy) >> 8) + h / 2;
                    if (tx < 0 || tx >= w || ty < 0 || ty >= h) continue;
                } else {
                    tx = (a1 & 0x1000) ? w - 1 - i : i;
                    ty = (a1 & 0x2000) ? h - 1 - row : row;
                }
                const u32 name = a2 & 0x3FF;
                if (objMode == 3) {                            // direct colour bitmap sprite
                    u32 at;
                    if (dispcnt & 0x40) at = name * (128u << ((dispcnt >> 22) & 1)) + (ty * w + tx) * 2;
                    else {
                        u32 mask = (dispcnt & 0x20) ? 0x1F : 0x0F;
                        at = (name & mask) * 0x10 + (name & ~mask) * 0x80 + ty * (mask + 1) * 16 + tx * 2;
                    }
                    u16 c = v16(objBase + at);
                    if (!(c & 0x8000)) continue;
                    obj[x] = c & 0x7FFF; objPrio[x] = u8(prio); objAlpha[x] = u8((a2 >> 12) + 2);
                    continue;
                }
                u32 addr;
                const u32 tileBytes = c256 ? 64 : 32;
                if (dispcnt & 0x10) {                          // 1D mapping
                    addr = name * (32u << ((dispcnt >> 20) & 3)) + ((ty / 8) * (w / 8) + tx / 8) * tileBytes;
                } else {
                    addr = name * 32 + (ty / 8) * 1024 + (tx / 8) * tileBytes;
                }
                addr += objBase + (ty & 7) * (c256 ? 8 : 4) + (c256 ? (tx & 7) : (tx & 7) / 2);
                u8 idx = v8(addr);
                if (!c256) idx = (tx & 1) ? idx >> 4 : idx & 15;
                if (!idx) continue;
                if (objMode == 2) { objWin[x] = true; continue; }
                const u8* pl = objPal + (c256 ? idx : (a2 >> 12) * 16 + idx) * 2;
                if (c256 && (dispcnt & (1u << 31))) {
                    if (u8* ep = extPal(eng, true, ((a2 >> 12) * 256 + idx) * 2)) pl = ep;
                }
                obj[x] = le16(pl) & 0x7FFF;
                objPrio[x] = u8(prio);
                objAlpha[x] = objMode == 1;
            }
        }
    }

    int bgPrio[4];
    for (int bg = 0; bg < 4; bg++) bgPrio[bg] = reg16(0, rb + 8 + bg * 2) & 3;
    const u16 backdrop = le16(bgPal) & 0x7FFF;
    const u16 bldcnt = reg16(0, rb + 0x50), bldalpha = reg16(0, rb + 0x52);
    const int eva = std::min(bldalpha & 31, 16), evb = std::min((bldalpha >> 8) & 31, 16);
    const int evy = std::min(reg16(0, rb + 0x54) & 31, 16);
    const bool anyWin = dispcnt & 0xE000;
    bool inWinY[2];
    for (int i = 0; i < 2; i++) {
        const int y1 = io[0][rb + 0x45 + i * 2], y2 = io[0][rb + 0x44 + i * 2];
        inWinY[i] = y1 <= y2 ? y >= y1 && y < y2 : y >= y1 || y < y2;
    }
    auto mix = [](u16 a, u16 b, int wa, int wb) {
        u16 out = 0;
        for (int sh = 0; sh < 15; sh += 5)
            out |= u16(std::min(31, (((a >> sh) & 31) * wa + ((b >> sh) & 31) * wb) / 16) << sh);
        return out;
    };
    for (int x = 0; x < 256; x++) {
        u8 enable = 0x3F;                    // bits: BG0-3, OBJ, colour effects
        if (anyWin) {
            enable = io[0][rb + 0x4A];       // outside every window
            if ((dispcnt & 0x8000) && objWin[x]) enable = io[0][rb + 0x4B];
            for (int i = 1; i >= 0; i--) {
                if (!(dispcnt & (0x2000u << i)) || !inWinY[i]) continue;
                const int x1 = io[0][rb + 0x41 + i * 2], x2 = io[0][rb + 0x40 + i * 2];
                if (x1 <= x2 ? x >= x1 && x < x2 : x >= x1 || x < x2) enable = io[0][rb + 0x48 + i];
            }
        }
        // Find the two front-most layers. 4 = sprites, 5 = backdrop.
        u16 col[2] = {backdrop, backdrop};
        int who[2] = {5, 5}, found = 0;
        for (int prio = 0; prio < 4 && found < 2; prio++) {
            if ((enable & 0x10) && obj[x] != TRANSPARENT && objPrio[x] == prio) { col[found] = obj[x]; who[found++] = 4; }
            for (int bg = 0; bg < 4 && found < 2; bg++)
                if ((enable & (1 << bg)) && bgPrio[bg] == prio && layer[bg][x] != TRANSPARENT) { col[found] = layer[bg][x]; who[found++] = bg; }
        }
        u16 c = col[0];
        const bool second = bldcnt & (0x100 << who[1]);
        const int mode2d = (bldcnt >> 6) & 3;
        if (who[0] == 4 && objAlpha[x] && second) {
            const int a = objAlpha[x] == 1 ? eva : objAlpha[x] - 1;
            c = mix(c, col[1], a, objAlpha[x] == 1 ? evb : 16 - a);
        } else if ((enable & 0x20) && (bldcnt & (1 << who[0]))) {
            if (mode2d == 1 && second) c = mix(c, col[1], eva, evb);
            else if (mode2d == 2) c = u16(c + mix(u16(~c), 0, evy, 0));
            else if (mode2d == 3) c = u16(c - mix(c, 0, evy, 0));
        }
        out[x] = rgb(c, bright);
    }
}

void Nds::renderLine(int y) {
    const bool aOnTop = reg16(0, 0x304) & 0x8000;
    renderEngine(0, y, &fb[aOnTop ? 0 : 1][y * 256]);
    renderEngine(1, y, &fb[aOnTop ? 1 : 0][y * 256]);
}
