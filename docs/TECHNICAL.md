# Technical overview

## Pipeline

1. **Disc** — `launcher/pbr_core.py` extracts your image with DolphinTool (or the built-in ISO extractor `launcher/wiidisc.py`, which needs the Wii common key that *you* provide) or uses an already extracted folder in place. Only RPBP01 revision 0 is accepted (`main.dol` SHA-1 check).
2. **Generation** — `python -m recomp.gen` reads `main.dol` and the upstream `symbols.txt`, decodes every PowerPC function (`recomp/ppc.py`, `recomp/lift.py`) and emits one C function per guest function into `build/recomp/gen/` (never published). Paired-single and floating-point semantics follow the PowerPC rounding rules; FMA contraction is disabled so `fmul`/`fadd` stay separate.
3. **Build** — `python -m recomp.build --opt=-O2 [--arch v3] [--pgo gen|use]` compiles the generated code with the runtime in `recomp/runtime/` (MinGW-w64, statically linked). `v3` targets x86-64-v3 (AVX2).
4. **Run** — `build/recomp/pbr_recomp_v3.exe --dol <disc>/sys/main.dol --files <disc>/files`.

## Runtime (`recomp/runtime/`)

| File | Role |
| --- | --- |
| `ppc.h`, `ppc_rt.c` | guest memory (MEM1 24 MB + MEM2 64 MB mapped at fixed host offsets), helpers, time base (60.75 MHz, anchored to the console clock) |
| `hle_os.c` | OS threads as fibers, alarms, interrupts, scheduler |
| `hle_sys.c` | VI retrace, DVD (reads the extracted files), timing |
| `gx.c`, `gp_thread.c` | GX command FIFO parser, optional dedicated GPU thread |
| `gx_render.c` | GX → OpenGL 3.3: vertex transform and lighting on the CPU (bit-exact decoder), TEV combiner generated as GLSL (integer model), textures and TLUT decoding with a hashed cache invalidated like the hardware (`GXInvalidateTexAll`), EFB copies (lazy write-back with guard pages), fog, indirect textures, FSR 1 / NIS presentation, persistent shader binary cache |
| `ax_mixer.c`, `ax_aux.c`, `hle_audio.c`, `audio_out.c` | the game's AX library runs as is; the DSP command list is interpreted on the host (ADPCM, mixing, aux buses / reverb), output through waveOut |
| `hle_input.c` | KPAD/WPAD: mouse pointer, keyboard, XInput |
| `hle_nand.c` | NAND file API on a host folder (`build/recomp/nand`) |
| `hle_misc.c` | system configuration (SC: language, sound mode, aspect ratio), IOS stubs |
| `menu.c`, `platform.c` | in-game settings menu, window, presentation, screenshots |

## Determinism and tests

`--det` makes a run fully deterministic (fixed time base, GPU work on the CPU thread, separate NAND `build/recomp/nand_det`). Scenarios (`--auto file`) wait for on-screen text or reference thumbnails and play timed inputs; `recomp/tools/regress.py` compares SHA-256 hashes of captures with `golden.json`. Every optimisation is validated by identical captures.

## Debugging switches (environment variables)

`PBR_GXAUDIT=1` (GX features used), `PBR_DRAWTRACE=frame` + `PBR_TRACECAP=n` (every draw of a frame), `PBR_TEXTRACE=addr`, `PBR_TEXDUMP=dir` (+ `PBR_TEXDUMPADDR=addr`), `PBR_COPYLOG=1`, `PBR_COPYDUMP=dir[:width]` + `PBR_COPYFROM=frame` (EFB copies), `PBR_XFBDUMP=dir`, `PBR_SEQLOG=1`, `PBR_PTRLOG=1` (pointer), `PBR_NOBATCH=1`, `PBR_TEVFLOAT=1`, `PBR_NOSHADERCACHE=1`, `PBR_GXTHREAD=0`, `--hostprof file` (host sampling profiler).

## Known limits

See `STATUS.md`.
