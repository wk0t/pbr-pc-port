# Pokémon Battle Revolution — native PC port (static recompilation)

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

A native Windows port of **Pokémon Battle Revolution** (Wii, European release RPBP01) built by **static recompilation**: the game's PowerPC program (`main.dol`) is translated to C on *your* machine and compiled against a native runtime that replaces the Wii SDK (threads and scheduling, GX graphics on OpenGL 3.3, AX audio, Wii Remote input, NAND saves, system settings). No emulator is involved.

> **No game content is included in this repository.** You need your own copy of the game (a disc image you dumped yourself). The launcher extracts it, generates the C code and builds the executable locally. Never redistribute the generated code, the executables or anything extracted from the disc.

## Features

- Full game: title, Pokétopia menus, Battle Passes, Colosseums, single & 2v2 double battles, saving and loading (real save files, Dolphin-compatible layout).
- Rendering & upscaling (OpenGL 3.3, cross-GPU): internal resolution 1x–8x, **hardware MSAA (2x/4x/8x)** on the 3D EFB, anisotropic filtering (2x–16x), **6 upscalers** (Bilinear, AMD FSR 1, NVIDIA NIS, AMD FidelityFX CAS, Qualcomm Snapdragon GSR v1, GLSL Temporal Super Resolution / TSR), post-AA (**FXAA 3.11 / SMAA**), depth-buffer **SSAO**, **Tone Mapping** (ACES Filmic / Reinhard HDR / Pokétopia Vivid), smart Vibrance, retro **CRT / Scanlines**, native 16:9 widescreen, keep-aspect / stretch / integer scaling, borderless fullscreen.
- **Smooth > 60 FPS unlocked presentation (90 / 120 / 144 / 165 / 240 / Monitor Hz / Unlimited)**: GPU Bidirectional Optical-Flow Frame Generation in pure OpenGL 3.3 GLSL synthesizes fluid intermediate frames between the game's 60 Hz Wii frames without speeding up battle timing or audio (automatic scene-cut fallback and static-HUD protection).
- Performance & hotkeys: dedicated GPU thread, persistent shader cache, optional PGO build, high-priority option, **F1** live settings menu (`pbr-settings.cfg`), **F2** 2× Fast-Forward, **F3** Compact / Full Telemetry HUD, **F11 / Alt+Enter** fullscreen, **F12** instant PNG screenshot (`screenshots/`).
- Wii system settings: console language (saves are only accepted in the language they were created with), sound mode (mono / stereo / surround), console date and time (PC clock or fixed date).
- Input: mouse as the Wii Remote pointer (Poké Ball cursor), keyboard, up to four Windows gamepads (XInput + DirectInput fallback, remappable via `pbr-padmap.cfg`), and **XInput controller rumble** (`WPADControlMotor`).
- PC-to-PC Wi-Fi battles over UDP (`--net`, `--net-port`, `--net-peer IP[:PORT]` or launcher **Wi-Fi LAN**): replaces the shut-down Nintendo WFC servers with direct LAN broadcast, localhost multi-instance (`27900–27907`), direct unicast peer connections, 1.5 s keepalive and clean 12 s disconnect detection.
- Gen 4 Nintendo DS save importer (`--ds-save path.sav` or launcher **Saves & DS** with live save inspector): import Pokémon directly from your own 512 KB `.sav`/`.dsv` save (Diamond, Pearl, Platinum, HeartGold, SoulSilver) through the game's authentic **Storage → Copy Pokémon** menu.
- Mods: replacement texture packs from folders (`mods/textures/`) **and `.otr` / `.o2r` / `.zip` archives** (`mods/`), managed from the launcher's **Mods & Textures** tab, plus PNG texture dumping (`mods/dump/`).
- Launcher (`PBR-Launcher.exe`, native Win32 CPython host with dynamic `python313.dll` loading, full Unicode path support, dark/light themes, FR/EN toggle, 4 one-click graphics presets, built-in log viewer): picks **any Wii disc image** (`.iso`, `.rvz`, `.wia`, `.gcz`, `.wbfs`, `.ciso` or extracted folder), downloads `nodtool` and MinGW-w64 automatically if missing, compiles the game locally, and launches it.

Not available: official Nintendo Wi-Fi Connection servers (shut down; replaced by direct PC-to-PC UDP), live wireless DS Battle Mode (requires DS wireless hardware), NVIDIA DLSS (NVIDIA's `nvngx_dlss.dll` requires D3D11/D3D12/Vulkan and cannot run directly on OpenGL 3.3; use FSR 1, NIS, CAS, SGSR, or Temporal TSR instead). See `docs/STATUS.md`.

## Requirements

- Windows 10/11 x64, a GPU with OpenGL 3.3 (a dedicated GPU is recommended).
- Python is **not** needed with the release package (`PBR-Launcher.exe`). To run the launcher from source: Python 3.10+ **from python.org** (includes Tcl/Tk).
- MinGW-w64 GCC 13+ (x86-64) and disc extractor (`nodtool` / `DolphinTool`): **downloaded automatically** by `PBR-Launcher.exe --prepare` if not already installed (SHA-256 verified), or detected automatically from `C:\mingw64`, `C:\msys64\ucrt64`, `C:\w64devkit`, `Dolphin`, or `PATH`.
- Your own *Pokémon Battle Revolution* disc image, European version **RPBP01, revision 0** (`.iso`, `.rvz`, `.wia`, `.gcz`, `.wbfs`, `.ciso`, or extracted folder).
- `symbols.txt` from the upstream decompilation project ([pbr-ret/pbr-decomp](https://github.com/pbr-ret/pbr-decomp), `config/RPBP01/symbols.txt`): downloaded automatically by the launcher (hash checked). Only function names and addresses are used.

The launcher supports French and English (toggle in the bottom-left sidebar); the in-game F1 menu is in French.

## Quick start

**Release package (recommended):** download `pbr-pc-port-<version>-Windows-x64.zip` from the [Releases](https://github.com/wk0t/pbr-pc-port/releases) page, extract it anywhere (Unicode/accented paths are fully supported), then double-click **`PBR-Launcher.exe`** (or `Lancer.bat`). Keep the exe next to `python313.dll`, `runtime\` (embedded Python: `DLLs\`, `Lib\`, Tcl/Tk), `recomp\` and `launcher\` folders: the game code is generated and compiled on your PC from your own disc, so the package contains the recompiler and runtime sources, never the game.

**With [RecompLauncher](https://github.com/elripalda/RecompLauncher):** the release carries a `recomplauncher.json` supporting all **6 of 6** RecompLauncher features (Easy Setup, Settings in the Launcher, Save Backups, Setup Step, Checks the Player's Copy via Redump RPBP01 CRC-32, and `.otr`/`.o2r` Mods). Pick your disc (`.iso`, `.rvz`, `.wia`, `.gcz`, `.wbfs`, `.ciso`, or extracted folder) on the setup screen; the launcher runs `PBR-Launcher.exe --prepare` automatically (downloading `nodtool` and MinGW-w64 if needed) and Play runs `PBR-Launcher.exe --play`.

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
| Fast-Forward 2× | F2 | — |
| Telemetry HUD | F3 | — |
| Fullscreen | F11, Alt+Enter | — |
| PNG Screenshot | F12 (`screenshots/`) | — |

## Settings (`pbr-settings.cfg`)

Shared by the launcher and the in-game menu. Main keys: `scale` (1–8), `msaa` (0/2/4/8), `aniso` (0/2/4/8/16), `aa` (0 off, 1 FXAA, 2 FXAA+, 3 SMAA), `upscale` (0 bilinear, 1 FSR 1, 2 NIS, 3 CAS, 4 SGSR, 5 TSR), `sharp` (0 strongest – 4 weakest), `ssao` (0 off, 1 subtle, 2 medium), `fpscap` (60/90/120/144/165/240, 0 monitor Hz, -1 unlimited), `framegen` (0 off, 1 optical flow, 2 HQ optical flow), `widescreen`, `aspect` (0 keep, 1 stretch, 2 integer), `vsync`, `limit60`, `fullscreen`, `fps` (0 off, 1 compact, 2 telemetry HUD), `volume`, `mute`, `reverb`, `rumble` (0/1), `language` (1 English, 2 German, 3 French, 4 Spanish, 5 Italian, 6 Dutch), `soundmode` (0 mono, 1 stereo, 2 surround), `clock` (0 = PC clock, or `YYYYMMDDHHMM`), `oscursor`, `priority`, `bgpause`, `bright` / `contrast` / `gamma` (50–150/150/200 %, 100 = original), `satur` / `vibrance` (0–200 %), `tonemap` (0 off, 1 ACES, 2 Reinhard, 3 Pokétopia Vivid), `crt` (0 off, 1 scanlines, 2 CRT), `pixfilter` (1 = sharp scaling).

Executable options override them for one run: `--scale N`, `--msaa N`, `--aniso N`, `--aa N`, `--upscale N`, `--sharp N`, `--ssao N`, `--fpscap N`, `--framegen N`, `--tonemap N`, `--vibrance N`, `--crt N`, `--no-rumble`, `--wide`, `--fullscreen`, `--window W H`, `--lang N`, `--soundmode N`, `--clock YYYYMMDDHHMM`, `--uncapped`, `--mute`, `--net`, `--net-port PORT`, `--net-peer IP[:PORT]`, `--ds-save FILE.sav`.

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
