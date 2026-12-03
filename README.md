# rgss-psp

An RGSS3 (RPG Maker VX Ace) runtime for the Sony PSP, built on
[mruby](https://github.com/mruby/mruby) and the PSP's GU graphics library.
The first target game is **Black Souls**.

> **Status: boots to the title screen.** A real VX Ace game's scripts load and
> run up to its title screen on the desktop build. Maps, audio and more are
> still missing.

## No game files here

This repository contains **only original engine code**. It includes no game
assets, game scripts, or RPG Maker RTP/default scripts, and it never will.
To play, you need your **own legally bought copy** of the game; a converter
(planned) will turn it into a PSP-ready folder on your PC.

## Requirements

- A PSP running custom firmware (tested target: PSP-3000), or the
  [PPSSPP](https://www.ppsspp.org/) emulator
- [pspdev](https://github.com/pspdev/pspdev) toolchain (set `PSPDEV`, default `~/pspdev`)
- Ruby + rake on the host (to build mruby)
- For the desktop build: SDL2 and CMake

## Building

```sh
git clone --recursive https://github.com/soyf-on/rgss-psp
cd rgss-psp
./build.sh
```

This produces:

- `build/psp/EBOOT.PBP`: copy it to `PSP/GAME/rgss-psp/` on the memory
  stick, or open it in PPSSPP.
- `build/desktop/rgss_psp`: the same engine as a PC window (480×272 shown
  scaled), for fast testing. Keys: arrows = d-pad, Z = ○ (confirm), X = ✕ (cancel), A = □,
  S = △, Q/W = L/R, Enter = Start, Backspace = Select, Esc = quit.

`./build.sh psp` or `./build.sh desktop` builds just one.

Running a game: put the engine next to a VX Ace game's files (loose
`Data/`, `Graphics/`, `Fonts/`, ...); on desktop you can also pass the game
folder as an argument. Without a game it shows a test scene.

Developer options: a `rgss_dev.rb` in the game folder (or, on desktop,
`RGSS_RUN=/path/to/script.rb`) runs that script instead. `tools/shot.py`
renders off-screen and saves a frame as PNG.

## Layout

| Path | What |
|---|---|
| `src/platform.h` | The hardware interface the engine uses |
| `src/platform_psp.c` / `platform_sdl.c` | PSP (GU) and desktop (SDL2) implementations |
| `src/main.c` | Startup: mruby setup, runs the Ruby side |
| `src/rgss/` | The RGSS classes, in C |
| `ruby/` | Ruby side: printing, MRI compatibility, test scene (precompiled to bytecode) |
| `testgame/` | Test data: our own generated images (`tools/make_test_assets.py`) and the DejaVu Sans font (free license, see `testgame/Fonts/`) |
| `tests/` | Checks run against real Ruby, e.g. `marshal_check.rb` (see its header) |
| `tools/` | Dev helpers (`shot.py` screenshots the desktop build, `ppsspp.sh` runs the EBOOT in PPSSPP and prints its log) |
| `build_config/psp.rb` | mruby cross-build config |
| `vendor/mruby` | mruby (submodule) |

## Roadmap

1. ~~Toolchain + mruby on PSP~~, ~~desktop build~~
2. RGSS3 classes: ~~`Bitmap`~~, ~~`Sprite`~~ (basic), ~~`Viewport`~~, ~~`Window`~~, ~~text~~, `Tilemap`, `Plane`, `Table`
3. ~~`Input`~~, `Audio`, ~~`Graphics`~~ (basic), ~~`Marshal`~~, ~~`Table`~~, ~~`File`/`Dir` (minimal)~~, ~~`RPG::*` classes~~, ~~script loading~~
4. PC converter (assets downsized/re-encoded for PSP memory)
5. Fitting a 544×416 game on a 480×272 screen
6. Black Souls title screen → gameplay

## License

MIT. Black Souls and RPG Maker belong to their respective owners; this project
is not affiliated with either.
