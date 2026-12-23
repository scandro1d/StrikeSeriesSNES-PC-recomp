# Strike Series SNES Collection

<a href="https://recomplauncher.com/game/strikeseriessnes-pc-recomp"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

An unofficial PC port of the three SNES Strike games, made by static recompilation from your own ROM dumps:

- Desert Strike: Return to the Gulf (1992)
- Jungle Strike (1995)
- Urban Strike (1995)

Each game's 65816 code is translated into C by `tools/recomp.py`. Anything the recompiler could not reach runs in a built-in interpreter, and is logged so the next build recompiles it too. Sound (the SPC700 and S-DSP) and graphics (the PPU, all modes including Mode 7) are emulated. No ROM data is included or distributed.

## Screenshots

The launcher:

![Launcher](docs/screenshots/launcher.png)

Widescreen: the games show more of the map at the sides instead of stretching the picture.

| Original 4:3 | Widescreen 16:9 |
|:---:|:---:|
| ![Urban Strike 4:3](docs/screenshots/urban_strike_4x3.png) | ![Urban Strike widescreen](docs/screenshots/urban_strike_widescreen.png) |

| Desert Strike | Jungle Strike |
|:---:|:---:|
| ![Desert Strike widescreen](docs/screenshots/desert_strike_widescreen.png) | ![Jungle Strike widescreen](docs/screenshots/jungle_strike_widescreen.png) |

The settings menu (F2 or L3+R3, in the launcher or in a game):

![Settings menu](docs/screenshots/settings.png)

## Building

Download `StrikeSeriesSNESCollection-v1.0.zip` from the Releases page and unzip it; it has everything below, including builder.exe. (From a clone of this repository, run `tools\builder\build_builder.bat` first to make builder.exe.)

1. Put your ROMs anywhere in this folder (subfolders and any file names are fine). These are the expected dumps; a 512-byte copier header is fine:
   - Desert Strike - Return to the Gulf (USA)
   - Jungle Strike (USA)
   - Urban Strike (USA)
2. Run **builder.exe**. Its window lists the ROMs it found (each one's SHA-1 is checked; **Browse...** picks one by hand) and the output folder: this folder by default, or **Browse...** to choose another. Press **Build**. The window shows the progress and the build log, and **Play** starts the collection when it is done. When you choose another folder, the builder puts `SDL2.dll`, the box art, `altcovers` and `extras` there too. The ROMs stay where they are; the collection remembers their paths.

The build needs Python 3 and Visual Studio Build Tools ("Desktop development with C++"). If a ROM is missing, that game still appears in the launcher, greyed out. Nothing from the games is in the source: the launcher's menu font and click are taken from your Desert Strike and Urban Strike ROMs during the build (`tools\make_ui.py` writes `strike_ui.bin`); without those ROMs the menus use a plain font.

`build.bat` does the same thing without the window (ROM paths from `roms.txt`, otherwise the usual file names in this folder). `tools\builder\build_builder.bat` rebuilds builder.exe. `tools\make_release.ps1` packs the release zip (no ROMs) into `release\`.

### From a launcher

The release zip also has a ready `StrikeCollection.exe` without any game's code in it, for launchers that read `recomplauncher.json`. They run its setup step, which needs nothing installed and no internet:

`StrikeCollection.exe --prepare --data=DIR --rom-ds=ROM --rom-js=ROM --rom-us=ROM` (any of the three ROMs)

It checks each ROM, runs `tools\recomp.py` with the Python in `tools\python`, compiles the result with TinyCC (`tools\tcc`) into `DIR\build`, and prints `progress <0-1> <text>` lines. `--data=DIR --game=N --rom-ds=ROM` (or `js`, `us`) then starts game N with its settings, save states, screenshots and logs in DIR. `RECOMPLAUNCHER_DATA` sets the same folder. Without these, nothing changes: `StrikeCollection.exe` shows the games as not built until you run builder.exe.

## Playing

The launcher shows the three games. Click the box art or the title, or use the arrows and Enter (or the D-pad and A), to start a game. The **Settings** button below the games opens settings that apply to all three games; that menu also has Restart and Quit. The **Covers** button switches between the original box art and the alternative covers in the `altcovers` folder (the choice is remembered).

**Extras** shows each game's box, cartridge and manual in 3D. The launcher's **Extras** button lets you pick any of the three games; in a game, Settings > Extras shows that game's. Left-drag turns the object, right-drag pans and the wheel zooms; in the manual, click the left or right page (or press Left / Right) to turn pages. Esc goes back to the menu. Press C or click **Controls** for the full list, including gamepad controls. The pictures and the model are staged in `extras\` from `box art\` by `python tools\prepare_extras.py` (needs Python 3.14+, Pillow, numpy and pypdf).

In a game, press **F2** (keyboard) or **L3+R3** (gamepad) to open the same settings. That menu also has Save/Load state, Restart game, **Back to game selection** and Quit. Settings marked `[RESTART]` take effect after a restart.

Enhancements:

- **Widescreen** (16:9 or 16:10):
  - *Extended* shows more of the map at the sides. The games only load the map for the original 256-pixel view, so the sides show map you have already flown past (or that the game has just loaded) at its true position; anything not loaded yet is black, never old or wrapped-around map. In Desert Strike and Jungle Strike the ground beside the screen is filled in ahead of time: after each frame the game's own scrolling code is run in a sandbox with the camera moved further left and right, and the map it would load is drawn in the side areas (the game itself is not affected). Beyond the edge of the playing area the sides are black. In Urban Strike, whose map window is already wider than the SNES picture (it is a conversion of the 320-pixel Genesis game), the window is moved on a little earlier on each side, so the game itself loads the ground and buildings before the wider picture reaches them. Enemies are drawn out to the screen edges, and in Jungle Strike the buildings, trees and fences beside the screen are drawn from the level's object list with their graphics straight from the ROM.
  - *Stats HUD* (Enhancements, all three games): fuel, armor, load, lives, guns, missiles and Hydras (rockets in Urban Strike) in a strip along the top while flying, so the status screen is not needed to check them.
  - *Stretch* and *Zoom* are also available.
- **4K:** render resolution up to 2160p, plus exclusive fullscreen at a chosen resolution and refresh rate.
- **60-240 Hz:** frame pacing locks to 60/120/180/240 Hz. Extra refreshes can repeat the frame, use black-frame insertion, or blend.
- **Smooth scrolling:** evens out the games' uneven per-frame scroll steps and carries the motion through the in-between refreshes on 120 Hz+ displays.
- **CRT shaders:** aperture grille, slot mask, shadow mask, scanlines, LCD and composite, with curvature, bloom and vignette.
- **Remove sprite flicker:** lifts the 32-sprites-per-line limit.
- **Remove slowdown:** gives the CPU up to 4x its time per frame.
- **Remapping:** keyboard (two keys per button) and gamepad for both players, turbo buttons, and hotkeys for save/load state, fast forward, rewind and screenshots.

Settings are saved in `strikecollection.ini`. Save states and screenshots are kept next to the exe. Each game has one save state (`ds.state`, `js.state`, `us.state`). They still load after the games are recompiled; if a new version changes what a state holds, the game says so and leaves the old file alone until you save again.

## Notes

- Jungle Strike's title screen is skipped with the Select button (the game's own handler for it); Start does nothing there.
- Developers: `StrikeCollection.exe --test --game=N --frames=N --dump=F1,F2 --press=Start@100+5 --wav --out=PREFIX` runs a game headless and writes screenshots, a log and audio. Set `STRIKE_TRACE=N` or `N-M` to trace those frames to `strike_trace.txt`.

## License

The source code is under the MIT License (see `LICENSE`). SDL2 in `third_party\SDL2` keeps its own zlib license (`COPYING.txt`). The release zip also has Python in `tools\python` (PSF license, `LICENSE.txt`) and TinyCC in `tools\tcc` (LGPL 2.1, `COPYING`, with its source `tcc-0.9.27.tar.bz2`). Desert Strike, Jungle Strike and Urban Strike belong to Electronic Arts; no game data is included, and you need your own ROMs.
