# User guide

This guide covers everything a player needs: installation, first launch, every launcher option, the in-game menu, controls, saves, mods and troubleshooting. A French version is in [`GUIDE-FR.md`](GUIDE-FR.md).

## 1. What you need

| Item | Notes |
| --- | --- |
| Windows 10 or 11, 64-bit | Primary verified platform. Experimental Linux, macOS, and Android source/CMake/NDK builds are included in v1.5.0 but have not been tested on physical target devices yet. |
| A GPU with OpenGL 3.3 | Any GPU from the last ten years. Update the driver; the "Microsoft Basic Display Adapter" is not enough. |
| MinGW-w64 GCC 13 or newer | Downloaded automatically by the launcher if absent, or detected automatically from live Windows Registry `PATH` / Uninstall entries, `C:\mingw64`, `C:\msys64`, `C:\w64devkit`, `C:\TDM-GCC-64`, Chocolatey, or `PBR_GCC` (exe or folder). |
| Your own disc image | *Pokémon Battle Revolution*, European version **RPBP01**, revision 0. `.iso`, `.rvz`, `.wia`, `.gcz`, `.wbfs`, `.ciso` or extracted folder (`sys\` + `files\`). Disc extractor (`nodtool`) downloaded automatically if needed. |
| About 3 GB of free space | Generated C code, objects and the executable. |

Nothing from the game is distributed: the launcher reads *your* `main.dol`, translates it to C and compiles it locally.

## 2. Installation

1. Download `pbr-pc-port-<version>-Windows-x64.zip` from the [Releases](https://github.com/wk0t/pbr-pc-port/releases) page.
2. Extract it to a folder with a short path, for example `C:\Games\pbr-pc-port`.
3. Double-click **`PBR-Launcher.exe`** (or `Lancer.bat`). Keep the exe in that folder, next to `python313.dll`, `runtime\` (embedded Python: `DLLs\`, `Lib\`, Tcl/Tk data), `recomp\` and `launcher\`.

From source instead: install Python 3.10+ from python.org and run `python launcher\pbr_launcher.pyw`.

## 3. First launch: preparing the game

**Game** tab [Jeu]:

1. Click **Image…** (disc file) or **Folder…** (extracted folder) and pick your disc.
2. Click **Prepare the game** [Préparer le jeu]. The launcher:
   - extracts the disc if needed (an extracted folder is used in place);
   - downloads `symbols.txt` from the decompilation project (function names only, hash checked);
   - generates the C code from your `main.dol`;
   - compiles two variants: a base one and an AVX2 one (used automatically when your CPU supports it).
3. The status lines turn green (the header shows a status pill). The first preparation takes about 10 minutes; finished steps are skipped next time. **Verify the disc** re-checks the extracted disc (`sys\main.dol`, revision), **Open the extracted folder** opens it.

Optional: **Profile-guided optimisation** adds about 35 minutes once and saves about 6 % CPU time.

## 4. Playing

Click **PLAY** [JOUER]. The launcher minimises itself while you play (can be disabled in **Advanced**). Close the game window or press Alt+F4 to quit; your settings are saved.

## 5. Launcher options (v1.6.0)

Use **`Ctrl+F`** in the sidebar search bar to jump instantly to any of the 54 settings across all 10 sections. The **Home** page includes a **Hardware Advisor** that recommends a profile for your CPU/GPU.

### Rendering & FPS
| Option | Effect |
| --- | --- |
| Quick Presets (Home) | 5 one-click profiles: **APU Performance**, **Balanced 1080p**, **Quality 1440p**, **Ultra 4K**, and **Wii Purist**. |
| Internal resolution | Renders the 3D scene at 1× to 8× the Wii resolution (480p to 4K+). |
| Hardware MSAA | OpenGL hardware multisampling (`2x`, `4x`, `8x`) on the 3D EFB. |
| GPU Upscaler | 7 cross-GPU OpenGL 3.3 algorithms: Bilinear, **AMD FSR 1**, **NVIDIA NIS**, **AMD FidelityFX CAS**, **Qualcomm Snapdragon GSR v1**, **Temporal Super Resolution (TSR)**, and **Lanczos-3**. NVIDIA DLSS is not available on OpenGL (D3D11/D3D12/Vulkan only). |
| Post-antialiasing | **FXAA 3.11** (standard / strong) or **SMAA** (high quality). |
| Anisotropic, Texture Filtering & LOD Bias | Anisotropic filtering (`2x`–`16x`), forced Linear/Nearest texture filtering, and mipmap LOD bias (`-2.00` to `+2.00`). |
| Ambient occlusion (SSAO) & Bloom | Depth-buffer contact shadows (`Subtle` / `Medium`) and 3-pass Gaussian **Bloom** (`Subtle` / `Medium`). |
| Target FPS & Optical-Flow > 60 FPS | Unlocks presentation to **90 / 120 / 144 / 165 / 240 / Monitor Hz / Unlimited** using **GPU Bidirectional Optical-Flow Frame Generation** while keeping Wii logic and audio locked at exact 60 Hz. |
| Low-Latency GPU Sync | Synchronizes CPU/GPU per frame (`0 queued frames`) for lowest input lag. |
| Performance HUD (F3) & Corner | Hidden, Compact, or **Full Telemetry HUD with live 60-frame frametime graph**, placeable in any of the 4 screen corners. |
| Display, Monitor, Aspect & Overscan | Preset or custom window size, **multi-monitor fullscreen selection**, keep-aspect / stretch / integer pixels / **Ultrawide 21:9** / **Force 4:3**, **Overscan crop (0–8%)**, borderless fullscreen (`F11`), native Wii 16:9, V-Sync. |

### Image & Post-FX
Brightness, contrast, saturation, **smart vibrance**, and gamma (100 % = original), **Tone Mapping** (ACES Filmic, Reinhard HDR, Pokétopia Vivid), **Color Debanding**, **Colorblind Accessibility** (Protanopia / Deuteranopia / Tritanopia), **Cinematic Vignette**, **Film Grain**, **retro CRT / Scanlines**, and sharp pixel scaling.

### Audio & Wii Console
Volume, mute, **Mute in background**, native float reverb, **Audio Latency Buffer** (45 ms Low / 90 ms Normal / 140 ms Safe), **Mid/Side Stereo Width** (0–200%), **Soft Peak Limiter**, Mono/Stereo/Surround, console language, and console clock.

### Controls
Keyboard, mouse, 1–4 XInput/DirectInput gamepads (`pbr-padmap.cfg`), **XInput controller rumble** with adjustable **vibration strength (25–100%)**, **right-stick pointer sensitivity**, **analog stick deadzone**, **invert pointer Y**, **confine cursor in fullscreen (`ClipCursor`)**, **configurable F2 Fast-Forward speed (2× / 3× / 4× / Unlimited)**, and Windows cursor toggle.

### Mods & Textures
Full Mod Manager: Dolphin texture packs (`mods\textures\`) **and `.otr` / `.o2r` / `.zip` archives** (`mods\`), one-click install, per-pack enable/disable, and PNG texture dumping (`mods\dump\`).

### Saves & DS
Dated zip backup, restore, Dolphin save import, plus **Gen 4 Nintendo DS Importer** (512 KB `.sav` / `.dsv` for Diamond, Pearl, Platinum, HeartGold, SoulSilver) with a **live Save Inspector** (game version, slot A/B, Trainer ID, party & box counts).

### Wi-Fi LAN, Screenshots Gallery & Diagnostics
PC-to-PC UDP multiplayer (`--net`, local LAN IP, Host / 2nd Local Window / VPN presets), **Screenshots Gallery** with live PNG preview and deletion, **System Doctor** (9 automated environment/disc/GPU/compiler checks), **Config Profile import/export**, **Shader Cache Manager**, 15 s benchmark, built-in Log Viewer, Dark/Light themes, and FR/EN UI language toggle.

## 6. In-game hotkeys

- **F1** (or Back + Start): redesigned **7-tab live settings menu** (`pbr-settings.cfg`, 54 settings; `Tab` / `Q` / `E` switch tabs)
- **F2**: configurable Fast-Forward (**2× / 3× / 4× / Unlimited**)
- **F3**: cycle **Telemetry HUD** (Off → Compact → Full Telemetry + 60-frame graph)
- **F11 / Alt+Enter**: borderless fullscreen
- **F12**: instant PNG screenshot in `screenshots/` (with toast confirmation)

## 7. Controls

| Action | Mouse / keyboard | Gamepad (any Windows controller; mapping in `pbr-padmap.cfg`) |
| --- | --- | --- |
| Pointer (Wii Remote) | mouse | right stick |
| A | left click, Enter, Space | A, right trigger |
| B | right or middle click, Backspace, X, C | B, left trigger |
| D-pad | arrows, ZQSD / WASD, mouse wheel (up/down) | D-pad |
| + / − | + / − (or P / M) | Start / Back |
| 1 / 2 | 1 / 2 | X / Y |
| HOME | Esc, Tab | Guide |
| Settings menu | F1 | Back + Start |
| Fullscreen | F11, Alt+Enter | — |
| Quit | Alt+F4 | — |

The game draws its own Poké Ball pointer; the Windows cursor is hidden over the game (option "Windows cursor" in the F1 menu to show it).

## 8. Saves

The save lives in `build\recomp\nand\GeniusPbr\PbrSaveData` with `build\recomp\nand\banner.bin`, the same files as a Wii or Dolphin save of the European version (Dolphin: `Wii\title\00010000\52504250\data\`). Use the launcher's **Saves** tab to import or back up. Set the console language to the save's language, otherwise the game may refuse it.

## 9. Mods: texture packs

The port loads replacement textures named like **Dolphin texture packs**, so existing HD packs for Pokémon Battle Revolution (European version) can be used as they are.

- Put the PNG files in `mods\textures\` (sub-folders are allowed). **Advanced → Mods folder** opens it.
- File names: `tex1_<width>x<height>[_m]_<hash>[_<palette hash>|_$]_<format>.png`. The replacement may be larger than the original (HD).
- To make your own pack, tick **Extract the game's textures** (Advanced): every distinct texture is saved to `mods\dump\` with the right name while you play. Edit a copy and put it in `mods\textures\`.
- Untick **Enable mods** to play with the original textures.

Not supported yet: separate mipmap files (`_mip1`…; mipmaps are generated), DDS files, custom shaders or code patches. The project itself ships no textures.

## 10. Troubleshooting

| Symptom | What to do |
| --- | --- |
| "OpenGL 3.3 unavailable" | Install the GPU driver; plug the screen into the dedicated GPU; avoid Remote Desktop. |
| A DLL is missing (0xC0000135) | Delete `build\recomp\pbr_recomp*.exe` and run **Prepare the game** again. |
| Illegal instruction (0xC000001D) | Delete `build\recomp\pbr_recomp_v3.exe`; the base variant is used. |
| The game shows "Pause" | "Pause when the window is inactive" is on: click in the game window. |
| Save not offered at the title screen | Set the console language to the save's language. |
| Stutter the first time an effect appears | Shaders are compiled once and cached; later runs are smooth. **Clear shader cache** only after a driver change. |
| Your antivirus flags `PBR-Launcher.exe` | `PBR-Launcher.exe` is a plain native Win32 executable (MinGW, `launcher/launcher_main.c`) that embeds CPython (`python313.dll` next to the exe, standard library and extensions in `runtime\`); it is not a self-extracting packer, which is what heuristic engines usually flag. The zip's SHA-256 is on the release page, so you can check the download. If your antivirus still complains, run `Lancer.bat` (needs Python 3.10+ from python.org): the same launcher, from source. |
| Anything else | Open **Log** [Journal] (`launcher\pbr-recomp.log`; previous runs: `.1.log`, `.2.log`) and attach it to a GitHub issue. A watchdog writes the state of all game threads to the log if the game stops for 5 seconds. |

## 11. What is not available

Official Nintendo Wi-Fi Connection servers (shut down; replaced by direct PC-to-PC UDP multiplayer), live wireless Nintendo DS Battle Mode (replaced by Gen 4 `.sav`/`.dsv` save import), NVIDIA DLSS (D3D11/D3D12/Vulkan only; replaced by cross-GPU FSR 1, NIS, CAS, SGSR v1, and Temporal TSR), and Lucas/Dawn portraits on Battle Passes. See [`STATUS.md`](STATUS.md).
