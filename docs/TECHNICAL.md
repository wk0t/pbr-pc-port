# Technical overview

## Pipeline

1. **Disc** — `launcher/pbr_core.py` extracts your image with DolphinTool (or the built-in ISO extractor `launcher/wiidisc.py`, which needs the Wii common key that *you* provide) or uses an already extracted folder in place. Only RPBP01 revision 0 is accepted (`main.dol` SHA-1 check).
2. **Generation** — `python -m recomp.gen` reads `main.dol` and the upstream `symbols.txt`, decodes every PowerPC function (`recomp/ppc.py`, `recomp/lift.py`) and emits one C function per guest function into `build/recomp/gen/` (never published). Paired-single and floating-point semantics follow the PowerPC rounding rules; FMA contraction is disabled so `fmul`/`fadd` stay separate.
3. **Build** — `python -m recomp.build --opt=-O2 [--arch v3] [--pgo gen|use]` compiles the generated code with the runtime in `recomp/runtime/` (MinGW-w64, statically linked). `v3` targets x86-64-v3 (AVX2).
4. **Run** — `build/recomp/pbr_recomp_v3.exe --dol <disc>/sys/main.dol --files <disc>/files`.

5. **Launcher** — `launcher/pbr_launcher.pyw` (Tk) is packaged as `PBR-Launcher.exe` by `launcher/package.py`: a plain native Win32 executable (MinGW, `launcher/launcher_main.c`, ~160 KB, version info + icon) that embeds CPython 3.13 — `python313.dll` next to the exe, `runtime\DLLs` (extensions), `runtime\Lib` (standard library), `runtime\_tcl_data` / `_tk_data` / `tcl8` (Tcl/Tk) — and runs `launcher\pbr_launcher.pyw` from the package (`sys.frozen`). No self-extracting packer is used, so heuristic antivirus engines do not flag it (PyInstaller builds were flagged by Bkav Pro / Panda).

## Runtime (`recomp/runtime/`)

| File | Role |
| --- | --- |
| `ppc.h`, `ppc_rt.c` | guest memory (MEM1 24 MB + MEM2 64 MB mapped at fixed host offsets), helpers, time base (60.75 MHz, anchored to the console clock) |
| `hle_os.c` | OS threads as fibers, alarms, interrupts, scheduler |
| `hle_sys.c` | VI retrace, DVD (reads the extracted files), timing |
| `gx.c`, `gp_thread.c` | GX command FIFO parser, optional dedicated GPU thread |
| `gx_render.c` | GX → OpenGL 3.3: vertex transform and lighting on the CPU (bit-exact decoder), TEV combiner generated as GLSL (integer model), textures and TLUT decoding with a hashed cache invalidated like the hardware (`GXInvalidateTexAll`), EFB copies (lazy write-back with guard pages), fog, indirect textures, FSR 1 / NIS presentation, persistent shader binary cache |
| `ax_mixer.c`, `ax_aux.c`, `hle_audio.c`, `audio_out.c` | the game's AX library runs as is; the DSP command list is interpreted on the host (ADPCM, mixing, aux buses / reverb), output through waveOut |
| `hle_input.c` | KPAD/WPAD: mouse pointer, keyboard, gamepads (XInput + DirectInput fallback), remappable mapping `pbr-padmap.cfg`, `--padlist` |
| `hle_nand.c` | NAND file API on a host folder (`build/recomp/nand`), plus local `nwc24msg.cfg` synthesis under `--net` |
| `hle_misc.c` | system configuration (SC: language, sound mode, aspect ratio), IOS/NCD/IPC network emulation under `--net` |
| `hle_dwc.c` | Winsock2 UDP HLE for 29 DWC functions (LAN broadcast, localhost multi-instance `27900–27907`, `--net-peer` unicast) |
| `hle_ds.c` | Gen 4 DS `.sav`/`.dsv` (Diamond/Pearl/Platinum/HG/SS) virtual DS Copy Pokémon HLE (`WiFiMPDL` → `WiFiMP` → `pseudo:savedata/*`) |
| `menu.c`, `platform.c` | in-game settings menu (F1), window, VSync-locked 60 Hz presentation, screenshots |

## Determinism and tests

`--det` makes a run fully deterministic (fixed time base, GPU work on the CPU thread, separate NAND `build/recomp/nand_det`). Scenarios (`--auto file`) wait for on-screen text or reference thumbnails and play timed inputs; `recomp/tools/regress.py` compares SHA-256 hashes of captures with `golden.json`. Every optimisation is validated by identical captures.

## Debugging switches (environment variables)

`PBR_GXAUDIT=1` (GX features used), `PBR_DRAWTRACE=frame` + `PBR_TRACECAP=n` (every draw of a frame, texture units 0 and 1), `PBR_DRAWTRACE_READ=n` (trace the frame being drawn when the game reaches its n-th controller read, a stable marker in `--auto` scenarios), `PBR_PIXPROBE=texaddr` (EFB colour and depth at the centre of each draw using that texture, before and after: finds draws that are emitted but invisible), `PBR_MSGLOG=1` (window messages: focus and Alt+Tab problems), `PBR_DUMPMEM=prefix` with `--shot` (MEM1/MEM2 dump), `PBR_TEXDUMP_PNG=dir` (every distinct texture as a Dolphin-named PNG), `PBR_MODS=dir` / `PBR_NOMODS=1` (texture replacement folder), `PBR_TEXTRACE=addr`, `PBR_TEXDUMP=dir` (+ `PBR_TEXDUMPADDR=addr`), `PBR_COPYLOG=1`, `PBR_COPYDUMP=dir[:width]` + `PBR_COPYFROM=frame` (EFB copies), `PBR_XFBDUMP=dir`, `PBR_SEQLOG=1`, `PBR_PTRLOG=1` (pointer), `PBR_NOBATCH=1`, `PBR_TEVFLOAT=1`, `PBR_NOSHADERCACHE=1`, `PBR_GXTHREAD=0`, `--hostprof file` (host sampling profiler).

## Renderer notes (lessons)

- **Depth clamping.** GX saturates depth instead of clipping at the far plane. The game clears depth with a quad placed exactly on the far plane before the floating 3D HP gauge; without `GL_DEPTH_CLAMP` OpenGL clipped it (z/w = 1.0000001) and the gauge failed the depth test.
- **EFB copy formats are not texture formats.** Copy codes A8/R8/G8/B8 (7–10) are read back as I8 textures, RG8/GB8 (11–12) as IA8 (first channel in alpha). Codes 9 and 11 are depth copies only when the EFB pixel format is Z24 (as in Dolphin).
- **Wii physical addresses** keep the MEM2 bit (mask `0x1FFFFFFF`) for vertex arrays and display lists.
- **Mods.** `recomp/runtime/mods.c`: XXH64 (checked against the reference vectors) over the texture data and, for paletted formats, over the palette range actually used, as in Dolphin's naming; PNG through Windows WIC (no third-party library).

## Roadmap

1. **Above 60 fps (frame interpolation).** Keep the game at 60 Hz and render extra frames between two game frames by interpolating the position and projection matrices of matching draws (same display list, same vertex data), as RT64 does for N64 recompilations; fall back to the real frame when draws do not match. Needs a per-frame draw record, a matching pass and a second render of the scene per in-between frame.
2. **Implemented in v1.3.0 — Frame pacing with vertical sync.** `platform.c` / `gp_thread.c` / `hle_sys.c` detect 58–62 Hz displays and verify real `SwapBuffers` cadence to drive the 60 Hz VI retrace directly from VSync (1-frame pipeline) with automatic fallback if the driver disables VSync.
3. **Implemented in v1.3.0 — PC-to-PC online play over UDP.** `hle_dwc.c` + `hle_misc.c` answer NCD/IPC/NWC24 and replace 29 DWC functions with direct Winsock2 UDP (LAN broadcast, localhost multi-instance, `--net-peer IP[:PORT]`). Future work: WAN NAT traversal / friend-code roster sync.
4. **Implemented in v1.3.0 — Gen 4 DS save import.** `hle_ds.c` transparently drives PBR's own `WiFiMPDL` → `WiFiMP` → `pseudo:savedata/*` Copy Pokémon pipeline from a player-supplied 512 KB `.sav`/`.dsv` (Diamond/Pearl/Platinum/HG/SS).

## Known limits

See `STATUS.md`.
