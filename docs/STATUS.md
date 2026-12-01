# Status

Verified on Windows 11 with an RTX 3060 Laptop GPU (development machine). No minimum configuration has been validated yet.

## Working

- Boot, title, file select (saves are language-locked: set the console language accordingly), Pokétopia menus, Battle Passes (custom, rental, friend), Storage, Profile and records, Shop, Colosseums, single battles from start to finish (deterministic test scenario plays a full battle to the victory screen) and 2v2 double battles (verified on an isolated 100 % save), saving and loading.
- Graphics: all GX features used by the game (fog, indirect textures, emboss, TEV compare modes, depth copies, EFB copies with format conversion, lines and points, mipmaps), FXAA 3.11 edge antialiasing, VSync-locked 60 Hz frame pacing (on 58–62 Hz monitors, with automatic timer fallback), 4:3 and native 16:9.
- Audio with the game's reverb, 60 fps in battle on the development machine.
- Mouse pointer, keyboard, and gamepads 1-4 = players 1-4: any controller recognized by Windows (XInput, or DirectInput with XInput deduplication and axis calibration), with a remappable button mapping (`pbr-padmap.cfg`, edited in the launcher's Gamepad tab; `--padlist` lists connected pads). Real pad play not yet verified on hardware.
- **PC-to-PC Wi-Fi battles over UDP (`--net`, `--net-port`, `--net-peer`)**: 29 DWC functions implemented in `recomp/runtime/hle_dwc.c` (LAN broadcast, localhost multi-instance `27900–27907`, direct unicast peer). Verified live with two simultaneous instances logging into Nintendo WFC, matching via `Battle with Someone` (Host AID 0 / Guest AID 1), exchanging Battle Passes (`1024 + 788` bytes), and synchronizing Pokémon selections live on the 2v2 Team Preview screen.
- **Gen 4 Nintendo DS `.sav`/`.dsv` Pokémon importer (`--ds-save`)**: supports 512 KB Diamond, Pearl, Platinum, HeartGold, and SoulSilver saves through the game's authentic **Storage → Copy Pokémon** menu (`recomp/runtime/hle_ds.c`). Verified live end-to-end on a fresh save (two consecutive full imports of `PLAYER_DATA`, `TEMOTI_POKE`, `TEMOTI_ITEM`, and `BOXDATA` 74,184 bytes through "Copy complete! OK" and unlocking "Check Storage").

## Known issues

- Release **v1.3.0** (1 Dec 2026): comprehensive codebase audit & zero-warning GCC runtime cleanup; wide-Unicode Win32 launcher (`launcher_main.c`, verified from accented install paths); launcher Avancé clipping, light-theme contrast, `pbr-padmap.cfg` separator, and Windows `extra_args` fixes; F1 menu full-4:3 dark backdrop, scrollbar bounds, and FXAA default fix; FXAA 3.11 upgrade; VSync-driven 60 Hz pacing; live PC-to-PC UDP Wi-Fi (`hle_dwc.c`); live Gen 4 DS `.sav`/`.dsv` Copy Pokémon importer (`hle_ds.c`); 0 GCC warnings, 24/24 launcher tests, 4:3 & 16:9 bit-identical regressions.
- Lucas and Dawn on a Battle Pass are framed on the legs. These models can only be put on a pass by cheating (they are not among the six selectable trainer styles), and the game has no portrait pose for them; every regular trainer is framed correctly (all 9 pages checked with a 100 % save). Not treated as a port bug.
- Fixed (28 Nov 2026): the floating 3D HP gauge under a Pokémon that is hit now appears with its name, as in the original game (depth clamping like GX hardware; 8-bit EFB copy formats mapped to I8/IA8 textures).
- Fixed (28 Nov 2026): after Alt+Tab or switching windows the game could not be brought back (a WM_MOUSELEAVE message storm when another window covered the game). Verified in fullscreen and windowed mode.
- Fixed (28 Nov 2026, v1.1.0): preparing the game from `PBR-Launcher.exe` opened one terminal window per compiled file.
- Release v1.2.0 (29 Nov 2026): native Win32 CPython launcher (`launcher/launcher_main.c`, built by `launcher/package.py`) replacing PyInstaller, reworked launcher UI and F1 menu.
- Frame rate above 60 fps: not available. The game advances one logic step per 60 Hz retrace; unlocking the frame rate speeds the whole game up. A faithful solution needs interpolated in-between frames (see `TECHNICAL.md`, roadmap).
- First appearance of a visual effect may still stutter once while its shader is compiled (cached afterwards).

## Not available

- Official Nintendo Wi-Fi Connection servers (shut down; PC-to-PC UDP is provided as a direct local/LAN/peer replacement; full battle over WAN and Friend Roster exchanges still need wider multi-PC testing).
- Live wireless Nintendo DS Battle Mode (requires the DS local wireless radio link; importing Pokémon from a DS save file is supported via `--ds-save`).
