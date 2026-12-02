# Technical overview

## Pipeline

1. **Disc** — `launcher/pbr_core.py` extracts your image (`.iso`, `.rvz`, `.wia`, `.gcz`, `.wbfs`, `.ciso`) with DolphinTool, auto-downloaded `nodtool` (SHA-256 verified), or the built-in ISO extractor `launcher/wiidisc.py`, or uses an already extracted folder in place. Only RPBP01 revision 0 is accepted (`main.dol` SHA-1 check).
2. **Generation** — `python -m recomp.gen` reads `main.dol` and the upstream `symbols.txt`, decodes every PowerPC function (`recomp/ppc.py`, `recomp/lift.py`) and emits one C function per guest function into `build/recomp/gen/` (never published). Paired-single and floating-point semantics follow the PowerPC rounding rules; FMA contraction is disabled so `fmul`/`fadd` stay separate.
3. **Build** — `python -m recomp.build --opt=-O2 [--arch v3] [--pgo gen|use]` compiles the generated code with the runtime in `recomp/runtime/` (MinGW-w64, statically linked; auto-downloaded if missing). `v3` targets x86-64-v3 (AVX2).
4. **Run** — `build/recomp/pbr_recomp_v3.exe --dol <disc>/sys/main.dol --files <disc>/files`.

5. **Launcher** — `launcher/pbr_launcher.pyw` (Tk, modern sidebar UI) is packaged as `PBR-Launcher.exe` by `launcher/package.py`: a plain native Win32 executable (MinGW, `launcher/launcher_main.c`, ~85 KB, version info + small BMP icon) that dynamically loads `python313.dll` via `LoadLibraryW` (`runtime\DLLs`, `runtime\Lib`, Tcl/Tk) and runs `launcher\pbr_launcher.pyw` with full Unicode path support (`sys.frozen`). No packer/PyInstaller/UPX is used, avoiding heuristic antivirus false positives.

## Runtime (`recomp/runtime/`)

| File | Role |
| --- | --- |
| `ppc.h`, `ppc_rt.c` | guest memory (MEM1 24 MB + MEM2 64 MB mapped at fixed host offsets), helpers, time base (60.75 MHz, anchored to the console clock) |
| `boot.c`, `hle.h` | UTF-8/Win32 Wide Unicode file & argv helpers (`pbr_fopen`, `pbr_mkdir`, `CommandLineToArgvW`), CLI flags, watchdog |
| `hle_os.c` | OS threads as fibers, alarms, interrupts, scheduler |
| `hle_sys.c` | VI retrace, DVD (reads extracted files), timing, F2 2× fast-forward |
| `gx.c`, `gp_thread.c` | GX command FIFO parser, optional dedicated GPU thread, > 60 FPS interpolated presentation loop |
| `gx_render.c`, `postfx_glsl.h` | GX → OpenGL 3.3: vertex transform & lighting on CPU, integer TEV GLSL, **hardware MSAA (2x/4x/8x)** on EFB, EFB copies (lazy write-back), fog, indirect textures, **FSR 1 / NIS / CAS / SGSR v1 / Temporal TSR**, **FXAA 3.11 / SMAA**, depth **SSAO**, **ACES / Reinhard / Pokétopia ToneMap**, Vibrance, **CRT**, **GPU Bidirectional Optical-Flow Frame Generation (> 60 FPS)**, persistent shader cache |
| `ax_mixer.c`, `ax_aux.c`, `hle_audio.c`, `audio_out.c` | the game's AX library runs as is; DSP command list interpreted on host (ADPCM, mixing, aux reverb), waveOut output |
| `hle_input.c` | KPAD/WPAD: mouse pointer, keyboard, gamepads 1–4 (XInput + DirectInput), **XInput rumble (`WPADControlMotor`)**, remappable `pbr-padmap.cfg`, `--padlist` |
| `mods.c`, `mods.h` | XXH64 texture replacement from folders (`mods/textures/`) **and `.otr`/`.o2r`/`.zip` archives** (Store + RFC1951 Deflate), Windows WIC PNG load & save (`F12` screenshots) |
| `hle_nand.c` | NAND file API on a host folder (`build/recomp/nand`), plus local `nwc24msg.cfg` synthesis under `--net` |
| `hle_misc.c` | system configuration (SC: language, sound mode, aspect ratio), IOS/NCD/IPC network emulation under `--net` |
| `hle_dwc.c` | Winsock2 UDP HLE for 29 DWC functions (LAN broadcast, localhost `27900–27907`, `--net-peer` unicast, 1.5 s keepalive, 12 s timeout) |
| `hle_ds.c` | Gen 4 DS `.sav`/`.dsv` (Diamond/Pearl/Platinum/HG/SS) virtual DS Copy Pokémon HLE (`WiFiMPDL` → `WiFiMP` → `pseudo:savedata/*`) |
| `menu.c`, `platform.c` | in-game settings menu (F1), F2 fast-forward, F3 Telemetry HUD, F12 PNG screenshots, window, VSync & high-refresh presentation |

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

1. **Implemented in v1.4.0 — Above 60 fps (GPU Bidirectional Optical-Flow Frame Generation).** `postfx_glsl.h` + `gx_render.c` + `gp_thread.c` keep Wii logic and audio locked at exact 60 Hz while estimating bidirectional motion vectors between consecutive XFB frames (with bilateral smoothing, static-HUD lock, and scene-cut detection) to synthesize intermediate frames at 90 / 120 / 144 / 165 / 240 / Monitor Hz / Unlimited.
2. **Implemented in v1.3.0 — Frame pacing with vertical sync.** `platform.c` / `gp_thread.c` / `hle_sys.c` detect 58–62 Hz displays and verify real `SwapBuffers` cadence to drive the 60 Hz VI retrace directly from VSync (1-frame pipeline) with automatic fallback if the driver disables VSync.
3. **Implemented in v1.3.0 / hardened in v1.4.0 — PC-to-PC online play over UDP.** `hle_dwc.c` + `hle_misc.c` answer NCD/IPC/NWC24 and replace 29 DWC functions with direct Winsock2 UDP (LAN broadcast, localhost multi-instance, `--net-peer IP[:PORT]`, 1.5 s keepalive, 12 s clean timeout). Future work: WAN NAT traversal / friend-code roster sync.
4. **Implemented in v1.3.0 / refined in v1.4.0 — Gen 4 DS save import.** `hle_ds.c` transparently drives PBR's own `WiFiMPDL` → `WiFiMP` → `pseudo:savedata/*` Copy Pokémon pipeline from a player-supplied 512 KB `.sav`/`.dsv` (Diamond/Pearl/Platinum/HG/SS), paired with a live save inspector in the launcher.

## Known limits

See `STATUS.md`.
