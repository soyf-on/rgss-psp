# rgss-psp

An RGSS3 (RPG Maker VX Ace) runtime for the Sony PSP, built on
[mruby](https://github.com/mruby/mruby) and the PSP's GU graphics library.
The first target game is **Black Souls**.

> **Status: early groundwork.** Ruby runs on the PSP; no RGSS classes yet.
> It does not run any game yet.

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

## Building

```sh
git clone --recursive https://github.com/soyf-on/rgss-psp
cd rgss-psp
./build.sh
```

This produces `build/psp/EBOOT.PBP`. Copy it to `PSP/GAME/rgss-psp/` on the
memory stick, or open it directly in PPSSPP.

## Layout

| Path | What |
|---|---|
| `src/` | C side: GU rendering, input, mruby bindings |
| `ruby/` | Ruby side, precompiled to bytecode at build time |
| `build_config/psp.rb` | mruby cross-build config |
| `vendor/mruby` | mruby (submodule) |

## Roadmap

1. ~~Toolchain + mruby on PSP~~
2. RGSS3 classes: `Bitmap`, `Sprite`, `Viewport`, `Window`, `Tilemap`, `Plane`
3. `Input`, `Audio`, `Graphics`, `RPG::*` data + `Marshal` loading
4. PC converter (assets downsized/re-encoded for PSP memory)
5. Fitting a 544×416 game on a 480×272 screen
6. Black Souls title screen → gameplay

## License

MIT. Black Souls and RPG Maker belong to their respective owners; this project
is not affiliated with either.
