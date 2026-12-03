"""Compile le C généré + le runtime avec MinGW-w64 (C:/mingw64) en parallèle.

Usage : python -m recomp.build [--opt -O1] [--jobs N] [--main chemin.c] [--exe sortie.exe]
"""
import argparse
import concurrent.futures as cf
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
import shutil
GCC = os.environ.get("PBR_GCC") or shutil.which("gcc") or r"C:\mingw64\bin\gcc.exe"   # MinGW-w64 x86-64 ; PBR_GCC pour forcer un chemin
TRACE = False
WATCH_ADDR = ""
READ_ADDR = ""
ARCH = ""


def compile_one(src, obj, opt, includes):
    if opt in ("-O2", "-O1") and os.path.basename(str(src)) in ("gx_render.c", "gx.c", "ax_mixer.c", "hle_fast.c", "hle_os.c", "gp_thread.c", "ppc_rt.c", "hle_sys.c"):
        opt = "-O3"   # code chaud du moteur graphique/audio/ordonnanceur : optimisation maximale
    cmd = [GCC, opt, "-w", "-pipe", "-fno-strict-aliasing", "-fno-math-errno", "-fomit-frame-pointer", "-c", str(src), "-o", str(obj)]
    if ARCH == "v3":
        # -ffp-contract=off : pas de fusion automatique mul+add en FMA. Le PowerPC arrondit fmul et fadd séparément (seuls fmadd & co.
        # sont fusionnés, traduits par fma() explicites) ; la contraction changeait les résultats selon l'intégration des fonctions.
        cmd += ["-march=x86-64-v3", "-ffp-contract=off"]
    if os.environ.get("PBR_CFLAGS"):
        cmd += os.environ["PBR_CFLAGS"].split()   # drapeaux supplementaires (ex. -DPBR_VERTCHECK)
    if TRACE:
        cmd.append("-DPPC_TRACE=1")
    if WATCH_ADDR:
        cmd.append(f"-DPPC_WATCH_ADDR={WATCH_ADDR}")
    if READ_ADDR:
        cmd.append(f"-DPPC_READ_ADDR={READ_ADDR}")
    for i in includes:
        cmd += ["-I", str(i)]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))   # pas de fenêtre de console par fichier (lanceur sans console)
    return src, r.returncode, r.stderr[-3000:]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--opt", default="-O1")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--gen", default=str(ROOT / "build" / "recomp" / "gen"))
    ap.add_argument("--obj", default=str(ROOT / "build" / "recomp" / "obj"))
    ap.add_argument("--main", default=str(ROOT / "recomp" / "runtime" / "boot.c"))
    ap.add_argument("--exe", default=str(ROOT / "build" / "recomp" / "pbr_recomp.exe"))
    ap.add_argument("--only", help="ne recompiler que ce fichier part (ex. part_000.c)")
    ap.add_argument("--arch", default="", help="v3 : x86-64-v3 (AVX2/FMA, ~2013+) dans obj_v3 -> pbr_recomp_v3.exe")
    ap.add_argument("--trace", action="store_true", help="trace d'entree de fonction (diagnostic)")
    ap.add_argument("--watch-read", default="", help="adresse (hex) dont on journalise les lectures 32 bits")
    ap.add_argument("--watch-write", default="", help="adresse (hex) dont on journalise les ecritures, ex. 0x8063F2E8")
    ap.add_argument("--pgo", choices=["gen", "use"], help="optimisation guidee par profil : gen = executable instrumente (build/recomp/pbr_pgogen.exe), "
                    "puis l'executer jusqu'au combat (--det --auto ... --shot N f --exit-after-shot), puis use = executable final optimise")
    args = ap.parse_args()
    global TRACE, WATCH_ADDR, READ_ADDR, ARCH
    ARCH = args.arch
    if ARCH == "v3" and args.obj == str(ROOT / "build" / "recomp" / "obj"):
        args.obj = str(ROOT / "build" / "recomp" / "obj_v3")
        if args.exe == str(ROOT / "build" / "recomp" / "pbr_recomp.exe"):
            args.exe = str(ROOT / "build" / "recomp" / "pbr_recomp_v3.exe")
    TRACE = args.trace
    WATCH_ADDR = args.watch_write
    READ_ADDR = args.watch_read
    if WATCH_ADDR or READ_ADDR:
        args.obj = str(ROOT / "build" / "recomp" / "obj_watch")
        args.exe = str(ROOT / "build" / "recomp" / "pbr_recomp_watch.exe")
    if args.trace and args.obj == str(ROOT / "build" / "recomp" / "obj"):
        args.obj = str(ROOT / "build" / "recomp" / "obj_trace")
        args.exe = str(ROOT / "build" / "recomp" / "pbr_recomp_trace.exe")
    if args.pgo:   # objets et profils (.gcda) dans un dossier dedie, commun aux deux etapes
        args.obj = str(ROOT / "build" / "recomp" / ("obj_pgo_v3" if ARCH == "v3" else "obj_pgo"))
        if args.pgo == "gen":
            os.environ["PBR_CFLAGS"] = (os.environ.get("PBR_CFLAGS", "") + " -fprofile-generate -fprofile-update=prefer-atomic -DPBR_PGO_GEN").strip()
            os.environ["PBR_LDFLAGS"] = (os.environ.get("PBR_LDFLAGS", "") + " -fprofile-generate").strip()
            args.exe = str(ROOT / "build" / "recomp" / "pbr_pgogen.exe")
        else:
            os.environ["PBR_CFLAGS"] = (os.environ.get("PBR_CFLAGS", "") + " -fprofile-use -fprofile-correction -Wno-missing-profile").strip()
        for o in Path(args.obj).glob("*.o"):   # changement de drapeaux : tout recompiler (les .gcda sont conserves)
            o.unlink()
    gen, obj = Path(args.gen), Path(args.obj)
    obj.mkdir(parents=True, exist_ok=True)
    runtime = ROOT / "recomp" / "runtime"
    # Copies de conflit d'un service de synchronisation (« x (# Edit conflict ... #).o ») : jamais produites par la compilation, à retirer.
    for p in list(obj.glob("*(#*#)*")) + list(runtime.glob("*(#*#)*")):
        print(f"copie de conflit supprimee : {p.name}")
        p.unlink()
    rt_headers = max(h.stat().st_mtime for h in runtime.glob("*.h"))   # tout en-tête du moteur (gx.h, menu.h...) recompile le moteur
    sources = [gen / s for s in (gen / "sources.txt").read_text().split()]
    sources += [p for p in sorted(runtime.glob("*.c")) if p.name != "test_main.c" and not (args.main != str(ROOT / "recomp" / "runtime" / "boot.c") and p.name == "boot.c")]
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
    # -static : libwinpthread/libgcc intégrées à l'exécutable. Sans cela, un gcc MSYS2/WinLibs produit un .exe qui exige
    # libwinpthread-1.dll et ne démarre que si le dossier de gcc est dans le PATH (cas du lanceur : erreur 0xC0000135).
    # Les DLL système (OpenGL32, GDI32, WINMM, CRT universelle) restent liées dynamiquement.
    # Dossier synchronisé (OneDrive, Proton Drive...) : un objet peut être vidé ou remplacé par une copie de conflit juste après sa
    # compilation. On recompile alors les objets vides et on retente l'édition de liens une fois.
    for attempt in range(2):
        bad = [s for s, o in zip(sources, objs) if not o.exists() or o.stat().st_size == 0]
        for s in bad:
            print(f"objet vide ou absent, recompilation : {s.name}")
            if compile_one(s, obj / (s.stem + ".o"), args.opt, includes)[1]:
                return 1
        ldx = os.environ.get("PBR_LDFLAGS", "").split()   # drapeaux d'édition de liens supplémentaires (ex. -fprofile-generate)
        # Fichier réponse (@link.rsp) : évite la limite Windows de 32 Ko sur la ligne de commande dans les dossiers profonds (ex. AppData\Local\RecompLauncher\...).
        rsp = obj / "link.rsp"
        rsp.write_text("\n".join('"' + str(o).replace("\\", "/") + '"' for o in objs) + "\n", encoding="utf-8")
        r = subprocess.run([GCC, "-static", "-o", args.exe, "@" + str(rsp), "-lm", "-lwinmm", "-lopengl32", "-lgdi32", "-luser32", "-lshell32", "-lwindowscodecs", "-lole32", "-luuid", "-ldxguid", "-ldinput8", "-lws2_32"] + ldx, capture_output=True, text=True, encoding="utf-8", errors="replace", creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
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
