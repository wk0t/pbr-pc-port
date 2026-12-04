"""Compile le C généré + le runtime en parallèle (Windows MinGW-w64, Linux GCC/Clang + SDL2, macOS Clang + SDL2).

Usage : python -m recomp.build [--opt -O2] [--jobs N] [--arch v3] [--main chemin.c] [--exe sortie]
"""
import argparse
import concurrent.futures as cf
import os
import platform as _plat
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
IS_WIN = sys.platform.startswith("win")
IS_MAC = sys.platform == "darwin"
IS_LINUX = sys.platform.startswith("linux")

def _find_compiler():
    env_gcc = os.environ.get("PBR_GCC", "").strip().strip('"')
    if env_gcc:
        if os.path.isfile(env_gcc):
            return env_gcc
        if os.path.isdir(env_gcc):
            for sub in (("gcc.exe",), ("bin", "gcc.exe"), ("mingw64", "bin", "gcc.exe")) if IS_WIN else (("gcc",), ("bin", "gcc"), ("clang",), ("bin", "clang")):
                cand = os.path.join(env_gcc, *sub)
                if os.path.isfile(cand):
                    return cand
    if IS_WIN:
        try:
            sys.path.insert(0, str(ROOT / "launcher"))
            import pbr_core as _core
            found = _core.find_gcc()
            if found:
                return found
        except Exception:
            pass
        return shutil.which("gcc") or r"C:\mingw64\bin\gcc.exe"
    if IS_MAC:
        return shutil.which("clang") or shutil.which("gcc") or "clang"
    return shutil.which("gcc") or shutil.which("clang") or "gcc"


GCC = _find_compiler()
if IS_WIN and GCC and os.path.isfile(GCC):
    _gdir = os.path.dirname(os.path.abspath(GCC))
    if _gdir.lower() not in os.environ.get("PATH", "").lower():
        os.environ["PATH"] = _gdir + os.pathsep + os.environ.get("PATH", "")

TRACE = False
WATCH_ADDR = ""
READ_ADDR = ""
ARCH = ""
EXTRA_SDL_CFLAGS = []
EXTRA_SDL_LIBS = []


def _probe_sdl2():
    if IS_WIN:
        return [], []
    cfg = shutil.which("sdl2-config")
    if cfg:
        cf_r = subprocess.run([cfg, "--cflags"], capture_output=True, text=True)
        ld_r = subprocess.run([cfg, "--libs"], capture_output=True, text=True)
        if cf_r.returncode == 0 and ld_r.returncode == 0:
            return cf_r.stdout.split(), ld_r.stdout.split()
    pc = shutil.which("pkg-config")
    if pc:
        cf_r = subprocess.run([pc, "--cflags", "sdl2"], capture_output=True, text=True)
        ld_r = subprocess.run([pc, "--libs", "sdl2"], capture_output=True, text=True)
        if cf_r.returncode == 0 and ld_r.returncode == 0:
            return cf_r.stdout.split(), ld_r.stdout.split()
    if IS_MAC:
        for base in ("/opt/homebrew", "/usr/local"):
            inc = Path(base) / "include" / "SDL2"
            if inc.exists():
                return [f"-I{inc}"], [f"-L{base}/lib", "-lSDL2"]
    return ["-I/usr/include/SDL2"], ["-lSDL2"]


def compile_one(src, obj, opt, includes):
    base = os.path.basename(str(src))
    if base.endswith(".S"):
        cmd = [GCC, "-c", str(src), "-o", str(obj)]
        r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace",
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        return src, r.returncode, r.stderr[-3000:]
    hot = base in ("gx_render.c", "gx.c", "ax_mixer.c", "hle_fast.c", "hle_os.c", "gp_thread.c", "ppc_rt.c", "hle_sys.c", "hle_audio.c")
    if opt in ("-O2", "-O1") and hot:
        opt = "-O3"
    cmd = [GCC, opt, "-w", "-pipe", "-fno-strict-aliasing", "-fno-math-errno", "-fomit-frame-pointer", "-c", str(src), "-o", str(obj)]
    if ARCH == "v3" and _plat.machine().lower() in ("amd64", "x86_64"):
        # -ffp-contract=off : pas de fusion automatique mul+add en FMA (fidélité PowerPC exacte).
        cmd += ["-march=x86-64-v3", "-ffp-contract=off"]
    if EXTRA_SDL_CFLAGS:
        cmd += EXTRA_SDL_CFLAGS
    if os.environ.get("PBR_CFLAGS"):
        cmd += os.environ["PBR_CFLAGS"].split()
    if TRACE:
        cmd.append("-DPPC_TRACE=1")
    if WATCH_ADDR:
        cmd.append(f"-DPPC_WATCH_ADDR={WATCH_ADDR}")
    if READ_ADDR:
        cmd.append(f"-DPPC_READ_ADDR={READ_ADDR}")
    for i in includes:
        cmd += ["-I", str(i)]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace",
                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    return src, r.returncode, r.stderr[-3000:]


def main():
    default_exe = "pbr_recomp.exe" if IS_WIN else "pbr_recomp"
    default_exe_v3 = "pbr_recomp_v3.exe" if IS_WIN else "pbr_recomp_v3"
    ap = argparse.ArgumentParser()
    ap.add_argument("--opt", default="-O1")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--gen", default=str(ROOT / "build" / "recomp" / "gen"))
    ap.add_argument("--obj", default=str(ROOT / "build" / "recomp" / "obj"))
    ap.add_argument("--main", default=str(ROOT / "recomp" / "runtime" / "boot.c"))
    ap.add_argument("--exe", default=str(ROOT / "build" / "recomp" / default_exe))
    ap.add_argument("--only", help="ne recompiler que ce fichier part (ex. part_000.c)")
    ap.add_argument("--arch", default="", help="v3 : x86-64-v3 (AVX2/FMA, ~2013+) dans obj_v3 -> pbr_recomp_v3")
    ap.add_argument("--trace", action="store_true", help="trace d'entree de fonction (diagnostic)")
    ap.add_argument("--watch-read", default="", help="adresse (hex) dont on journalise les lectures 32 bits")
    ap.add_argument("--watch-write", default="", help="adresse (hex) dont on journalise les ecritures, ex. 0x8063F2E8")
    ap.add_argument("--pgo", choices=["gen", "use"], help="optimisation guidee par profil")
    args = ap.parse_args()
    global TRACE, WATCH_ADDR, READ_ADDR, ARCH, EXTRA_SDL_CFLAGS, EXTRA_SDL_LIBS
    ARCH = args.arch
    EXTRA_SDL_CFLAGS, EXTRA_SDL_LIBS = _probe_sdl2()
    if ARCH == "v3" and args.obj == str(ROOT / "build" / "recomp" / "obj"):
        args.obj = str(ROOT / "build" / "recomp" / "obj_v3")
        if args.exe == str(ROOT / "build" / "recomp" / default_exe):
            args.exe = str(ROOT / "build" / "recomp" / default_exe_v3)
    TRACE = args.trace
    WATCH_ADDR = args.watch_write
    READ_ADDR = args.watch_read
    if WATCH_ADDR or READ_ADDR:
        args.obj = str(ROOT / "build" / "recomp" / "obj_watch")
        args.exe = str(ROOT / "build" / "recomp" / ("pbr_recomp_watch.exe" if IS_WIN else "pbr_recomp_watch"))
    if args.trace and args.obj == str(ROOT / "build" / "recomp" / "obj"):
        args.obj = str(ROOT / "build" / "recomp" / "obj_trace")
        args.exe = str(ROOT / "build" / "recomp" / ("pbr_recomp_trace.exe" if IS_WIN else "pbr_recomp_trace"))
    if args.pgo:
        args.obj = str(ROOT / "build" / "recomp" / ("obj_pgo_v3" if ARCH == "v3" else "obj_pgo"))
        if args.pgo == "gen":
            os.environ["PBR_CFLAGS"] = (os.environ.get("PBR_CFLAGS", "") + " -fprofile-generate -fprofile-update=prefer-atomic -DPBR_PGO_GEN").strip()
            os.environ["PBR_LDFLAGS"] = (os.environ.get("PBR_LDFLAGS", "") + " -fprofile-generate").strip()
            args.exe = str(ROOT / "build" / "recomp" / ("pbr_pgogen.exe" if IS_WIN else "pbr_pgogen"))
        else:
            os.environ["PBR_CFLAGS"] = (os.environ.get("PBR_CFLAGS", "") + " -fprofile-use -fprofile-correction -Wno-missing-profile").strip()
        for o in Path(args.obj).glob("*.o"):
            o.unlink()
    gen, obj = Path(args.gen), Path(args.obj)
    obj.mkdir(parents=True, exist_ok=True)
    runtime = ROOT / "recomp" / "runtime"
    for p in list(obj.glob("*(#*#)*")) + list(runtime.glob("*(#*#)*")):
        print(f"copie de conflit supprimee : {p.name}")
        p.unlink()
    rt_headers = max(h.stat().st_mtime for h in runtime.glob("*.h"))
    sources = [gen / s for s in (gen / "sources.txt").read_text().split()]
    win_only = {"platform.c", "audio_out.c"}
    posix_only = {"platform_sdl.c", "audio_sdl.c", "fiber_posix.c"}
    skip = posix_only if IS_WIN else win_only
    for p in sorted(runtime.glob("*.c")):
        if p.name == "test_main.c" or p.name in skip:
            continue
        if args.main != str(runtime / "boot.c") and p.name == "boot.c":
            continue
        sources.append(p)
    if not IS_WIN and (runtime / "fiber_asm.S").exists():
        sources.append(runtime / "fiber_asm.S")
    if args.main != str(runtime / "boot.c"):
        sources.append(Path(args.main))
    if args.only:
        sources = [s for s in sources if s.name == args.only]
    includes = [runtime, gen]
    t0 = time.time()
    objs, fails = [], 0
    with cf.ThreadPoolExecutor(args.jobs) as pool:
        futs = []
        for s in sources:
            o = obj / (s.stem + ".o")
            objs.append(o)
            deps = max(s.stat().st_mtime, (runtime / "ppc.h").stat().st_mtime, (gen / "fns.h").stat().st_mtime if (gen / "fns.h").exists() and s.parent == gen else 0)
            if s.parent == runtime:
                deps = max(s.stat().st_mtime, rt_headers)
            if o.exists() and o.stat().st_size > 0 and o.stat().st_mtime > deps and not args.only:
                continue
            futs.append(pool.submit(compile_one, s, o, args.opt, includes))
        for fu in cf.as_completed(futs):
            src, rc, err = fu.result()
            if rc:
                fails += 1
                print(f"ECHEC {src.name}:\n{err}")
    print(f"compilation: {len(sources)} fichiers, {fails} echecs, {time.time() - t0:.1f}s")
    if fails or args.only:
        return 1 if fails else 0
    t1 = time.time()
    for attempt in range(2):
        bad = [s for s, o in zip(sources, objs) if not o.exists() or o.stat().st_size == 0]
        for s in bad:
            print(f"objet vide ou absent, recompilation : {s.name}")
            if compile_one(s, obj / (s.stem + ".o"), args.opt, includes)[1]:
                return 1
        ldx = os.environ.get("PBR_LDFLAGS", "").split()
        rsp = obj / "link.rsp"
        rsp.write_text("\n".join('"' + str(o).replace("\\", "/") + '"' for o in objs) + "\n", encoding="utf-8")
        if IS_WIN:
            link_cmd = [GCC, "-static", "-o", args.exe, "@" + str(rsp),
                        "-lm", "-lwinmm", "-lopengl32", "-lgdi32", "-luser32", "-lshell32",
                        "-lwindowscodecs", "-lole32", "-luuid", "-ldxguid", "-ldinput8", "-lws2_32"] + ldx
        elif IS_MAC:
            link_cmd = [GCC, "-o", args.exe] + [str(o) for o in objs] + EXTRA_SDL_LIBS + ["-framework", "OpenGL", "-lpthread", "-lm"] + ldx
        else:
            link_cmd = [GCC, "-o", args.exe, "@" + str(rsp)] + EXTRA_SDL_LIBS + ["-lGL", "-lpthread", "-ldl", "-lm"] + ldx
        r = subprocess.run(link_cmd, capture_output=True, text=True, encoding="utf-8", errors="replace",
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        if not r.returncode:
            break
        if attempt:
            print(r.stderr[-3000:])
            return 1
        print("edition de liens echouee, nouvelle tentative (dossier synchronise ?)")
        for p in obj.glob("*(#*#)*"):
            p.unlink()
    print(f"edition de liens: {time.time() - t1:.1f}s -> {args.exe}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
