# BananaDS

A small Nintendo DS emulator for Linux, with its own CPU core written from scratch in C++17.
**Early version: it runs simple homebrew and test ROMs. No commercial game has been tried on it.**

## Run it

    sudo apt install g++ make libsdl2-dev      # Fedora: gcc-c++ make SDL2-devel
    make
    ./bananads demo/banana.nds

The package also has a prebuilt `bananads-linux-x86_64` (built on Ubuntu 24.04, needs SDL2).

| DS | Keyboard | | DS | Keyboard |
|---|---|---|---|---|
| D-pad | Arrows | | L / R | Q / W |
| A / B | X / Z | | Start / Select | Enter / Right Shift |
| X / Y | S / A | | Stylus | Mouse on bottom screen |

Tab fast forward, P pause, F5 reset, F12 screenshot, Esc quit. Game controllers work too.
`./bananads --help` lists the headless options (run N frames, script input, save a screenshot).

## What works

- ARM9 (ARMv5TE) and ARM7 (ARMv4T) interpreters, ARM and Thumb
- Memory map, TCMs, shared WRAM, VRAM banking, interrupts, timers, DMA
- IPC between the CPUs, hardware divide and square root, buttons, touchscreen, cartridge reads
- Save files (`game.sav`; EEPROM and flash), generated firmware settings, real-time clock
- Built-in replacement BIOS (no dumps needed): interrupt dispatch and the common SWI calls
- 2D video: text, affine and bitmap backgrounds, normal, affine and bitmap sprites,
  extended palettes, windows, blending, master brightness

## What doesn't (yet)

- **3D graphics** and **sound**: not implemented at all
- Wi-Fi, microphone, mosaic
- Save type detection: the default is 64 KB EEPROM; use `--save-size` if a game can't save
- Encrypted or DSi-only software
- Cycle accuracy: timing is approximate

## Testing

`make test` boots the demo ROM's self-test and, if Python's `unicorn` is installed, compares
26,000 random instructions against it (ARM946 model, so this checks ARMv5 behaviour).

The core also passed all 23 pass/fail tests in
[rockwrestler](https://github.com/RockPolish/rockwrestler), a third-party DS test ROM (not bundled).

## Layout

    src/cpu.*     the CPU core
    src/nds.*     memory, I/O, BIOS calls, timing
    src/video.cpp 2D renderer
    src/main.cpp  SDL2 front end
    demo/         demo ROM source (rebuild with demo/build.sh, needs arm-none-eabi-gcc)
