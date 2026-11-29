# Status

Verified on Windows 11 with an RTX 3060 Laptop GPU (development machine). No minimum configuration has been validated yet.

## Working

- Boot, title, file select (saves are language-locked: set the console language accordingly), Pokétopia menus, Battle Passes (custom, rental, friend), Storage, Profile and records, Shop, Colosseums, single battles from start to finish (deterministic test scenario plays a full battle to the victory screen), saving and loading.
- Graphics: all GX features used by the game (fog, indirect textures, emboss, TEV compare modes, depth copies, EFB copies with format conversion, lines and points, mipmaps), 4:3 and native 16:9.
- Audio with the game's reverb, 60 fps in battle on the development machine.
- Mouse pointer, keyboard, and gamepads 1-4 = players 1-4: any controller recognized by Windows (XInput, or DirectInput: PlayStation, Switch Pro, older pads), with a remappable button mapping (`pbr-padmap.cfg`, edited in the launcher's Gamepad tab; `--padlist` lists connected pads). Real pad play not yet verified on hardware.

## Known issues

- Lucas and Dawn on a Battle Pass are framed on the legs. These models can only be put on a pass by cheating (they are not among the six selectable trainer styles), and the game has no portrait pose for them; every regular trainer is framed correctly (all 9 pages checked with a 100 % save). Not treated as a port bug.
- Fixed (28 Nov 2026): the floating 3D HP gauge under a Pokémon that is hit now appears with its name, as in the original game (depth clamping like GX hardware; 8-bit EFB copy formats mapped to I8/IA8 textures).
- Fixed (28 Nov 2026): after Alt+Tab or switching windows the game could not be brought back (a WM_MOUSELEAVE message storm when another window covered the game). Verified in fullscreen and windowed mode.
- Fixed (28 Nov 2026, v1.1.0): preparing the game from `PBR-Launcher.exe` opened one terminal window per compiled file.
- Release v1.2.0 (29 Nov 2026): new version number for the package with the native launcher. `PBR-Launcher.exe` is a plain native Win32 executable (MinGW, `launcher/launcher_main.c`, built by `launcher/package.py`) embedding CPython 3.13 (`python313.dll` next to the exe, `runtime\DLLs`, `runtime\Lib`, Tcl/Tk data) — PyInstaller is no longer used, so heuristic antivirus engines no longer flag the package (the v1.1.0 PyInstaller builds were flagged by Bkav Pro and Panda, false positive). The launcher UI was reworked (status pill, progress bar, scrollable tabs, custom window size, custom texture-pack folder, extra launch arguments, disc check, command-line preview, about card) and the in-game F1 menu now has sections, scrolling and live picture controls.
- Changed (29 Nov 2026): the v1.1.0 package was rebuilt because some antivirus engines flagged the launcher (false positive on the PyInstaller bootloader: Bkav Pro, Panda). `PBR-Launcher.exe` is now a plain native Win32 executable (MinGW, `launcher/launcher_main.c`, built by `launcher/package.py`) embedding CPython: `python313.dll` next to the exe, standard library and extensions in `runtime\` (`DLLs`, `Lib`, Tcl/Tk data). No self-extracting archive, no UPX; every file in the zip is a standard, individually clean binary.
- Frame rate above 60 fps: not available. The game advances one logic step per 60 Hz retrace; unlocking the frame rate speeds the whole game up. A faithful solution needs interpolated in-between frames (see `TECHNICAL.md`, roadmap).
- First appearance of a visual effect may still stutter once while its shader is compiled (cached afterwards).

## Not available

- Nintendo Wi-Fi Connection: the official servers are closed. Plan: replace the DWC calls with a local PC-to-PC discovery and transport layer.
- Nintendo DS connectivity (Pokémon import, DS Battle Mode): needs the DS wireless link. Plan: import from a DS save file supplied by the player.
