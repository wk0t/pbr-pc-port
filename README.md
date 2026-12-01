# Pokémon Battle Revolution — native PC port (static recompilation)

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

A native Windows port of **Pokémon Battle Revolution** (Wii, European release RPBP01) built by **static recompilation**: the game's PowerPC program (`main.dol`) is translated to C on *your* machine and compiled against a native runtime that replaces the Wii SDK (threads and scheduling, GX graphics on OpenGL 3.3, AX audio, Wii Remote input, NAND saves, system settings). No emulator is involved.

> **No game content is included in this repository.** You need your own copy of the game (a disc image you dumped yourself). The launcher extracts it, generates the C code and builds the executable locally. Never redistribute the generated code, the executables or anything extracted from the disc.

## Features

- Full game: title, Pokétopia menus, Battle Passes, Colosseums, single & 2v2 double battles, saving and loading (real save files, Dolphin-compatible layout).
- Rendering: internal resolution 1x–8x, anisotropic filtering, FXAA 3.11 edge antialiasing, AMD FSR 1 and NVIDIA Image Scaling (NIS) upscaling with sharpness control, native 16:9 widescreen mode, VSync-locked 60 Hz pacing (with automatic fallback), keep-aspect / stretch / integer scaling, borderless fullscreen.
- Performance: dedicated GPU thread, persistent shader cache (no compile stutter after the first time an effect is seen), optional profile-guided optimisation (PGO) build, high-priority option.
- Wii system settings: console language (saves are only accepted in the language they were created with), sound mode (mono / stereo / surround), console date and time (PC clock or a fixed date).
- Input: mouse as the Wii Remote pointer (Poké Ball cursor), keyboard, up to four Windows gamepads (XInput + DirectInput fallback, remappable via `pbr-padmap.cfg` and the launcher's Gamepad tab).
- PC-to-PC Wi-Fi battles over UDP (`--net`, `--net-port`, `--net-peer IP[:PORT]` or launcher **Advanced → PC-to-PC Network**): replaces the shut-down Nintendo WFC servers with direct LAN broadcast, localhost multi-instance (`27900–27907`), and direct unicast peer connections.
- Gen 4 Nintendo DS save importer (`--ds-save path.sav` or launcher **Saves → Nintendo DS Import**): import Pokémon directly from your own 512 KB `.sav`/`.dsv` save (Diamond, Pearl, Platinum, HeartGold, SoulSilver) through the game's authentic **Storage → Copy Pokémon** menu.
- In-game settings menu (F1) with live changes, shared with the launcher (`pbr-settings.cfg`).
- Image settings: brightness, contrast, saturation, gamma and sharp (nearest) scaling.
- Mods: replacement textures named like Dolphin texture packs (`mods/textures/`), and texture extraction to build your own pack.
- Launcher (native Windows GUI `PBR-Launcher.exe` in the release, Unicode path safe, no Python needed): picks your disc image (ISO, RVZ, WIA, GCZ, WBFS or an already extracted folder), prepares everything, then plays.

Not available: official Nintendo Wi-Fi Connection servers (shut down; replaced by direct PC-to-PC UDP), live wireless DS Battle Mode (requires DS wireless hardware), frame interpolation above 60 fps. See `docs/STATUS.md`.

## Requirements

- Windows 10/11 x64, a GPU with OpenGL 3.3 (a dedicated GPU is recommended).
- Python is **not** needed with the release package (`PBR-Launcher.exe`). To run the launcher from source: Python 3.10+ **from python.org** (includes Tcl/Tk).
- MinGW-w64 GCC 13+ (x86-64). The launcher can install WinLibs through `winget`, or detects `C:\mingw64`, `C:\msys64\ucrt64`, `C:\w64devkit` or `PATH`.
- Your own *Pokémon Battle Revolution* disc image, European version **RPBP01, revision 0**.
- `symbols.txt` from the upstream decompilation project ([pbr-ret/pbr-decomp](https://github.com/pbr-ret/pbr-decomp), `config/RPBP01/symbols.txt`): downloaded automatically by the launcher (hash checked). Only function names and addresses are used.

The launcher and the in-game menu are currently in French; the steps below give the French labels in brackets.

## Quick start

**Release package (recommended):** download `pbr-pc-port-<version>-Windows-x64.zip` from the [Releases](https://github.com/wk0t/pbr-pc-port/releases) page, extract it anywhere (for example `C:\Games\pbr-pc-port`), then double-click **`PBR-Launcher.exe`** (or `Lancer.bat`). Keep the exe next to `python313.dll`, `runtime\` (embedded Python: `DLLs\`, `Lib\`, Tcl/Tk), `recomp\` and `launcher\` folders: the game code is generated and compiled on your PC from your own disc, so the package contains the recompiler and runtime sources, never the game.

**With [RecompLauncher](https://github.com/elripalda/RecompLauncher):** the release carries a `recomplauncher.json`. Pick your disc on the setup screen; the launcher runs `PBR-Launcher.exe --prepare` (extraction, C generation and compilation, with progress) and Play runs `PBR-Launcher.exe --play`. The settings (resolution, upscaling, widescreen, picture, sound, console language) show on the game's page, saves are backed up, and a new release is rebuilt automatically. A `.iso` needs your Wii common key in `launcher\common-key.txt`, and `.rvz`/`.wia`/`.gcz` need DolphinTool; an extracted folder needs neither.

**From source:**

```powershell
python launcher\pbr_launcher.pyw
```

1. **Game** tab [Jeu]: choose your disc image or extracted folder, click **Prepare the game** [Préparer le jeu] (extraction, symbols, C generation, compilation: about 10 minutes the first time; finished steps are skipped).
2. Adjust the **Graphics** [Graphismes], **Sound** [Son], **Wii console** [Console Wii], **Controls** [Commandes] and **Advanced** [Avancé] tabs.
3. Click **PLAY** [JOUER].

The launcher and the game window use the icon in `launcher/assets/` (`pbr.ico`, `icon96.png`). To use your own image, replace `launcher/assets/icon.png` and run `python launcher/make_icon.py`.

Command line: `python launcher\pbr_launcher.pyw --status | --prepare IMAGE | --play | --print-cmd`.

Manual build without the launcher: see [`recomp/BUILDING.md`](recomp/BUILDING.md).

## Controls

| Action | Mouse / keyboard | Gamepad (XInput) |
| --- | --- | --- |
| Pointer | mouse | right stick |
| A | left click, Enter, Space | A |
| B | right / middle click, Backspace, X | B |
| D-pad | arrows, ZQSD / WASD, mouse wheel (up/down) | left stick, D-pad |
| + / − | + / − (or P / M) | Start / Back |
| 1 / 2 | 1 / 2 | X / Y |
| HOME | Esc, Tab | Guide |
| Settings menu | F1 | Back + Start |
| Fullscreen | F11, Alt+Enter | — |

## Settings (`pbr-settings.cfg`)

Shared by the launcher and the in-game menu. Main keys: `scale` (1–8), `aniso` (0/2/4/8/16), `aa` (0 off, 1 FXAA, 2 strong), `upscale` (0 bilinear, 1 FSR 1, 2 NIS), `sharp` (0 strongest – 4 weakest), `widescreen`, `aspect` (0 keep, 1 stretch, 2 integer), `vsync`, `limit60`, `fullscreen`, `fps`, `volume`, `mute`, `reverb`, `language` (1 English, 2 German, 3 French, 4 Spanish, 5 Italian, 6 Dutch), `soundmode` (0 mono, 1 stereo, 2 surround), `clock` (0 = PC clock, or `YYYYMMDDHHMM`), `oscursor`, `priority`, `bgpause`, `bright` / `contrast` / `gamma` (50–150/150/200 %, 100 = original), `satur` (0–200 %), `pixfilter` (1 = sharp scaling).

Executable options override them for one run: `--scale N`, `--aniso N`, `--upscale N`, `--sharp N`, `--wide`, `--fullscreen`, `--window W H`, `--lang N`, `--soundmode N`, `--clock YYYYMMDDHHMM`, `--uncapped`, `--mute`, `--net`, `--net-port PORT`, `--net-peer IP[:PORT]`, `--ds-save FILE.sav`.

## Saves

Saves live in `build/recomp/nand/` (the game's NAND home: `GeniusPbr/PbrSaveData` and `banner.bin`), the same files as a Dolphin or Wii save of the European version. Copy a Dolphin save from `Wii/title/00010000/52504250/data/` into `build/recomp/nand/` to use it, and set the console language to the language the save was created in.

## Save management

The launcher's **Saves** tab [Sauvegardes] copies your save to a dated zip, restores a copy, or imports a Dolphin save folder; a dated copy is always made before anything is replaced (`build/recomp/save-backups/`).

## Troubleshooting

The game log is `launcher/pbr-recomp.log` (previous runs: `pbr-recomp.1.log`, `pbr-recomp.2.log`). A watchdog writes the state of every game thread to it if the game stops reading input for 5 seconds while not paused. With "pause when the window is inactive" enabled, the game shows a pause message instead of freezing silently.

## Testing

- Launcher: `python -m unittest launcher.test_core launcher.test_wiidisc`
- Deterministic regression (requires your disc and the local reference thumbnails, which are not published): `python recomp/tools/regress.py` and `--wide`.

## Documentation

- [`docs/GUIDE.md`](docs/GUIDE.md): complete player guide (every option, controls, saves, mods, troubleshooting); French: [`docs/GUIDE-FR.md`](docs/GUIDE-FR.md).
- [`docs/TECHNICAL.md`](docs/TECHNICAL.md): architecture, renderer, timing, debugging switches, roadmap.
- [`docs/STATUS.md`](docs/STATUS.md): what works, known issues, what is not available.

## How it works

See [`docs/TECHNICAL.md`](docs/TECHNICAL.md) for the architecture (recompiler, runtime, GX renderer, timing, debugging switches).

## Legal

This project contains no Nintendo / Game Freak / The Pokémon Company code or data. *Pokémon* and *Pokémon Battle Revolution* are trademarks of their respective owners. The recompiler and runtime only work with a disc image you own; the generated C code and binaries are derivative of that disc and must stay on your machine. Third-party code: see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
