// BananaDS front end: SDL2 window, input, and a headless mode for testing.
#include "nds.h"
#include <SDL.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

static bool savePpm(const Nds& nds, const std::string& path) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H * 2);
    for (int s = 0; s < 2; s++)
        for (u32 p : nds.fb[s]) {
            u8 c[3] = {u8(p >> 16), u8(p >> 8), u8(p)};
            fwrite(c, 1, 3, f);
        }
    return fclose(f) == 0;
}

static void usage() {
    puts("BananaDS - a small Nintendo DS emulator\n"
         "usage: bananads [options] game.nds\n"
         "  --scale N          window scale (default 2)\n"
         "  --frames N         run N frames without a window, then exit\n"
         "  --screenshot FILE  with --frames, save both screens as PPM\n"
         "  --keys MASK        with --frames, hold these keys (hex)\n"
         "  --touch X,Y        with --frames, hold the stylus at X,Y\n"
         "  --script F:M,...   with --frames, from frame F hold key mask M (hex)\n"
         "  --save-size N      save chip bytes for a new save: 512, 8192, 65536 (default),\n"
         "                     262144, 524288, 1048576 or 8388608 (saved as game.sav)\n"
         "  --trace            with --frames, print final CPU state\n\n"
         "keys: arrows=d-pad  X=A  Z=B  S=X  A=Y  Q=L  W=R  Enter=Start  RShift=Select\n"
         "      mouse on bottom screen=stylus  Tab=fast forward  P=pause  F5=reset\n"
         "      F12=screenshot  Esc=quit");
}

int main(int argc, char** argv) {
    std::string romPath, shot;
    int scale = 2, frames = 0, tx = 0, ty = 0;
    std::string script;
    size_t saveSize = 65536;
    u32 heldKeys = 0; bool heldTouch = false, trace = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> const char* { if (++i >= argc) { usage(); exit(2); } return argv[i]; };
        if (a == "--scale") scale = atoi(next());
        else if (a == "--frames") frames = atoi(next());
        else if (a == "--screenshot") shot = next();
        else if (a == "--keys") heldKeys = u32(strtoul(next(), nullptr, 16));
        else if (a == "--touch") heldTouch = sscanf(next(), "%d,%d", &tx, &ty) == 2;
        else if (a == "--script") script = next();
        else if (a == "--save-size") saveSize = strtoul(next(), nullptr, 10);
        else if (a == "--trace") trace = true;
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else romPath = a;
    }
    if (romPath.empty()) { usage(); return 2; }
    if (scale < 1 || scale > 8) scale = 2;

    auto nds = std::make_unique<Nds>();
    std::string err;
    if (!nds->loadRom(romPath, err)) { fprintf(stderr, "bananads: %s\n", err.c_str()); return 1; }

    if (saveSize != 512 && saveSize != 8192 && saveSize != 65536 && saveSize != 262144 &&
        saveSize != 524288 && saveSize != 1048576 && saveSize != 8388608) {
        fprintf(stderr, "bananads: unsupported --save-size\n"); return 2;
    }
    const size_t dot = romPath.find_last_of('.'), slash = romPath.find_last_of('/');
    const bool hasExt = dot != std::string::npos && (slash == std::string::npos || dot > slash);
    nds->openSave((hasExt ? romPath.substr(0, dot) : romPath) + ".sav", saveSize);

    if (frames > 0) {
        const char* p = script.c_str();
        for (int i = 0; i < frames; i++) {
            int at = 0, used = 0; unsigned mask = 0;
            while (sscanf(p, "%d:%x%n", &at, &mask, &used) == 2 && at <= i) {
                heldKeys = mask; p += used; if (*p == ',') p++;
            }
            nds->setInput(heldKeys, heldTouch, tx, ty);
            nds->runFrame();
        }
        if (trace)
            printf("arm9 pc=%08x cpsr=%08x halted=%d\narm7 pc=%08x cpsr=%08x halted=%d\n",
                   nds->arm9.r[15], nds->arm9.cpsr, nds->arm9.halted,
                   nds->arm7.r[15], nds->arm7.cpsr, nds->arm7.halted);
        if (!nds->flushSave()) fprintf(stderr, "bananads: could not write save file\n");
        if (!shot.empty() && !savePpm(*nds, shot)) { fprintf(stderr, "cannot write %s\n", shot.c_str()); return 1; }
        return 0;
    }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "bananads: SDL: %s\n", SDL_GetError());
        return 1;
    }
    std::string caption = "BananaDS - " + nds->title;
    SDL_Window* win = SDL_CreateWindow(caption.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       SCREEN_W * scale, SCREEN_H * 2 * scale, SDL_WINDOW_RESIZABLE);
    SDL_Renderer* ren = win ? SDL_CreateRenderer(win, -1, 0) : nullptr;
    SDL_Texture* tex = ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                               SCREEN_W, SCREEN_H * 2) : nullptr;
    if (!tex) { fprintf(stderr, "bananads: SDL: %s\n", SDL_GetError()); SDL_Quit(); return 1; }
    SDL_RenderSetLogicalSize(ren, SCREEN_W, SCREEN_H * 2);
    SDL_GameController* pad = nullptr;

    const struct { SDL_Scancode sc; SDL_GameControllerButton btn; u32 key; } map[] = {
        {SDL_SCANCODE_X, SDL_CONTROLLER_BUTTON_B, KEY_A}, {SDL_SCANCODE_Z, SDL_CONTROLLER_BUTTON_A, KEY_B},
        {SDL_SCANCODE_S, SDL_CONTROLLER_BUTTON_Y, KEY_X}, {SDL_SCANCODE_A, SDL_CONTROLLER_BUTTON_X, KEY_Y},
        {SDL_SCANCODE_Q, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, KEY_L},
        {SDL_SCANCODE_W, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, KEY_R},
        {SDL_SCANCODE_RETURN, SDL_CONTROLLER_BUTTON_START, KEY_START},
        {SDL_SCANCODE_RSHIFT, SDL_CONTROLLER_BUTTON_BACK, KEY_SELECT},
        {SDL_SCANCODE_UP, SDL_CONTROLLER_BUTTON_DPAD_UP, KEY_UP},
        {SDL_SCANCODE_DOWN, SDL_CONTROLLER_BUTTON_DPAD_DOWN, KEY_DOWN},
        {SDL_SCANCODE_LEFT, SDL_CONTROLLER_BUTTON_DPAD_LEFT, KEY_LEFT},
        {SDL_SCANCODE_RIGHT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT, KEY_RIGHT}};

    bool running = true, paused = false;
    const double frameMs = 1000.0 / 59.8261;
    double due = SDL_GetTicks();
    u32 lastFlush = SDL_GetTicks();
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = false;
            else if (e.type == SDL_CONTROLLERDEVICEADDED && !pad) pad = SDL_GameControllerOpen(e.cdevice.which);
            else if (e.type == SDL_CONTROLLERDEVICEREMOVED && pad &&
                     e.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad))) {
                SDL_GameControllerClose(pad); pad = nullptr;
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                switch (e.key.keysym.sym) {
                case SDLK_ESCAPE: running = false; break;
                case SDLK_p: paused = !paused; break;
                case SDLK_F5: nds->reset(); break;
                case SDLK_F12:
                    if (savePpm(*nds, "bananads-screenshot.ppm")) puts("saved bananads-screenshot.ppm");
                    break;
                }
            }
        }
        const u8* kb = SDL_GetKeyboardState(nullptr);
        u32 keys = 0;
        for (auto& m : map)
            if (kb[m.sc] || (pad && SDL_GameControllerGetButton(pad, m.btn))) keys |= m.key;
        int wx, wy;
        bool down = SDL_GetMouseState(&wx, &wy) & SDL_BUTTON(SDL_BUTTON_LEFT);
        float lx, ly;
        SDL_RenderWindowToLogical(ren, wx, wy, &lx, &ly);
        bool touching = down && lx >= 0 && lx < SCREEN_W && ly >= SCREEN_H && ly < SCREEN_H * 2;
        nds->setInput(keys, touching, int(lx), int(ly) - SCREEN_H);

        bool fast = kb[SDL_SCANCODE_TAB];
        if (!paused) for (int i = 0; i < (fast ? 4 : 1); i++) nds->runFrame();

        if (SDL_GetTicks() - lastFlush > 2000) { nds->flushSave(); lastFlush = SDL_GetTicks(); }

        SDL_UpdateTexture(tex, nullptr, nds->fb, SCREEN_W * 4);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, nullptr, nullptr);
        SDL_RenderPresent(ren);

        due += frameMs;
        double now = SDL_GetTicks();
        if (now < due) SDL_Delay(u32(due - now));
        else if (now - due > 100) due = now;
    }
    if (!nds->flushSave()) fprintf(stderr, "bananads: could not write save file\n");
    if (pad) SDL_GameControllerClose(pad);
    SDL_DestroyTexture(tex); SDL_DestroyRenderer(ren); SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
