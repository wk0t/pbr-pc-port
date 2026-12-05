# Pokémon Battle Revolution — native PC port (static recompilation)

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

A native Windows port of **Pokémon Battle Revolution** (Wii, European release RPBP01) built by **static recompilation**: the game's PowerPC program (`main.dol`) is translated to C on *your* machine and compiled against a native runtime that replaces the Wii SDK (threads and scheduling, GX graphics on OpenGL 3.3, AX audio, Wii Remote input, NAND saves, system settings). No emulator is involved.

> **No game content is included in this repository.** You need your own copy of the game (a disc image you dumped yourself). The launcher extracts it, generates the C code and builds the executable locally. Never redistribute the generated code, the executables or anything extracted from the disc.

## Features

- Full game: title, Pokétopia menus, Battle Passes, Colosseums, single & 2v2 double battles, saving and loading (real save files, Dolphin-compatible layout).
- **Memory & Texture Fidelity Hardening (v1.6.1)**: lazy demand-committed guest memory (`VirtualAlloc(MEM_RESERVE)` 512 MB + only the 89 MB real Wii MEM1/MEM2/LC/HW ranges committed upfront with VEH demand-commit fallback) + right-sized `ppc_table`, `CreateFiberEx` demand-committed Win32 fibers with immediate dead-fiber reclamation on exit/join/cancel, shrunk static `.bss` (`32.09 MB → 14.13 MB`, **-56%**), bounded **128 MB / 2,048-entry frame-LRU texture cache** (`tex_evict_lru()`), zero per-frame EFB/dynamic texture storage orphaning (`glTexSubImage2D` / storage reuse), shared post-FX screen-copy texture & automatic release of inactive FBOs (**-68.1%** Private Commit at 1×: `896.3 → 286.1 MB`; **-47.0%** at 4× MSAA4/SSAO2/Bloom/FG2: `1,228.8 → 650.9 MB`; `448.1 MB` peak in full 2v2 battle); fixed forced mipmap generation (`enh`) on non-mipmapped `CLAMP_TO_EDGE`, NPOT (e.g. Poliwhirl's `32×240` 5-frame eye flipbook), and small `< 64×64` textures eliminating eye/nostril/belly-spiral texture bleed on Poliwhirl and legacy N64/GC-era models while keeping 16× anisotropic filtering on repeating world/arena textures.
- **Stability & Long-Session Hardening (v1.6.0)**: canonical TEV shader cache keys (**-88.2%** fewer shaders, e.g. `692 → 82` across a full battle) with LRU eviction (`4,096` slots) and zero-leak GL texture cache purging preventing long-session black screens and invisible Pokémon/assets; fixed Wii AX DSP non-looping voice wrap to `ZeroBuffer` (`AxVoice::IsPlayFinished()`) restoring full multi-part battle announcer commentary and eliminating dead-air audio timeouts; surround-channel stereo downmix; `OSCreateThread` dead-fiber reclamation (`256` threads / `2048` events); `DVDCancel`/`DVDCancelAsync` + 64-bit `dvd_read`; Unicode `FindFirstFileW` NAND directory listing.
- **Performance (v1.5)**: further **-10.7% (base)** / **-18.2% (AVX2 v3)** deterministic frame-time reduction on top of v1.4 (100% bit-exact): AVX2 texture hashing, native float C `AXFXReverbHiExpCallback` + async aux thread, native C HLEs for PSMTX/PSVEC/GXProject/GXLoadMtx/string/cache ops, fast inline GX FIFO parsing, and redundant GL bind elimination.
- Rendering, upscaling & post-FX (OpenGL 3.3, cross-GPU): internal resolution 1x–8x, **hardware MSAA (2x/4x/8x)** on the 3D EFB, anisotropic filtering (2x–16x), **Texture Filtering override & Mipmap LOD bias**, **7 upscalers** (Bilinear, AMD FSR 1, NVIDIA NIS, AMD FidelityFX CAS, Qualcomm Snapdragon GSR v1, GLSL Temporal Super Resolution / TSR, **Lanczos-3**), post-AA (**FXAA 3.11 / SMAA**), depth-buffer **SSAO**, **3-pass Bloom**, **Color Debanding**, **Tone Mapping** (ACES Filmic / Reinhard HDR / Pokétopia Vivid), smart Vibrance, **Colorblind Accessibility** (Protanopia / Deuteranopia / Tritanopia), **Cinematic Vignette**, **Film Grain**, **Overscan Crop**, retro **CRT / Scanlines**, native 16:9 widescreen, keep-aspect / stretch / integer / **Ultrawide 21:9** / **Force 4:3**, borderless fullscreen with **multi-monitor selection**.
- **Smooth > 60 FPS unlocked presentation (90 / 120 / 144 / 165 / 240 / Monitor Hz / Unlimited)**: GPU Bidirectional Optical-Flow Frame Generation in pure OpenGL 3.3 GLSL synthesizes fluid intermediate frames between the game's 60 Hz Wii frames without speeding up battle timing or audio (automatic scene-cut fallback and static-HUD protection).
- **100% Native Windows integration & hotkeys**: Per-Monitor DPI v2 (game + launcher), Dark Title Bar, `timeBeginPeriod(1)`, Windows MMCSS `"Games"` thread scheduling on CPU & GPU threads, anti-sleep during play (`SetThreadExecutionState`), optional **Fullscreen Cursor Confinement (`ClipCursor`)**, **Low-Latency GPU Sync**, **F1** redesigned **7-tab live settings menu** (`pbr-settings.cfg`, 54 settings, contextual descriptions & toast notifications), **F2** configurable Fast-Forward (2× / 3× / 4× / Unlimited), **F3** Compact / Full Telemetry HUD with **live 60-frame frametime graph** (4 selectable corners), **F11 / Alt+Enter** fullscreen, **F12** instant PNG screenshot (`screenshots/`).
- Audio & Wii system settings: native float reverb, **Audio Latency Buffer** (45 / 90 / 140 ms), **Background Audio Mute**, **Mid/Side Stereo Width** (0–200%), **Soft Peak Limiter**, console language (saves are language-locked), sound mode (mono / stereo / surround), console date and time (PC clock or fixed date).
- Input: mouse as the Wii Remote pointer (Poké Ball cursor), keyboard, up to four Windows gamepads (XInput + DirectInput fallback, remappable via `pbr-padmap.cfg`), **XInput controller rumble** (`WPADControlMotor`) with adjustable strength (25–100%), **right-stick pointer sensitivity**, **analog stick deadzone**, and **invert pointer Y**.
- PC-to-PC Wi-Fi battles over UDP (`--net`, `--net-port`, `--net-peer IP[:PORT]` or launcher **Wi-Fi LAN**): replaces the shut-down Nintendo WFC servers with direct LAN broadcast, localhost multi-instance (`27900–27907`), direct unicast peer connections, 1.5 s keepalive and clean 12 s disconnect detection.
- Gen 4 Nintendo DS save importer (`--ds-save path.sav` or launcher **Saves & DS** with live save inspector): import Pokémon directly from your own 512 KB `.sav`/`.dsv` save (Diamond, Pearl, Platinum, HeartGold, SoulSilver) through the game's authentic **Storage → Copy Pokémon** menu.
- Mods: replacement texture packs from folders (`mods/textures/`) **and `.otr` / `.o2r` / `.zip` archives** (`mods/`), managed from the launcher's **Mods & Textures** tab, plus PNG texture dumping (`mods/dump/`).
- **Launcher v1.6.1 (`PBR-Launcher.exe`)**: native Win32 CPython host (dynamic `LoadLibraryW("python313.dll")`, zero packers, full Unicode paths, Per-Monitor DPI v2), dark/light themes, FR/EN toggle, **instant `Ctrl+F` settings search**, **Hardware Advisor** with 1-click recommended preset, **5 quick presets** (APU Performance / Balanced 1080p / Quality 1440p / Ultra 4K / Wii Purist), **Config Profile import/export**, **Shader Cache Manager**, **Screenshots Gallery** with live preview, **System Doctor** diagnostics, and live Windows Registry `PATH` / Uninstall detection for MinGW-w64 / MSYS2 / WinLibs / TDM-GCC (detects GCC immediately after install without restarting or writing batch files). Picks **any Wii disc image** (`.iso`, `.rvz`, `.wia`, `.gcz`, `.wbfs`, `.ciso` or extracted folder), auto-downloads `nodtool` and MinGW-w64 if missing, compiles the game locally, and launches it.
- **Experimental cross-platform ports (Linux, macOS, Android — source/build targets, untested on target hardware)**: portable PAL + x86_64/aarch64 assembly fibers (`fiber_asm.S`), SDL2 OpenGL 3.3 / GLES 3.2 backend (`platform_sdl.c`, `audio_sdl.c`), root `CMakeLists.txt`, `Lancer.sh`, `.github/workflows/build.yml` CI matrix, and full Android NDK/Gradle project (`android/`).

Not available: official Nintendo Wi-Fi Connection servers (shut down; replaced by direct PC-to-PC UDP), live wireless DS Battle Mode (requires DS wireless hardware), NVIDIA DLSS (NVIDIA's `nvngx_dlss.dll` requires D3D11/D3D12/Vulkan and cannot run directly on OpenGL 3.3; use FSR 1, NIS, CAS, SGSR, TSR, or Lanczos-3 instead). Linux, macOS, and Android builds are experimental and have not yet been executed on physical target devices. See `docs/STATUS.md`.

## Requirements

- Windows 10/11 x64, a GPU with OpenGL 3.3 (a dedicated GPU is recommended).
- Python is **not** needed with the release package (`PBR-Launcher.exe`). To run the launcher from source: Python 3.10+ **from python.org** (includes Tcl/Tk).
- MinGW-w64 GCC 13+ (x86-64) and disc extractor (`nodtool` / `DolphinTool`): **downloaded automatically** by `PBR-Launcher.exe --prepare` if not already installed (SHA-256 verified), or detected automatically via live Windows Registry `PATH` / Uninstall entries, `C:\mingw64`, `C:\msys64`, `C:\w64devkit`, `C:\TDM-GCC-64`, Chocolatey, or `PBR_GCC` (exe or folder).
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

Shared by the launcher and the 7-tab in-game F1 menu (54 settings total). Main keys: `scale` (1–8), `msaa` (0/2/4/8), `aniso` (0/2/4/8/16), `texfilter` (0 game / 1 linear / 2 nearest), `lodbias` (-8..+8 quarter-mip), `aa` (0 off, 1 FXAA, 2 FXAA+, 3 SMAA), `upscale` (0 bilinear, 1 FSR 1, 2 NIS, 3 CAS, 4 SGSR, 5 TSR, 6 Lanczos-3), `sharp` (0 strongest – 4 weakest), `ssao` (0/1/2), `bloom` (0/1/2), `deband` (0/1), `fpscap` (60/90/120/144/165/240, 0 monitor Hz, -1 unlimited), `framegen` (0/1/2), `widescreen`, `aspect` (0 keep, 1 stretch, 2 integer, 3 21:9, 4 4:3), `overscan` (0–8%), `monitor` (0 primary, 1..8 display index), `vsync`, `lowlat` (0/1), `limit60`, `fullscreen`, `clipcursor` (0/1), `fps` (0 off, 1 compact, 2 telemetry + 60-frame graph), `hud_pos` (0..3 corner), `ffspeed` (2/3/4/0 unlimited), `volume`, `mute`, `bgmute` (0/1), `reverb`, `audiobuf` (0 normal 90 ms, 1 low 45 ms, 2 safe 140 ms), `stereowidth` (0–200%), `limiter` (0/1), `rumble` (0/1), `rumble_str` (25/50/75/100), `ptrsens` (50–200), `deadzone` (5–40), `invy` (0/1), `language` (1–6), `soundmode` (0–2), `clock`, `oscursor`, `priority`, `bgpause`, `bright`/`contrast`/`gamma`/`satur`/`vibrance`, `tonemap` (0–3), `colorblind` (0 off, 1 Protan, 2 Deutan, 3 Tritan), `vignette` (0–100), `grain` (0–100), `crt` (0–2), `pixfilter` (0/1).

Executable options override them for one run: `--scale N`, `--msaa N`, `--aniso N`, `--texfilter N`, `--lodbias N`, `--aa N`, `--upscale N`, `--sharp N`, `--ssao N`, `--bloom N`, `--deband`, `--fpscap N`, `--framegen N`, `--tonemap N`, `--vibrance N`, `--colorblind N`, `--vignette N`, `--grain N`, `--crt N`, `--overscan N`, `--aspect N`, `--monitor N`, `--clipcursor`, `--hud-pos N`, `--fps N`, `--ffspeed N`, `--bgmute`, `--lowlat`, `--audiobuf N`, `--stereowidth N`, `--no-limiter`, `--ptrsens N`, `--deadzone N`, `--rumble-str N`, `--invy`, `--no-rumble`, `--wide`, `--fullscreen`, `--window W H`, `--lang N`, `--soundmode N`, `--clock YYYYMMDDHHMM`, `--uncapped`, `--mute`, `--net`, `--net-port PORT`, `--net-peer IP[:PORT]`, `--ds-save FILE.sav`.

## Experimental Linux / macOS / Android Builds

> **Note:** Linux, macOS, and Android targets have been implemented in source and CI (`.github/workflows/build.yml`) but have **not yet been tested on physical Linux, macOS, or Android hardware**. Windows x64 remains the only fully verified platform.

- **Linux / macOS**: install `SDL2` (`libsdl2-dev` / `brew install sdl2`) and `python3-tk`, then run `./Lancer.sh` or build via `cmake -B build-cmake && cmake --build build-cmake` (after generating `build/recomp/gen/` from your own RPBP01 `main.dol`).
- **Android (arm64-v8a)**: see [`android/README.md`](android/README.md) for the NDK/CMake + SDL2 + OpenGL ES 3.2 Gradle build instructions.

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
