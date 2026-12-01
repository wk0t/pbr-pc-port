"""Construit PBR-Launcher.exe (lanceur autonome, sans Python requis) et le dossier runtime\\ à côté.

L'exe est un programme Win32 natif compilé avec MinGW (launcher_main.c) qui embarque CPython :
il charge runtime\\python313.dll et exécute launcher\\pbr_launcher.pyw. Pas de PyInstaller : ses exe
(même chargeur recompilé, même en mode dossier) sont signalés par des antivirus heuristiques
(Bkav Pro W32.Malware, Panda Trj/GdSda) — voir docs/decisions.md.

Contenu du paquet (assemblé depuis l'installation Python utilisée pour lancer ce script) :
  racine : PBR-Launcher.exe, python313.dll, ucrtbase.dll, VCRUNTIME140.dll
  runtime\\ : DLLs\\ (*.pyd + DLL de support : libcrypto/libssl/libffi/zlib1, tcl86t/tk86t),
  Lib\\ (bibliothèque standard, allégée), _tcl_data/ _tk_data/ tcl8/ (Tcl/Tk), PYTHON-LICENSE.txt.

Usage :  py launcher\\package.py        (py = Python 3.13 avec Tcl/Tk, ex. python.org ou Store)
Le compilateur MinGW est trouvé via PBR_GCC, C:\\mingw64\\bin\\gcc.exe ou le PATH.
"""
import hashlib
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from pbr_core import VERSION   # version du portage (aussi affichée par le lanceur et dans les notes de release)
ROOT = os.path.dirname(HERE)
PY = sys.base_prefix                      # Python qui exécute ce script = celui embarqué
OUT_EXE = os.path.join(ROOT, "PBR-Launcher.exe")
RT = os.path.join(ROOT, "runtime")
WORK = os.path.join(ROOT, "build", "pyi")

LIB_EXCLUDE_DIRS = {"__pycache__", "site-packages", "idlelib", "turtledemo", "ensurepip", "venv", "test", "pydoc_data"}


def find_gcc():
    cands = [os.environ.get("PBR_GCC", ""), r"C:\mingw64\bin\gcc.exe", shutil.which("gcc") or ""]
    for c in cands:
        if c and os.path.isfile(c):
            return c
    sys.exit("Compilateur MinGW introuvable : définissez PBR_GCC ou installez C:\\mingw64.")


def run(cmd, **kw):
    print(" ".join(cmd))
    r = subprocess.run(cmd, cwd=ROOT, **kw)
    if r.returncode:
        sys.exit("échec (code %d) : %s" % (r.returncode, " ".join(cmd)))


def copy_tree(src, dst, skip_dirs=(), skip_ext=()):
    n = 0
    for r, ds, fs in os.walk(src):
        ds[:] = [d for d in ds if d not in skip_dirs]
        rel = os.path.relpath(r, src)
        out = os.path.join(dst, rel) if rel != "." else dst
        os.makedirs(out, exist_ok=True)
        for f in fs:
            if os.path.splitext(f)[1].lower() in skip_ext:
                continue
            shutil.copy2(os.path.join(r, f), os.path.join(out, f))
            n += 1
    return n


def make_bmp_ico(path, sizes=(32, 48)):
    """Icône ICO au format BMP (DIB 32 bpp), générée depuis l'icône du jeu.

    Format volontairement BMP et non PNG-compressé : une grosse ressource icône PNG dans .rsrc fait
    surgir des heuristiques antivirus (Gen:Variant.Barys / Win64/GenKryptik), et même une petite icône
    PNG reste un marqueur pour certains moteurs. Les tailles sont petites (32/48).
    """
    import struct
    from PIL import Image
    src = os.path.join(HERE, "assets", "icon.png")
    if not os.path.isfile(src):
        src = os.path.join(HERE, "assets", "pbr.ico")
    entries, datas = [], []
    for size in sizes:
        im = Image.open(src).convert("RGBA").resize((size, size), Image.LANCZOS)
        px = im.tobytes()
        rows = []
        for y in range(size - 1, -1, -1):
            row = bytearray()
            for x in range(size):
                r, g, b, a = px[(y * size + x) * 4:(y * size + x) * 4 + 4]
                row += bytes((b, g, r, a))
            rows.append(bytes(row))
        xor = b"".join(rows)
        and_mask = b"\x00" * (size * ((size + 31) // 32) * 4)
        bi = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, len(xor) + len(and_mask), 0, 0, 0, 0)
        datas.append(bi + xor + and_mask)
    off = 6 + 16 * len(sizes)
    hdr = struct.pack("<HHH", 0, 1, len(sizes))
    for size, dib in zip(sizes, datas):
        entries.append(struct.pack("<BBBBHHII", size, size, 0, 0, 1, 32, len(dib), off))
        off += len(dib)
    with open(path, "wb") as f:
        f.write(hdr + b"".join(entries) + b"".join(datas))


def build_exe(gcc):
    os.makedirs(WORK, exist_ok=True)
    inc = os.path.join(PY, "Include")
    # Pas de python313.lib au link : python313.dll est chargée par LoadLibrary dans launcher_main.c,
    # pour ne PAS apparaître dans la table d'imports (l'import python3x.dll déclenche l'heuristique
    # ESET Win64/GenKryptik_AGen sur VirusTotal — testé : exe avec import python313.dll = 1/68 ESET).
    # Icône de l'exe : PETITE (32/48) au format BMP, générée depuis l'icône du jeu.
    icon = os.path.join(WORK, "small_bmp.ico")
    try:
        make_bmp_ico(icon)
    except Exception as e:
        print("icône non générée (%s) : exe sans icône" % e)
        icon = ""
    rc = os.path.join(WORK, "version.rc")
    with open(rc, "w") as f:
        f.write(
            "VS_VERSION_INFO VERSIONINFO\n"
            " FILEVERSION %s\n PRODUCTVERSION %s\n FILEOS 0x40004\n FILETYPE 0x1\nBEGIN\n"
            "  BLOCK \"StringFileInfo\" BEGIN\n    BLOCK \"040904b0\" BEGIN\n"
            "      VALUE \"CompanyName\", \"wk0t\"\n"
            "      VALUE \"FileDescription\", \"PBR PC Port launcher\"\n"
            "      VALUE \"FileVersion\", \"%s\"\n"
            "      VALUE \"InternalName\", \"PBR-Launcher\"\n"
            "      VALUE \"OriginalFilename\", \"PBR-Launcher.exe\"\n"
            "      VALUE \"ProductName\", \"pbr-pc-port\"\n"
            "      VALUE \"ProductVersion\", \"%s\"\n"
            "      VALUE \"LegalCopyright\", \"Launcher code: see README. Game content is not included.\"\n"
            "    END\n  END\n"
            "  BLOCK \"VarFileInfo\" BEGIN\n    VALUE \"Translation\", 0x409, 0x4b0\n  END\n"
            "END\n" % (",".join(VERSION.split(".") + ["0"] * (4 - len(VERSION.split(".")))),
                       ",".join(VERSION.split(".") + ["0"] * (4 - len(VERSION.split(".")))), VERSION, VERSION))
        if icon:
            f.write('1 ICON "%s"\n' % icon.replace("\\", "\\\\"))
    windres = os.path.join(os.path.dirname(gcc), "windres.exe")
    res = os.path.join(WORK, "version.res")
    if os.path.isfile(windres):
        run([windres, rc, "-O", "coff", "-o", res])
    else:
        res = None
    obj = os.path.join(WORK, "launcher_main.o")
    run([gcc, "-O2", "-mwindows", "-c", os.path.join(HERE, "launcher_main.c"), "-I", inc, "-o", obj])
    # -s omis volontairement : un exe nu et dépouillé est une forme classique signalée par les heuristiques.
    cmd = [gcc, "-O2", "-mwindows", "-static-libgcc", obj, "-I", inc, "-o", OUT_EXE,
           "-lshell32", "-luser32"]
    if res:
        cmd.append(res)
    run(cmd)
    h = hashlib.sha256(open(OUT_EXE, "rb").read()).hexdigest()
    print("PBR-Launcher.exe : %d octets, SHA-256 %s" % (os.path.getsize(OUT_EXE), h))


def build_runtime():
    if os.path.isdir(RT):
        shutil.rmtree(RT)
    os.makedirs(RT)
    dlls = os.path.join(PY, "DLLs")
    # python313.dll à la racine du paquet (à côté de l'exe, comme python.exe) + runtime VC++ de Python (sans copier System32\ucrtbase.dll, composant OS Windows 10/11).
    shutil.copy2(os.path.join(PY, "python313.dll"), os.path.join(ROOT, "python313.dll"))
    for f in ("vcruntime140.dll", "vcruntime140_1.dll"):
        for base in (PY, os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32")):
            s = os.path.join(base, f)
            if os.path.isfile(s):
                shutil.copy2(s, os.path.join(ROOT, f))
                break
    stale_ucrt = os.path.join(ROOT, "ucrtbase.dll")
    if os.path.isfile(stale_ucrt):
        os.remove(stale_ucrt)
    # extensions et DLL de support dans runtime\DLLs (chargées par leur chemin complet)
    os.makedirs(os.path.join(RT, "DLLs"))
    for f in sorted(os.listdir(dlls)):
        if f.lower().endswith((".pyd", ".dll")) and f not in ("python.cat",):
            shutil.copy2(os.path.join(dlls, f), os.path.join(RT, "DLLs", f))
    # Tcl/Tk : scripts (mêmes noms que le paquet PyInstaller : _tcl_data, _tk_data, tcl8)
    tcl = os.path.join(PY, "tcl")
    copy_tree(os.path.join(tcl, "tcl8.6"), os.path.join(RT, "_tcl_data"), skip_dirs={"demos"})
    copy_tree(os.path.join(tcl, "tk8.6"), os.path.join(RT, "_tk_data"), skip_dirs={"demos"})
    copy_tree(os.path.join(tcl, "tcl8"), os.path.join(RT, "tcl8"))
    # bibliothèque standard Python, allégée
    n = copy_tree(os.path.join(PY, "Lib"), os.path.join(RT, "Lib"),
                  skip_dirs=LIB_EXCLUDE_DIRS, skip_ext=(".pyc", ".pyo"))
    shutil.copy2(os.path.join(PY, "LICENSE.txt"), os.path.join(RT, "PYTHON-LICENSE.txt"))
    total = sum(os.path.getsize(os.path.join(r, f)) for r, _, fs in os.walk(RT) for f in fs)
    print("runtime/ : %d fichiers, %.1f Mo (Lib allégée : %d fichiers)" % (
        sum(len(fs) for _, _, fs in os.walk(RT)), total / 1e6, n))


def main():
    if not os.path.isfile(os.path.join(PY, "Include", "Python.h")):
        sys.exit("Lancez ce script avec un Python complet (Include/Python.h présent), ex. : py launcher\\package.py")
    gcc = find_gcc()
    build_exe(gcc)
    build_runtime()
    print("Prêt : PBR-Launcher.exe + runtime\\ à la racine du projet.")


if __name__ == "__main__":
    main()
