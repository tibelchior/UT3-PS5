# Unreal Tournament 3 on PS5

Unreal Tournament 3 (PC, Steam) running natively on a jailbroken PS5. The game's own executable and DLLs are statically
recompiled to C with [phys-winner/pc_decomp_ut3](https://github.com/phys-winner/pc_decomp_ut3) and run on
[mihawk-99's PS5 Vulkan stack](https://github.com/mihawk-99/PS5_Vulkan) with DXVK. No x86 emulator.

**You bring your own game files. Nothing from the game is in this repository.** The C translated from the game is
generated on your computer.

## Status

It runs on a console: menus and offline matches, with sound, at 4K, at or near 60 fps.

- About 10 s from launch to the main menu and about 8 s to load a map.
- The first time the main menu is reached, the shader cache is built. This took about 36 minutes; leave the game on the
  menu until it reaches 100% (L3+R3 shows the percentage). Later starts take seconds.
- Offline only.

## What the port changes

- **4K by default**, other resolutions in the video settings (kept between launches), 16x anisotropic filtering.
- **Pad in menus**: either stick moves the pointer, Cross or R2 clicks, Circle or Options is Escape, Square is Enter,
  the d-pad is the arrow keys, L1/R1 is Page Up/Down.
- **Performance panel** on L3+R3.
- **Start-up videos are skipped.**
- **The CD key prompt is skipped.** On Windows the Steam client supplies the key; there is no Steam client here.
- **Settings are saved** after about 10 s without changes, and when you quit from the game. Closing it with the PS button
  can lose the last changes.

## Requirements

- A PS5 with homebrew enabled that can launch titles from `/data/homebrew`, and FTP access.
- A computer with Docker (developed on an Apple silicon Mac) and plenty of disk space (the game alone is about 9 GB).
- The **Steam** version of Unreal Tournament 3. The recompiler checks the files by SHA-256.
- `msvcr80.dll` and `msvcp80.dll`, version 8.0.50727.9680 (Visual C++ 2005 redistributable).
- **The build is not yet self-contained.** It reuses the Docker image and toolchain volume of the author's other ports:
  the Prospero toolchain (`gt4ps5-build`), OpenAL Soft, SDL3, zlib and glslang as built by UT2004-PS5, and the static
  DXVK built by DiRT3-PS5, all in the same volume.

## Build

The folders are expected side by side:

```
some-folder/
  pc-source/UT3/pc_decomp_ut3/                  clone of phys-winner/pc_decomp_ut3 (commit f8d1323)
  pc-source/UT3/Unreal Tournament 3 - Steam/    your game
  ps5-ports/UT3-PS5/                            this repository
```

1. Prepare the upstream clone (once):

   ```bash
   python3 tools/prepare-upstream.py ../../pc-source/UT3/pc_decomp_ut3 --game "../../pc-source/UT3/Unreal Tournament 3 - Steam" --crt /path/to/vc80
   ```

2. Lift the game, in the upstream clone, with its `requirements.txt` installed (`python tools/lift_ut3.py`).
3. Build, in this folder:

   ```bash
   ./build.sh lib && ./build.sh glesvk && ./build.sh dxvk && ./build.sh title && ./build.sh package
   ```

Optional home screen art: `art/icon.png` (square) and `art/wallpaper.png` (16:9).

`tools/package-release.sh 1.0.0` packs the title without game files into `dist/`.

## Install

Copy `dist/PPSA99809` to `/data/homebrew/PPSA99809`. After a rebuild only `eboot.bin` needs to be copied again.

## Files in the data folder

Everything the port writes is in the title's `data/` folder; the log is `data/ut3.log`. These optional files change
its behaviour:

| File | Effect |
|---|---|
| `cmdline.txt` | first line replaces the game's arguments |
| `renderer.txt` | `dxvk` (default) or `gles` (experimental) |
| `cachebuild.txt` | `off`: do not build the shader cache on the menu |
| `verbose-log` | log everything, for tracing a problem |
| `profile` | sample the game thread and log it (may disturb the game) |

## Layout

```
build.sh          entry point
tools/            upstream preparation, source patching (build_host.py), DXVK bridge, container steps
host/             additions to the upstream host layer (pad, tweaks)
ps5/glue/         title entry point and audio
ps5/dxvk/         display, shader and pipeline caches, performance panel
ps5/glesvk, egl/  the GLES renderer
patches/          the change to the upstream host layer
```

## Licence and credits

GPL-3.0, see [LICENSE](LICENSE) and [NOTICE.md](NOTICE.md). Unreal Tournament 3 belongs to Epic Games and its partners.
