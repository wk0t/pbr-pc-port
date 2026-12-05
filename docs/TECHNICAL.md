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
| `ppc.h`, `ppc_rt.c` | guest memory (512 MB reserved, 89 MB real Wii MEM1/MEM2/LC/HW committed upfront + 64 KB VEH demand-commit fallback), right-sized `ppc_table`, fast direct RAM helpers (`rd*_ram`/`wr*_ram`), time base (60.75 MHz) |
| `pal.h`, `fiber_asm.S`, `fiber_posix.c` | lightweight Platform Abstraction Layer (`pbr_rdtsc`, sleep/yield/pause) and x86_64 SysV + aarch64 AAPCS64 assembly fiber switcher for Linux/macOS/Android |
| `boot.c`, `hle.h` | UTF-8/Win32 Wide Unicode file & argv helpers (`pbr_fopen`, `pbr_mkdir`, `CommandLineToArgvW`), 54 CLI/config flags, MMCSS `"Games"`, watchdog |
| `hle_os.c`, `hle_fast.c` | OS threads as fibers (Win32 Fibers or `fiber_asm.S`), alarms, interrupts, scheduler + bit-exact native C HLEs (`memcpy`/`memset`/string/cache/PSMTX/PSVEC/GXProject/GXLoadMtx/LightObj/`AXFXReverbHiExpCallback`) |
| `hle_sys.c` | VI retrace, DVD (reads extracted files), timing, configurable F2 fast-forward (2x/3x/4x/Unlimited), clean `OSReturnToMenu`/`OSRestart`/`OSShutdownSystem` |
| `gx.c`, `gp_thread.c` | fast inline GX command FIFO parser (`gx_wgpipe_bytes`), dedicated GPU thread (MMCSS `"Games"`), low-latency GPU sync, > 60 FPS interpolated presentation loop |
| `gx_render.c`, `postfx_glsl.h` | GX → OpenGL 3.3 / GLES 3.2: CPU vertex transform & lighting, integer TEV GLSL, AVX2 `hash_mem`, hardware MSAA (2x/4x/8x), EFB copies, fog, indirect textures, **FSR 1 / NIS / CAS / SGSR v1 / Temporal TSR / Lanczos-3**, **FXAA 3.11 / SMAA**, **SSAO**, **3-pass Bloom**, **Debanding**, **ACES/Reinhard/Pokétopia ToneMap**, **Colorblind LMS**, **Vignette/Film Grain**, **CRT**, **GPU Optical-Flow Frame Generation (> 60 FPS)**, persistent shader cache |
| `ax_mixer.c`, `ax_aux.c`, `hle_audio.c`, `audio_out.c`, `audio_sdl.c` | game AX library + host DSP mixer (ADPCM, native float reverb on async aux thread), waveOut (Windows) or SDL2 (POSIX/Android) output with latency buffer, Mid/Side stereo width & soft peak limiter |
| `hle_input.c` | KPAD/WPAD (including full HOME/Options sync/speaker/motor/info HLE): mouse pointer, keyboard, gamepads 1–4 (XInput + DirectInput / SDL2), adjustable rumble strength, right-stick sensitivity, deadzone, invert Y, remappable `pbr-padmap.cfg`, `--padlist` |
| `mods.c`, `mods.h` | XXH64 texture replacement from folders (`mods/textures/`) and `.otr`/`.o2r`/`.zip` archives (Store + RFC1951 Deflate), Windows WIC / portable pure-C PNG codec (`F12` screenshots) |
| `hle_nand.c`, `hle_misc.c`, `hle_dwc.c`, `hle_ds.c` | NAND host storage, SC/IOS/NCD/IPC emulation, Winsock2/BSD UDP DWC multiplayer (29 functions), Gen 4 DS `.sav`/`.dsv` Copy Pokémon HLE |
| `menu.c`, `platform.c`, `platform_sdl.c` | redesigned 7-tab in-game F1 menu (GDI ClearType on Windows, built-in 5×7 font on POSIX/Android), 60-frame frametime graph HUD, toasts, Per-Monitor DPI v2, Dark Title Bar, multi-monitor fullscreen, `ClipCursor`, VSync & high-refresh presentation |

## Determinism and tests

`--det` makes a run fully deterministic (fixed time base, GPU work on the CPU thread, separate NAND `build/recomp/nand_det`). Scenarios (`--auto file`) wait for on-screen text or reference thumbnails and play timed inputs; `recomp/tools/regress.py` compares SHA-256 hashes of captures with `golden.json`. Every optimisation is validated by identical captures.

## Debugging switches (environment variables)

`PBR_GXAUDIT=1` (GX features used), `PBR_DRAWTRACE=frame` + `PBR_TRACECAP=n` (every draw of a frame, texture units 0 and 1), `PBR_DRAWTRACE_READ=n` (trace the frame being drawn when the game reaches its n-th controller read, a stable marker in `--auto` scenarios), `PBR_PIXPROBE=texaddr` (EFB colour and depth at the centre of each draw using that texture, before and after: finds draws that are emitted but invisible), `PBR_MSGLOG=1` (window messages: focus and Alt+Tab problems), `PBR_DUMPMEM=prefix` with `--shot` (MEM1/MEM2 dump), `PBR_TEXDUMP_PNG=dir` (every distinct texture as a Dolphin-named PNG), `PBR_MODS=dir` / `PBR_NOMODS=1` (texture replacement folder), `PBR_TEXTRACE=addr`, `PBR_TEXDUMP=dir` (+ `PBR_TEXDUMPADDR=addr`), `PBR_COPYLOG=1`, `PBR_COPYDUMP=dir[:width]` + `PBR_COPYFROM=frame` (EFB copies), `PBR_XFBDUMP=dir`, `PBR_SEQLOG=1`, `PBR_PTRLOG=1` (pointer), `PBR_NOBATCH=1`, `PBR_TEVFLOAT=1`, `PBR_NOSHADERCACHE=1`, `PBR_GXTHREAD=0`, `--hostprof file` (host sampling profiler).

## Renderer notes (lessons)

- **Memory & texture cache discipline (v1.6.1).** `ppc_rt.c` reserves 512 MB (`MEM_RESERVE`) and commits only the 4 real Wii physical regions (~89 MB) with a 64 KB VEH demand-commit fallback; `hle_os.c` uses `CreateFiberEx` (256 KB/64 KB initial commit) and immediately frees fibers on exit/join/cancel; `gx_render.c` bounds cached textures to `128 MB` / `2,048` entries via frame-LRU (`tex_evict_lru`), reuses GL texture storage in `efb_copy()` and `find_texture()` (`glTexSubImage2D`) to stop per-frame texture orphaning, shares a single `post_copy_tex` across post-FX passes, and never fabricates mipmaps on non-mipmapped `CLAMP_TO_EDGE`, NPOT, or `< 64×64` textures (preventing border/flipbook bleed on Poliwhirl and legacy N64/GC-era Pokémon models while keeping 16× anisotropic filtering on repeating world/arena textures).
- **Canonical TEV keys & cache safety (v1.6).** Hashing raw BP registers caused unused stage/fog/indirect/swap registers to multiply identical shaders over multi-hour sessions until hitting the cache cap (`8192`). Canonicalizing the key (`PBRSHC2|`) cuts shaders by **88.2%** (`692 → 82` over a full battle), backed by `4,096` slots + LRU eviction (`prog_evict_old`) and leak-free deferred texture purging (`tex_purge`, `4,096` hard cap / `2,048` LRU soft limit).
- **Wii AX DSP `ZeroBuffer` wrap (v1.6).** `nw4r::snd::detail::AxVoice::IsPlayFinished()` does not check `pb.state == 0`; it checks exclusively whether `pb.addr.currentAddress` (`pb + 0x7A`) has wrapped into `ZeroBuffer` (`pb + 0x72`, `loop_addr`). Real Wii AX DSP microcode always sets `cur = lp` when `cur >= end` even for non-looping voices (`loop == 0`); matching that behavior restores multi-clip announcer commentary and eliminates battle audio wait timeouts.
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
