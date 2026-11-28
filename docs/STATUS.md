# Status

Verified on Windows 11 with an RTX 3060 Laptop GPU (development machine). No minimum configuration has been validated yet.

## Working

- Boot, title, file select (saves are language-locked: set the console language accordingly), Pokétopia menus, Battle Passes (custom, rental, friend), Storage, Profile and records, Shop, Colosseums, single battles from start to finish (deterministic test scenario plays a full battle to the victory screen), saving and loading.
- Graphics: all GX features used by the game (fog, indirect textures, emboss, TEV compare modes, depth copies, EFB copies with format conversion, lines and points, mipmaps), 4:3 and native 16:9.
- Audio with the game's reverb, 60 fps in battle on the development machine.
- Mouse pointer, keyboard, XInput pads (real multi-pad play not yet verified on hardware).

## Known issues

- Lucas and Dawn's Battle Pass portraits are framed on the legs (their skeleton is not animated when the portrait is rendered; other trainers are correct).
- Fixed (28 Nov 2026): the floating 3D HP gauge under a Pokémon that is hit now appears with its name, as in the original game (depth clamping like GX hardware; 8-bit EFB copy formats mapped to I8/IA8 textures).
- First appearance of a visual effect may still stutter once while its shader is compiled (cached afterwards).

## Not available

- Nintendo Wi-Fi Connection: the official servers are closed. Plan: replace the DWC calls with a local PC-to-PC discovery and transport layer.
- Nintendo DS connectivity (Pokémon import, DS Battle Mode): needs the DS wireless link. Plan: import from a DS save file supplied by the player.
- Fixed (28 Nov 2026): after Alt+Tab or switching windows the game could not be brought back (a WM_MOUSELEAVE message storm when another window covered the game). Verified in fullscreen and windowed mode.
