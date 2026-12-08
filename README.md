# THAW-Recompiled

Unofficial native Windows port of Tony Hawk's American Wasteland (Xbox 360) by static
recompilation, built on the ReXGlue SDK 0.13.1.

**No game files are included.** You need your own copy of the Xbox 360 game. This repository holds
only the port's own code: the host program, its hooks and its settings menu. The recompiled game
code is generated on your machine from your copy and is never committed.

This project is not affiliated with or endorsed by Activision or Neversoft.

## What the port adds

- A settings menu (F1, or Back + Start on a controller): fullscreen, aspect ratio, presets,
  render resolution, anti-aliasing, texture filtering, VSync, frame limit, audio and controller
  options. Settings are saved to `thaw.toml` next to the executable.
- Widescreen 16:10 with a corrected HUD, as well as the original 16:9 and stretch.
- Optional skipping of the intro videos.
- Idle game threads wait instead of spinning, which cuts CPU use to about a quarter.
- A fix for save and load failing after the first storage operation.
- A performance log, hitch records and crash or freeze dumps under `logs`.

## Requirements

- Windows 10 or 11, x64, with a Direct3D 12 graphics card.
- Visual Studio 2022 Build Tools (C++), LLVM/Clang, CMake and Ninja.
- The ReXGlue SDK 0.13.1 for `win-amd64`, unpacked to `tools/rexglue/win-amd64`.
- Python 3 for the helper scripts.

## Building

1. Extract your disc image into `game`, so that `game/default.xex` exists:

   ```
   python tools/xiso.py extract <your-image.iso> game
   ```

2. Generate the recompiled code from your copy of the game:

   ```
   tools\rexglue\win-amd64\bin\rexglue.exe codegen thaw_manifest.toml
   ```

3. Build:

   ```
   tools\build.bat Release
   ```

4. Play:

   ```
   run.bat
   ```

## Layout

| Path | Contents |
|---|---|
| `src/main.cpp` | The app: registers settings and starts the port's parts. |
| `src/thaw_hooks.cpp` | Replacements for individual game functions. |
| `src/thaw_menu.*` | The settings menu. |
| `src/thaw_aspect.*` | Aspect ratio and HUD scaling. |
| `src/thaw_perf.*` | Performance log, hitch records and dumps. |
| `src/thaw_settings.*` | The port's own settings. |
| `src/thaw_debug.*` | Development aids, off unless their environment variables are set. |
| `tools/` | Build script and helpers for testing and analysis. |

## Status

Boots, plays the menus and Story Mode with correct rendering. Tested on one machine. The save fix
has not had a full play test yet. Known limits: frame rate depends heavily on the render
resolution, and occasional hitches remain.

## Licence

The port's own code in this repository is under the MIT License, see `LICENSE`. That licence does
not cover the game, its files or the code generated from them, none of which are included, nor the
ReXGlue SDK, which has its own licence.
