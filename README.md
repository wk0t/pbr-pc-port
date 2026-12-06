<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/banner-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/banner-light.svg">
  <img alt="Pokémon Battle Revolution — native PC port (static recompilation)" src="docs/assets/banner-dark.svg" width="100%">
</picture>

<br/>

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

<br/><br/>

[![Release](https://img.shields.io/github/v/release/wk0t/pbr-pc-port?style=flat-square&labelColor=0d1117&color=3b82f6)](https://github.com/wk0t/pbr-pc-port/releases/latest)
[![Platform](https://img.shields.io/badge/platform-Windows%20x64-0d1117?style=flat-square&labelColor=0d1117&color=1f6feb)](https://github.com/wk0t/pbr-pc-port/releases/latest)
[![Renderer](https://img.shields.io/badge/renderer-OpenGL%203.3-0d1117?style=flat-square&labelColor=0d1117&color=f59e0b)](#rendering-upscaling--post-fx)
[![Disc](https://img.shields.io/badge/disc-RPBP01%20rev.0-0d1117?style=flat-square&labelColor=0d1117&color=ef4444)](#requirements)
[![RecompLauncher](https://img.shields.io/badge/RecompLauncher-6%2F6%20features-0d1117?style=flat-square&labelColor=0d1117&color=22c55e)](recomplauncher.json)
[![Stars](https://img.shields.io/github/stars/wk0t/pbr-pc-port?style=flat-square&labelColor=0d1117&color=64748b)](https://github.com/wk0t/pbr-pc-port/stargazers)

<p>
  <a href="#quick-start">Quick Start</a> &nbsp;&middot;&nbsp;
  <a href="#features">Features</a> &nbsp;&middot;&nbsp;
  <a href="#performance--memory-hardening">Performance</a> &nbsp;&middot;&nbsp;
  <a href="#architecture">Architecture</a> &nbsp;&middot;&nbsp;
  <a href="#controls">Controls</a> &nbsp;&middot;&nbsp;
  <a href="#settings-pbr-settingscfg">Settings</a> &nbsp;&middot;&nbsp;
  <a href="#saves--troubleshooting">Saves</a> &nbsp;&middot;&nbsp;
  <a href="#documentation">Docs</a>
</p>

</div>

---

A native Windows port of **Pokémon Battle Revolution** (Wii, European release `RPBP01`) built by **static recompilation**: the game's PowerPC program (`main.dol`) is translated to C on *your* machine and compiled against a native runtime that replaces the Wii SDK (threads and scheduling, GX graphics on OpenGL 3.3, AX audio, Wii Remote input, NAND saves, system settings). **No emulator is involved.**

> [!IMPORTANT]
> **No game content is included in this repository.** You need your own copy of the game (a disc image you dumped yourself). The launcher extracts it, generates the C code, and builds the executable locally. Never redistribute the generated code, the executables, or anything extracted from the disc.

---

## Quick Start

### Option 1 — With [RecompLauncher](https://github.com/elripalda/RecompLauncher)

The release ships a [`recomplauncher.json`](recomplauncher.json) supporting all **6 of 6** RecompLauncher features:

| Feature | Implementation |
| :--- | :--- |
| **Easy Setup** | Automatic disc detection and one-screen installation |
| **Settings in the Launcher** | Full INI mapping to `pbr-settings.cfg` |
| **Save Backups** | Tracks `build/recomp/nand` and `pbr-settings.cfg` |
| **Setup Step** | Runs `PBR-Launcher.exe --prepare --game={input:game}` (downloads `nodtool` &amp; MinGW-w64 if needed) |
| **Copy Verification** | Validates Redump European `RPBP01` rev.0 dump (CRC-32 `a6f1a751`) |
| **Mods Support** | `.otr` / `.o2r` / `.zip` archive loader (`mods/`) |

Pick your disc (`.iso`, `.rvz`, `.wia`, `.gcz`, `.wbfs`, `.ciso`, or extracted folder) on the setup screen; **Play** launches `PBR-Launcher.exe --play`.

### Option 2 — Standalone Release Package (recommended)

1. Download `pbr-pc-port-<version>-Windows-x64.zip` from the [**Releases**](https://github.com/wk0t/pbr-pc-port/releases/latest) page.
2. Extract it anywhere (Unicode and accented paths are fully supported).
3. Keep `PBR-Launcher.exe` next to `python313.dll`, `runtime\` (embedded Python: `DLLs\`, `Lib\`, Tcl/Tk), `recomp\`, and `launcher\`.
4. Double-click **`PBR-Launcher.exe`** (or `Lancer.bat`).

### Option 3 — From Source

```powershell
python launcher\pbr_launcher.pyw
```

1. **Game** tab (`Jeu`): choose your disc image or extracted folder, then click **Prepare the game** (`Préparer le jeu`) — extraction, symbols, C generation, compilation (~10 minutes the first time; completed steps are skipped).
2. Adjust the **Graphics** (`Graphismes`), **Sound** (`Son`), **Wii console** (`Console Wii`), **Controls** (`Commandes`), and **Advanced** (`Avancé`) tabs.
3. Click **PLAY** (`JOUER`).

```powershell
# Command-line interface
python launcher\pbr_launcher.pyw --status | --prepare IMAGE | --play | --print-cmd
```

> Custom window icon: replace `launcher/assets/icon.png` (`pbr.ico`, `icon96.png`) and run `python launcher/make_icon.py`.  
> Manual build without the launcher: see [`recomp/BUILDING.md`](recomp/BUILDING.md).

---

## Performance & Memory Hardening

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/metrics-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/metrics-light.svg">
  <img alt="Measured RAM, .bss and TEV shader reduction from v1.6.0 to v1.6.1" src="docs/assets/metrics-dark.svg" width="100%">
</picture>

<br/>

| Release | Focus | Verified Highlights |
| :--- | :--- | :--- |
| **v1.6.1** | Memory &amp; Texture Fidelity | Lazy demand-committed guest memory (`VirtualAlloc(MEM_RESERVE)` 512 MB + only the 89 MB real Wii MEM1/MEM2/LC/HW ranges committed upfront with VEH demand-commit fallback) + right-sized `ppc_table`; `CreateFiberEx` demand-committed Win32 fibers with immediate dead-fiber reclamation; static `.bss` reduced `32.09 MB → 14.13 MB` (**-56%**); bounded **128 MB / 2,048-entry frame-LRU texture cache** (`tex_evict_lru()`); zero per-frame EFB/dynamic storage orphaning (`glTexSubImage2D` reuse); shared post-FX screen-copy texture &amp; inactive FBO release (**-68.1%** Private Commit at 1&times;: `896.3 → 286.1 MB`, **-47.0%** at 4&times; MSAA4/SSAO2/Bloom/FG2: `1,228.8 → 650.9 MB`, `448.1 MB` peak in full 2v2 battle). Fixed forced mipmap generation (`enh`) on non-mipmapped `CLAMP_TO_EDGE`, NPOT (e.g. Poliwhirl's `32×240` 5-frame eye flipbook), and `< 64×64` textures while keeping 16&times; anisotropic filtering on repeating arena textures. |
| **v1.6.0** | Stability &amp; Long Sessions | Canonical TEV shader cache keys (**-88.2%** fewer shaders: `692 → 82` across a full battle) with LRU eviction (`4,096` slots) and zero-leak GL texture purging preventing long-session black screens; fixed Wii AX DSP non-looping voice wrap to `ZeroBuffer` (`AxVoice::IsPlayFinished()`) restoring full multi-part announcer commentary; surround-channel stereo downmix; `OSCreateThread` dead-fiber reclamation (`256` threads / `2048` events); `DVDCancel` / `DVDCancelAsync` + 64-bit `dvd_read`; Unicode `FindFirstFileW` NAND directory listing. |
| **v1.5.0** | Deterministic Speed | Further **-10.7% (base)** / **-18.2% (AVX2 v3)** deterministic frame-time reduction on top of v1.4 (100% bit-exact): AVX2 texture hashing, native float C `AXFXReverbHiExpCallback` + async aux thread, native C HLEs for `PSMTX`/`PSVEC`/`GXProject`/`GXLoadMtx`/string/cache ops, fast inline GX FIFO parsing, and redundant GL bind elimination. |

---

## Features

### Full Game Coverage
- Boot, title, file select, Pokétopia menus, Battle Passes (custom, rental, friend), Storage, Shop, Colosseums, single &amp; **2v2 double battles**, saving and loading (real save files, Dolphin-compatible NAND layout).

### Rendering, Upscaling & Post-FX
*OpenGL 3.3, cross-GPU (NVIDIA, AMD, Intel):*

| Category | Options |
| :--- | :--- |
| **Resolution &amp; AA** | Internal resolution `1x–8x`, hardware **MSAA** (`2x / 4x / 8x`) on 3D EFB, post-AA (**FXAA 3.11 / SMAA**) |
| **7 Upscalers** | Bilinear, **AMD FSR 1** (EASU+RCAS), **NVIDIA NIS**, **AMD FidelityFX CAS**, **Qualcomm Snapdragon GSR v1**, GLSL **Temporal Super Resolution (TSR)**, **Lanczos-3** |
| **Textures** | Anisotropic filtering (`2x–16x`), texture filtering override, mipmap LOD bias (`-8..+8` quarter-mip) |
| **Lighting &amp; Color** | Depth-buffer **SSAO**, **3-pass Bloom**, **Color Debanding**, **Tone Mapping** (ACES Filmic / Reinhard HDR / Pokétopia Vivid), smart Vibrance, **Colorblind Accessibility** (Protanopia / Deuteranopia / Tritanopia) |
| **Display &amp; Aspect** | Native `16:9` widescreen, keep-aspect / stretch / integer / **Ultrawide 21:9** / **Force 4:3**, overscan crop (`0–8%`), cinematic vignette, film grain, retro **CRT / Scanlines**, borderless fullscreen with **multi-monitor selection** |
| **Smooth &gt; 60 FPS** | `90 / 120 / 144 / 165 / 240 / Monitor Hz / Unlimited` via pure OpenGL 3.3 GLSL **Bidirectional Optical-Flow Frame Generation** between the 60 Hz Wii frames without altering battle timing or audio (automatic scene-cut fallback &amp; static-HUD protection) |

### Native Windows, Audio, Input & Extras

<table>
  <tr>
    <td width="50%" valign="top">
      <strong>Windows Integration &amp; Hotkeys</strong>
      <ul>
        <li>Per-Monitor DPI v2 (game + launcher) &amp; Dark Title Bar</li>
        <li><code>timeBeginPeriod(1)</code> &amp; MMCSS <code>"Games"</code> scheduling (CPU &amp; GPU)</li>
        <li>Anti-sleep (<code>SetThreadExecutionState</code>), optional <code>ClipCursor</code>, Low-Latency GPU Sync</li>
        <li><strong>F1</strong>: redesigned <strong>7-tab live menu</strong> (54 settings, contextual descriptions &amp; toasts)</li>
        <li><strong>F2</strong>: Fast-Forward (<code>2x / 3x / 4x / Unlimited</code>)</li>
        <li><strong>F3</strong>: Compact / Full Telemetry HUD + <strong>live 60-frame frametime graph</strong> (4 corners)</li>
        <li><strong>F12</strong>: instant PNG screenshot (<code>screenshots/</code>)</li>
      </ul>
    </td>
    <td width="50%" valign="top">
      <strong>Launcher v1.6.1 (<code>PBR-Launcher.exe</code>)</strong>
      <ul>
        <li>Native Win32 CPython host (dynamic <code>LoadLibraryW("python313.dll")</code>, zero packers, full Unicode paths)</li>
        <li>Dark/light themes, FR/EN toggle, instant <strong><code>Ctrl+F</code> settings search</strong></li>
        <li><strong>Hardware Advisor</strong> + 5 presets (APU Performance, Balanced 1080p, Quality 1440p, Ultra 4K, Wii Purist)</li>
        <li>Config profile import/export, Shader Cache Manager, Screenshots Gallery, System Doctor</li>
        <li>Live Windows Registry <code>PATH</code> / Uninstall detection for MinGW-w64 / MSYS2 / WinLibs / TDM-GCC</li>
        <li>Accepts <code>.iso</code>, <code>.rvz</code>, <code>.wia</code>, <code>.gcz</code>, <code>.wbfs</code>, <code>.ciso</code> or extracted folder; auto-downloads <code>nodtool</code> &amp; MinGW-w64</li>
      </ul>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <strong>Multiplayer, DS Import &amp; Mods</strong>
      <ul>
        <li><strong>PC-to-PC Wi-Fi battles (UDP)</strong>: <code>--net</code>, <code>--net-port</code>, <code>--net-peer IP[:PORT]</code> or launcher <em>Wi-Fi LAN</em> (LAN broadcast, localhost <code>27900–27907</code>, direct unicast, 1.5 s keepalive, 12 s disconnect detection)</li>
        <li><strong>Gen 4 DS save importer</strong>: <code>--ds-save path.sav</code> or launcher <em>Saves &amp; DS</em> — import Pokémon from your own 512 KB <code>.sav</code>/<code>.dsv</code> (Diamond, Pearl, Platinum, HeartGold, SoulSilver) via authentic <strong>Storage &rarr; Copy Pokémon</strong></li>
        <li><strong>Mods &amp; textures</strong>: replacement texture folders (<code>mods/textures/</code>) and <code>.otr</code> / <code>.o2r</code> / <code>.zip</code> archives (<code>mods/</code>), plus PNG dumping (<code>mods/dump/</code>)</li>
      </ul>
    </td>
    <td width="50%" valign="top">
      <strong>Audio &amp; Input</strong>
      <ul>
        <li>Native float reverb, selectable audio buffer (<code>45 / 90 / 140 ms</code>), background mute, Mid/Side stereo width (<code>0–200%</code>), soft peak limiter</li>
        <li>Console language (saves are language-locked), sound mode (mono / stereo / surround), console clock (PC or fixed date)</li>
        <li>Mouse pointer (Poké Ball cursor), keyboard, up to 4 gamepads (XInput + DirectInput fallback, remappable via <code>pbr-padmap.cfg</code>)</li>
        <li><strong>XInput rumble</strong> (<code>WPADControlMotor</code>, <code>25–100%</code>), right-stick sensitivity, analog deadzone, invert pointer Y</li>
      </ul>
    </td>
  </tr>
</table>

> [!NOTE]
> **Not available:** official Nintendo Wi-Fi Connection servers (shut down; replaced by direct PC-to-PC UDP), live wireless DS Battle Mode (requires DS wireless hardware), and NVIDIA DLSS (`nvngx_dlss.dll` requires D3D11/D3D12/Vulkan and cannot run directly on OpenGL 3.3 — use FSR 1, NIS, CAS, SGSR, TSR, or Lanczos-3 instead). See [`docs/STATUS.md`](docs/STATUS.md).

---

## Architecture

```mermaid
flowchart LR
    DISC["Your RPBP01 Disc\n.iso .rvz .wia .gcz .wbfs .ciso"] -->|nodtool / DolphinTool| DOL["sys/main.dol\n+ files/"]
    SYM["symbols.txt\npbr-ret/pbr-decomp"] --> LIFT["recomp/\nPPC → C Lifter"]
    DOL --> LIFT
    LIFT -->|Generated C| GCC["MinGW-w64 GCC 13+\n(local build)"]
    RT["recomp/runtime/\nGX OpenGL 3.3 · AX · OS · NAND · DWC · DS"] --> GCC
    GCC --> EXE["pbr_recomp.exe\nNative Win32 x64"]
```

---

## Requirements

- **OS &amp; GPU**: Windows 10/11 x64, OpenGL 3.3 GPU (dedicated GPU recommended).
- **Python**: **not needed** with the release package (`PBR-Launcher.exe`). From source: Python 3.10+ **from python.org** (includes Tcl/Tk).
- **Compiler &amp; Extractor**: MinGW-w64 GCC 13+ (x86-64) and `nodtool` / `DolphinTool` — **downloaded automatically** by `PBR-Launcher.exe --prepare` if missing (SHA-256 verified), or detected automatically via live Windows Registry `PATH` / Uninstall entries, `C:\mingw64`, `C:\msys64`, `C:\w64devkit`, `C:\TDM-GCC-64`, Chocolatey, or `PBR_GCC`.
- **Game Copy**: your own *Pokémon Battle Revolution* disc image, European version **RPBP01, revision 0** (`.iso`, `.rvz`, `.wia`, `.gcz`, `.wbfs`, `.ciso`, or extracted folder).
- **Symbols**: `symbols.txt` from [pbr-ret/pbr-decomp](https://github.com/pbr-ret/pbr-decomp) (`config/RPBP01/symbols.txt`), downloaded automatically by the launcher (hash checked; only function names and addresses are used).

The launcher supports **French and English** (toggle in the bottom-left sidebar); the in-game `F1` menu is in French.

---

## Controls

| Action | Mouse / Keyboard | Gamepad (XInput) |
| :--- | :--- | :--- |
| **Pointer** | Mouse | Right stick |
| **A** | Left click, `Enter`, `Space` | `A` |
| **B** | Right / middle click, `Backspace`, `X` | `B` |
| **D-pad** | Arrows, `ZQSD` / `WASD`, mouse wheel (up/down) | Left stick, D-pad |
| **+ / &minus;** | `+` / `-` (or `P` / `M`) | `Start` / `Back` |
| **1 / 2** | `1` / `2` | `X` / `Y` |
| **HOME** | `Esc`, `Tab` | `Guide` |
| **Settings menu** | `F1` | `Back` + `Start` |
| **Fast-Forward** | `F2` (`2x / 3x / 4x / Unlimited`) | — |
| **Telemetry HUD** | `F3` | — |
| **Fullscreen** | `F11`, `Alt+Enter` | — |
| **PNG Screenshot** | `F12` (`screenshots/`) | — |

---

## Settings (`pbr-settings.cfg`)

Shared between the launcher, `recomplauncher.json`, and the 7-tab in-game `F1` menu (**54 settings** total).

<details>
<summary><strong>View all 54 configuration keys (<code>pbr-settings.cfg</code>)</strong></summary>

<br/>

| Group | Keys &amp; Values |
| :--- | :--- |
| **Graphics &amp; Upscaling** | `scale` (`1–8`), `msaa` (`0/2/4/8`), `aniso` (`0/2/4/8/16`), `texfilter` (`0` game / `1` linear / `2` nearest), `lodbias` (`-8..+8` quarter-mip), `aa` (`0` off, `1` FXAA, `2` FXAA+, `3` SMAA), `upscale` (`0` bilinear, `1` FSR 1, `2` NIS, `3` CAS, `4` SGSR, `5` TSR, `6` Lanczos-3), `sharp` (`0` strongest – `4` weakest), `pixfilter` (`0/1`) |
| **Post-FX &amp; Color** | `ssao` (`0/1/2`), `bloom` (`0/1/2`), `deband` (`0/1`), `bright`, `contrast`, `gamma`, `satur`, `vibrance`, `tonemap` (`0–3`), `colorblind` (`0` off, `1` Protan, `2` Deutan, `3` Tritan), `vignette` (`0–100`), `grain` (`0–100`), `crt` (`0–2`) |
| **Display &amp; Pacing** | `fpscap` (`60/90/120/144/165/240`, `0` monitor Hz, `-1` unlimited), `framegen` (`0/1/2`), `widescreen`, `aspect` (`0` keep, `1` stretch, `2` integer, `3` 21:9, `4` 4:3), `overscan` (`0–8%`), `monitor` (`0` primary, `1..8`), `vsync`, `lowlat` (`0/1`), `limit60`, `fullscreen`, `clipcursor` (`0/1`), `fps` (`0` off, `1` compact, `2` telemetry + 60-frame graph), `hud_pos` (`0..3` corner), `ffspeed` (`2/3/4/0` unlimited) |
| **Audio** | `volume`, `mute`, `bgmute` (`0/1`), `reverb`, `audiobuf` (`0` normal 90 ms, `1` low 45 ms, `2` safe 140 ms), `stereowidth` (`0–200%`), `limiter` (`0/1`) |
| **Controls** | `rumble` (`0/1`), `rumble_str` (`25/50/75/100`), `ptrsens` (`50–200`), `deadzone` (`5–40`), `invy` (`0/1`) |
| **Wii Console &amp; System** | `language` (`1–6`), `soundmode` (`0–2`), `clock`, `oscursor`, `priority`, `bgpause` |

</details>

<details>
<summary><strong>View command-line override flags</strong></summary>

<br/>

Executable options override `pbr-settings.cfg` for a single run:

```text
--scale N        --msaa N         --aniso N        --texfilter N    --lodbias N
--aa N           --upscale N      --sharp N        --ssao N         --bloom N
--deband         --fpscap N       --framegen N     --tonemap N      --vibrance N
--colorblind N   --vignette N     --grain N        --crt N          --overscan N
--aspect N       --monitor N      --clipcursor     --hud-pos N      --fps N
--ffspeed N      --bgmute         --lowlat         --audiobuf N     --stereowidth N
--no-limiter     --ptrsens N      --deadzone N     --rumble-str N   --invy
--no-rumble      --wide           --fullscreen     --window W H     --lang N
--soundmode N    --clock YYYYMMDDHHMM              --uncapped       --mute
--net            --net-port PORT  --net-peer IP[:PORT]              --ds-save FILE.sav
```

</details>

---

## Experimental Cross-Platform Builds

> [!WARNING]
> Linux, macOS, and Android targets exist in source and CI (`.github/workflows/build.yml`) via portable PAL + x86_64/aarch64 assembly fibers (`fiber_asm.S`) and SDL2 OpenGL 3.3 / GLES 3.2 backends (`platform_sdl.c`, `audio_sdl.c`), but have **not yet been tested on physical target hardware**. Windows x64 remains the only fully verified platform.

- **Linux / macOS**: install `SDL2` (`libsdl2-dev` / `brew install sdl2`) and `python3-tk`, then run `./Lancer.sh` or build via `cmake -B build-cmake && cmake --build build-cmake` (after generating `build/recomp/gen/` from your own `RPBP01` `main.dol`).
- **Android (`arm64-v8a`)**: see [`android/README.md`](android/README.md) for the NDK/CMake + SDL2 + OpenGL ES 3.2 Gradle build instructions.

---

## Saves & Troubleshooting

- **Location**: `build/recomp/nand/` (`GeniusPbr/PbrSaveData` and `banner.bin`) — identical layout to a Dolphin or Wii save of the European version.
- **Dolphin import**: copy `Wii/title/00010000/52504250/data/` into `build/recomp/nand/` and set the console language to match the save.
- **Backups**: the launcher's **Saves** (`Sauvegardes`) tab exports dated zips, restores backups, or imports a Dolphin folder; a dated copy is always created before overwriting (`build/recomp/save-backups/`).
- **Logs &amp; Watchdog**: `launcher/pbr-recomp.log` (rotated to `.1.log`, `.2.log`). A watchdog dumps every game thread's state if input stops being polled for 5 seconds while unpaused. With *pause when the window is inactive* enabled, a pause overlay appears instead of freezing silently.

## Testing

```powershell
# Launcher & Wii disc unit tests
python -m unittest launcher.test_core launcher.test_wiidisc

# Deterministic regression (requires your disc & local reference thumbnails)
python recomp/tools/regress.py
python recomp/tools/regress.py --wide
```

## Documentation

| Document | Contents |
| :--- | :--- |
| [`docs/GUIDE.md`](docs/GUIDE.md) &middot; [`docs/GUIDE-FR.md`](docs/GUIDE-FR.md) | Complete player guide in English and French (every option, controls, saves, mods, troubleshooting) |
| [`docs/TECHNICAL.md`](docs/TECHNICAL.md) | Architecture (recompiler, runtime, GX renderer, timing, debugging switches, roadmap) |
| [`docs/STATUS.md`](docs/STATUS.md) | What works, release history, known issues, unavailable features |
| [`recomp/BUILDING.md`](recomp/BUILDING.md) | Manual build guide without the graphical launcher |
| [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) | Third-party notices and licenses |

## Legal

This project contains no Nintendo / Game Freak / The Pokémon Company code or data. *Pokémon* and *Pokémon Battle Revolution* are trademarks of their respective owners. The recompiler and runtime only work with a disc image you own; the generated C code and binaries are derivative of that disc and must stay on your machine. Third-party code: see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
