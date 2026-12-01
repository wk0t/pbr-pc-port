# User guide

This guide covers everything a player needs: installation, first launch, every launcher option, the in-game menu, controls, saves, mods and troubleshooting. A French version is in [`GUIDE-FR.md`](GUIDE-FR.md).

## 1. What you need

| Item | Notes |
| --- | --- |
| Windows 10 or 11, 64-bit | Linux and macOS are not supported yet. |
| A GPU with OpenGL 3.3 | Any GPU from the last ten years. Update the driver; the "Microsoft Basic Display Adapter" is not enough. |
| MinGW-w64 GCC 13 or newer | Compiles the game code on your PC. The launcher can install it (WinLibs through `winget`) or find it in `C:\mingw64`, `C:\msys64\ucrt64`, `C:\w64devkit` or `PATH`. |
| Your own disc image | *Pokémon Battle Revolution*, European version **RPBP01**, revision 0. ISO, RVZ, WIA, GCZ, WBFS or an already extracted folder (`sys\` + `files\`). |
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

## 5. Launcher options

### Graphics [Graphismes]
| Option | Effect |
| --- | --- |
| Internal resolution | Renders the 3D scene at 1× to 8× the Wii resolution (480p to 4K and beyond). Higher = sharper, needs a stronger GPU. |
| Anisotropic filtering | Sharper textures at grazing angles (2× to 16×). |
| Antialiasing (FXAA) | Smooths 3D edges using FXAA 3.11 luma-based subpixel filtering (off / on / strong). |
| Upscaling | How the image is enlarged to the window: bilinear, AMD FSR 1 or NVIDIA Image Scaling (NIS). FSR/NIS only act when the window is larger than the internal resolution. DLSS is impossible (proprietary API, no OpenGL). |
| Sharpness (FSR / NIS) | Strength of the sharpening pass. |
| Window size | Size of the game window in windowed mode: presets or a custom width × height. |
| Display format | Keep aspect (black bars), stretch, or integer pixels (640 or 854 × 480·k, crisp). |
| Fullscreen | Borderless fullscreen; F11 or Alt+Enter in game. |
| 16:9 widescreen | The game's native widescreen mode, as on a Wii set to 16:9 (applied at launch). |
| Vertical sync | Removes tearing and locks the 60 Hz game cadence directly to VSync on 60 Hz displays (automatic fallback if disabled in driver). |
| Limit to 60 fps | The game logic runs at 60 Hz; unchecking it makes the whole game run faster (not smoother). |
| Show frame counter | Shows frames per second in the corner. |

### Image
Brightness, contrast, saturation and gamma (100 % = original picture), applied as a final pass. **Sharp scaling** shows the internal-resolution pixels without smoothing (best with "integer pixels"). **Original image** resets the four sliders.

### Sound [Son]
Volume, mute, and the game's reverb.

### Wii console [Console Wii]
What the game reads from the Wii system settings at boot: **language** (English, German, French, Spanish, Italian, Dutch), **sound mode** (mono, stereo, surround) and **date and time** (PC clock, or a fixed date `DD/MM/YYYY HH:MM`, years 2000–2035, for date-based events). Use the language your save was created with.

### Controls [Commandes]
Summary of the keyboard, mouse and gamepad controls (see section 7).

### Saves [Sauvegardes]
Back up your save to a dated zip, restore a backup, or import a Dolphin save folder. A dated copy is always made before anything is replaced (`build\recomp\save-backups\`).

- **Nintendo DS Import** (`--ds-save`): pick a 512 KB Gen 4 `.sav` or DeSmuME `.dsv` save file (Diamond, Pearl, Platinum, HeartGold, SoulSilver), then launch the game and open **Storage → Copy Pokémon** to import your party and all 18 PC boxes natively.

### Advanced [Avancé]
| Option | Effect |
| --- | --- |
| Dedicated render thread | Renders on a second thread (recommended on multi-core CPUs). |
| High priority | Fewer hitches when other programs run. |
| Pause when the window is inactive | The game pauses (with a message) when you switch to another window. |
| Minimise the launcher | Hides the launcher while playing. |
| Saves folder / Clear shader cache / Default settings | Maintenance buttons. |
| PC-to-PC Network (Wi-Fi LAN / UDP) | Enables direct PC-to-PC Nintendo WFC emulation (`--net`, `--net-port`, `--net-peer IP[:PORT]`): auto-discovers peers on LAN or local multi-instance (`27900–27907`), or connects directly to a remote IP/VPN peer. |
| Mods | Enable texture replacement and texture extraction (section 9); a custom pack folder can be set (empty = `mods\textures`). |
| Tools | Paths to DolphinTool (only to extract RVZ/WIA/GCZ images) and gcc, plus a gcc installer. |
| Launch | Extra command-line arguments for the game (e.g. `--uncapped`); **See the command line** shows the exact command. |
| About | Version, license and repository information. |

## 6. In-game menu (F1)

F1 (or Back + Start on a gamepad) opens a menu over the paused game, grouped in sections (Rendering / Display / Image / Sound / Wii console / System / Actions) with scrolling: resolution, filtering, upscaling, sharpness, sharp scaling, FXAA antialiasing, fullscreen, display format, vsync, widescreen, Windows cursor, 60 fps limit, frame counter, **brightness, contrast, saturation, gamma**, volume, mute, reverb, console sound, console language and clock, priority, background pause, plus screenshot, help, default settings, resume and quit. Changes apply immediately and are saved to `pbr-settings.cfg`, shared with the launcher.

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

Online play (Nintendo Wi-Fi Connection is closed), connection to a Nintendo DS, and Lucas/Dawn portraits on Battle Passes (these models can only be put on a pass by cheating; the original game has no portrait pose for them). See [`STATUS.md`](STATUS.md).
