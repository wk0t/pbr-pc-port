"""Logique du lanceur (sans interface) : image du disque -> extraction -> génération du C -> compilation -> lancement.

Rien de ce qui provient du disque de l'utilisateur n'est distribué : l'extraction, le code C généré et les exécutables sont produits sur la
machine de l'utilisateur, à partir de SON image, dans le dossier du projet (game/, build/ : ignorés par Git).
"""
import contextlib
import glob
import hashlib
import importlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.request

# Exécutable PyInstaller : le code est extrait dans un dossier temporaire ; la configuration, les journaux et les images restent dans
# launcher/ à côté de PBR-Launcher.exe (racine du projet).
HERE = os.path.join(os.path.dirname(sys.executable), "launcher") if getattr(sys, "frozen", False) else os.path.dirname(os.path.abspath(__file__))
ROOT = os.environ.get("PBR_ROOT") or (os.path.dirname(sys.executable) if getattr(sys, "frozen", False) else os.path.dirname(HERE))
GAME_DIR = os.environ.get("PBR_GAME_DIR") or os.path.join(ROOT, "game")   # disque extrait (sys/ + files/)
BUILD_DIR = os.path.join(ROOT, "build", "recomp")
CONFIG = os.path.join(HERE, "config.json")                              # réglages du lanceur (chemins d'outils, image)
SETTINGS = os.path.join(ROOT, "pbr-settings.cfg")                       # réglages du jeu, partagés avec le menu en jeu
PADMAP = os.path.join(ROOT, "pbr-padmap.cfg")                           # mapping manettes, lu par le jeu (recomp/runtime/hle_input.c)
PAD_ACTIONS = ["A", "B", "ONE", "TWO", "PLUS", "MINUS", "UP", "DOWN", "LEFT", "RIGHT", "HOME"]
PAD_ACTION_LABELS = {"A": "A", "B": "B", "ONE": "1", "TWO": "2", "PLUS": "+", "MINUS": "-",
                     "UP": "Croix haut", "DOWN": "Croix bas", "LEFT": "Croix gauche", "RIGHT": "Croix droite", "HOME": "HOME"}
# sources par défaut (manette XInput standard) : A = bouton 13 + gâchette droite, etc.
PAD_DEFAULTS = {"A": ["btn12", "rt"], "B": ["btn13", "lt"], "ONE": ["btn14"], "TWO": ["btn15"],
                "PLUS": ["btn4"], "MINUS": ["btn5"], "UP": ["pov0"], "DOWN": ["pov4"],
                "LEFT": ["pov6"], "RIGHT": ["pov2"], "HOME": ["btn10"]}
# sources proposées dans l'interface : (libellé, source)
PAD_SOURCES = ([("Aucun", "none")]
               + [("Bouton %d" % (i + 1), "btn%d" % i) for i in range(32)]
               + [("Croix (POV) %s" % n, "pov%d" % i) for i, n in enumerate(
                   ["haut", "haut-droite", "droite", "bas-droite", "bas", "bas-gauche", "gauche", "haut-gauche"])]
               + [("Axe %s %s" % (a, d), "axis%d%s" % (i, d)) for i, a in enumerate(["X", "Y", "Z", "RX", "RY", "RZ"])
                  for d in ("+", "-")]
               + [("Gâchette gauche (LT)", "lt"), ("Gâchette droite (RT)", "rt")])

VERSION = "1.6.0"   # version du portage (lanceur + paquet) ; package.py la lit pour les informations de version de l'exe

GAME_ID = "RPBP01"
DOL_SHA1 = "ffcd539d239722b8bb27e45c9ad4aacc818c8933"                   # main.dol de RPBP01 (recomp/dol.py)
SYMBOLS_URL = "https://raw.githubusercontent.com/pbr-ret/pbr-decomp/2f00145d6b48689c2d182c409828b13cdf1e55f8/config/RPBP01/symbols.txt"
SYMBOLS_SHA256 = "6103c6c326572b5163d422d931f994ce1e936b79e7fbad7e75e873f7cae184b4"
SYMBOLS_PATHS = [os.path.join(ROOT, "build", "symbols.txt"), os.path.join(ROOT, "research", "pbr-decomp", "config", "RPBP01", "symbols.txt")]
TOOLS_DIR = os.path.join(ROOT, "build", "tools")                        # outils portables téléchargés à la demande (nodtool, MinGW-w64)
NODTOOL_URL = "https://github.com/encounter/nod/releases/download/v2.0.0-alpha.12/nodtool-windows-x86_64.exe"
NODTOOL_SHA256 = "f65de62c44f0ad5d179eff85bd1e92099713ffacbf717f651fb761129a25c7bc"
WINLIBS_URL = "https://github.com/brechtsanders/winlibs_mingw/releases/download/16.2.0posix-23.1.3-14.0.0-ucrt-r3/winlibs-x86_64-posix-seh-gcc-16.2.0-mingw-w64ucrt-14.0.0-r3.zip"
WINLIBS_SHA256 = "3c69305081e4a647144339a936244fcf7d3d9e558319e1ad7be2cd2886d4b6a1"

DEFAULT_CONFIG = {"image": "", "dolphin_tool": "", "gcc": "", "window": [1280, 960], "gx_thread": True, "pgo": False, "minimize": True, "mods": True, "texdump": False,
                  "mods_dir": "", "extra_args": "", "net_enable": False, "net_port": 27900, "net_peer": "", "ds_save": "",
                  "theme": "sombre", "ui_lang": "fr"}
BUILD_STAMP = os.path.join(BUILD_DIR, "build-stamp.txt")   # empreintes des sources ayant produit le code C et les exécutables en place
PGO_MARK = os.path.join(BUILD_DIR, "pgo-ok.txt")   # présent : l'exécutable en place a été optimisé par profil
DEFAULT_SETTINGS = {"scale": 1, "aniso": 0, "fullscreen": 0, "limit60": 1, "volume": 100, "mute": 0, "fps": 0, "reverb": 1, "widescreen": 0, "upscale": 0, "sharp": 2,
                    "language": 3, "soundmode": 1, "clock": 0,
                    "vsync": 0, "aspect": 0, "oscursor": 0, "priority": 0, "bgpause": 0,
                    "bright": 100, "contrast": 100, "satur": 100, "gamma": 100, "pixfilter": 0, "aa": 0,
                    "msaa": 0, "fpscap": 60, "framegen": 0, "ssao": 0, "tonemap": 0, "vibrance": 100, "crt": 0, "rumble": 1,
                    "overscan": 0, "texfilter": 0, "lodbias": 0, "bloom": 0, "deband": 0, "colorblind": 0, "vignette": 0, "grain": 0,
                    "monitor": 0, "clipcursor": 0, "hud_pos": 0, "ffspeed": 2, "bgmute": 0, "lowlat": 0,
                    "audiobuf": 1, "stereowidth": 100, "limiter": 1, "ptrsens": 100, "deadzone": 20, "rumble_str": 100, "invy": 0}

GRAPHICS_PRESETS = {
    "low": {"scale": 1, "msaa": 0, "aniso": 0, "texfilter": 0, "upscale": 0, "sharp": 2, "aa": 0, "ssao": 0, "bloom": 0, "deband": 0, "fpscap": 60, "framegen": 0, "tonemap": 0, "crt": 0, "reverb": 0, "vsync": 1, "lowlat": 0},
    "balanced": {"scale": 2, "msaa": 2, "aniso": 4, "texfilter": 0, "upscale": 3, "sharp": 2, "aa": 1, "ssao": 0, "bloom": 1, "deband": 1, "fpscap": 120, "framegen": 1, "tonemap": 0, "crt": 0, "reverb": 1, "vsync": 0, "lowlat": 0},
    "quality": {"scale": 3, "msaa": 4, "aniso": 8, "texfilter": 0, "upscale": 1, "sharp": 1, "aa": 3, "ssao": 1, "bloom": 1, "deband": 1, "fpscap": 144, "framegen": 1, "tonemap": 1, "crt": 0, "reverb": 1, "vsync": 0, "lowlat": 0},
    "ultra": {"scale": 5, "msaa": 4, "aniso": 16, "texfilter": 0, "upscale": 5, "sharp": 1, "aa": 3, "ssao": 2, "bloom": 2, "deband": 1, "fpscap": 0, "framegen": 2, "tonemap": 1, "crt": 0, "reverb": 1, "vsync": 0, "lowlat": 0},
    "purist": {"scale": 2, "msaa": 2, "aniso": 4, "texfilter": 0, "upscale": 6, "sharp": 2, "aa": 0, "ssao": 0, "bloom": 0, "deband": 0, "fpscap": 60, "framegen": 0, "tonemap": 0, "crt": 0, "reverb": 1, "vsync": 1, "lowlat": 1},
}


class PrepareError(Exception):
    pass


# ------------------------------------------------------------------------------------------------ configuration

def load_config():
    cfg = dict(DEFAULT_CONFIG)
    try:
        with open(CONFIG, encoding="utf8") as f:
            cfg.update(json.load(f))
    except (OSError, ValueError):
        pass
    return cfg


def save_config(cfg):
    with open(CONFIG, "w", encoding="utf8") as f:
        json.dump(cfg, f, indent=2, ensure_ascii=False)


def load_settings():
    """Réglages du jeu (pbr-settings.cfg, lignes clé=valeur) : le menu en jeu lit et écrit le même fichier."""
    st = dict(DEFAULT_SETTINGS)
    try:
        with open(SETTINGS, encoding="utf8") as f:
            for line in f:
                k, _, v = line.strip().partition("=")
                if k in st:
                    try:
                        st[k] = int(v)
                    except ValueError:
                        pass
    except OSError:
        pass
    return st


def save_settings(st):
    with open(SETTINGS, "w", encoding="utf8") as f:
        for k in DEFAULT_SETTINGS:
            f.write(f"{k}={int(st.get(k, DEFAULT_SETTINGS[k]))}\n")


# ------------------------------------------------------------------------------------------------ mesure de performances

def benchmark(cfg, log, seconds=15):
    """Lance le jeu en fenêtre (réglages actuels) pendant `seconds` secondes, puis rapporte les i/s
    (lignes « [perf] 60 retraces en X ms » du journal) et le temps de dessin GL moyen par image."""
    exe = find_exe()
    if not exe:
        return "Exécutable introuvable : lancez d'abord « Préparer le jeu »."
    gdir = game_dir(cfg)
    if not os.path.isdir(gdir) or not check_game_dir(gdir)[0]:
        return "Disque non extrait : lancez d'abord « Préparer le jeu »."
    w = cfg.get("window", [1024, 768])
    cmd = [exe, "--dol", os.path.join(gdir, "sys", "main.dol"), "--files", os.path.join(gdir, "files"),
           "--window", str(w[0]), str(w[1]), "--mute"]
    log("Mesure des performances pendant %d s (fenêtre du jeu, réglages actuels : échelle x%d, vsync %s) ..."
        % (seconds, load_settings().get("scale", 1), "on" if load_settings().get("vsync") else "off"))
    import tempfile
    with tempfile.TemporaryFile(mode="w+", encoding="utf8", errors="replace") as tf:
        try:
            proc = subprocess.Popen(cmd, cwd=ROOT, stdout=tf, stderr=subprocess.STDOUT,
                                    creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        except OSError as e:
            return "Lancement impossible : %r" % e
        import time as _t
        _t.sleep(seconds)
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        tf.seek(0)
        txt = tf.read()
    import re as _re
    rates = [r for r in (60000.0 / float(m) for m in _re.findall(r"60 retraces en ([0-9.]+) ms", txt)) if r > 10]   # ignore le premier intervalle partiel
    draws = [float(m) / 60.0 for m in _re.findall(r"gxr_draw total ([0-9.]+) ms", txt)]
    if not rates:
        return "Aucune mesure (journal trop court) — relancez la mesure."
    avg = sum(rates) / len(rates)
    line = "Résultat : %.0f i/s en moyenne sur %d s (%.0f..%.0f i/s)" % (avg, seconds, min(rates), max(rates))
    if draws:
        line += " ; dessin GL moyen %.2f ms/image" % (sum(draws) / len(draws))
    st = load_settings()
    up_names = ["off", "FSR 1", "NIS", "CAS", "SGSR", "TSR", "Lanczos-3"]
    up_s = up_names[st.get("upscale", 0)] if 0 <= st.get("upscale", 0) < len(up_names) else "?"
    line += "  [réglages mesurés : échelle interne x%d, MSAA %dx, upscaler %s, vsync %s]" % (
        st.get("scale", 1), st.get("msaa", 0), up_s, "on" if st.get("vsync") else "off")
    log(line)
    return line


# ------------------------------------------------------------------------------------------------ manettes

_PAD_SRC_RE = re.compile(r"axis[0-5][+-]|btn\d+|pov[0-7]|lt|rt|none")


def parse_pad_sources(val):
    """Analyse une liste de sources (séparateur « , », ou ancien « + » sans casser axis0+..axis5+)."""
    val = val.strip()
    if not val:
        return ["none"]
    if "," in val:
        srcs = [x.strip() for x in val.split(",") if x.strip()]
    else:
        srcs = _PAD_SRC_RE.findall(val)
        if not srcs:
            srcs = [val]
    return srcs if srcs else ["none"]


def load_padmap():
    """{pad 0..3: {action: [sources]}} depuis pbr-padmap.cfg ; actions absentes = défaut XInput (runtime)."""
    out = {}
    try:
        with open(PADMAP, encoding="utf8") as f:
            for line in f:
                line = line.split("#", 1)[0].strip()
                if not line or "=" not in line:
                    continue
                k, _, v = line.partition("=")
                k, v = k.strip(), v.strip()
                if not k.startswith("pad") or "." not in k:
                    continue
                pad_s, _, act = k.partition(".")
                try:
                    pad = int(pad_s[3:])
                except ValueError:
                    continue
                if pad < 0 or pad > 3 or act not in PAD_ACTIONS:
                    continue
                srcs = parse_pad_sources(v)
                prev = out.setdefault(pad, {})
                if act in prev and prev[act] != ["none"] and srcs != ["none"]:
                    prev[act] = prev[act] + [s for s in srcs if s not in prev[act]]
                else:
                    prev[act] = srcs
    except OSError:
        pass
    return out


def save_padmap(pm):
    """pm : {pad: {action: [sources]}} -> pbr-padmap.cfg (une ligne par action définie)."""
    with open(PADMAP, "w", encoding="utf8") as f:
        f.write("# Mapping des manettes lu par le jeu (PBR-Launcher, onglet Manettes)." + chr(10))
        f.write("# pad<N>.<ACTION> = source   (actions : %s)" % " ".join(PAD_ACTIONS) + chr(10))
        f.write("# sources : btn0..btn31, pov0..pov7, axis0+ axis0- .. axis5+ axis5-, lt, rt, none" + chr(10))
        f.write("# plusieurs sources possibles en les séparant par « , » (ex. pad0.A = btn12, rt)" + chr(10))
        for pad in sorted(pm):
            for act in PAD_ACTIONS:
                if act in pm[pad]:
                    f.write("pad%d.%s = %s" % (pad, act, ", ".join(pm[pad][act])) + chr(10))


def padmap_effective(pm):
    """Mapping effectif (fichier sinon défaut) : {pad: {action: [sources]}} pour les 4 manettes."""
    out = {}
    for pad in range(4):
        out[pad] = {act: pm.get(pad, {}).get(act, PAD_DEFAULTS[act]) for act in PAD_ACTIONS}
    return out


def list_pads(log=print):
    """Exécute le jeu avec --padlist et renvoie sa sortie (manettes XInput + DirectInput détectées)."""
    exe = find_exe()
    if not exe:
        return "Exécutable du jeu introuvable : lancez d'abord « Préparer le jeu »."
    try:
        r = subprocess.run([exe, "--padlist"], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        return (r.stdout or "") + (r.stderr or "")
    except Exception as e:   # noqa: BLE001
        return "Échec de la détection : %r" % e


# ------------------------------------------------------------------------------------------------ outils

def cpu_has_avx2():
    if sys.platform.startswith("win"):
        try:
            import ctypes
            return bool(ctypes.windll.kernel32.IsProcessorFeaturePresent(40))   # PF_AVX2_INSTRUCTIONS_AVAILABLE
        except Exception:
            return False
    if sys.platform.startswith("linux"):
        try:
            with open("/proc/cpuinfo", encoding="utf8", errors="ignore") as f:
                return "avx2" in f.read().lower()
        except OSError:
            return False
    if sys.platform == "darwin":
        try:
            r = subprocess.run(["sysctl", "-n", "hw.optional.avx2_0"], capture_output=True, text=True, timeout=2)
            return r.stdout.strip() == "1"
        except Exception:
            return False
    return False


def open_path(path):
    """Ouvre un fichier ou dossier dans l'explorateur système (Windows, macOS, Linux)."""
    if sys.platform.startswith("win"):
        os.startfile(path)
    elif sys.platform == "darwin":
        subprocess.Popen(["open", path])
    else:
        subprocess.Popen(["xdg-open", path])


def _reg_dolphin_dirs():
    """Cherche Dolphin dans les clés de désinstallation du registre Windows."""
    dirs = []
    try:
        import winreg
    except ImportError:
        return dirs
    for hive in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
        for sub in (r"Software\Microsoft\Windows\CurrentVersion\Uninstall",
                    r"Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall"):
            try:
                with winreg.OpenKey(hive, sub) as k:
                    i = 0
                    while True:
                        try:
                            name = winreg.EnumKey(k, i)
                        except OSError:
                            break
                        i += 1
                        if "dolphin" not in name.lower():
                            continue
                        try:
                            with winreg.OpenKey(k, name) as sk:
                                for val in ("InstallLocation", "DisplayIcon"):
                                    try:
                                        p, _ = winreg.QueryValueEx(sk, val)
                                        if p:
                                            p = str(p).split(",")[0].strip().strip('"')
                                            dirs.append(os.path.dirname(p) if p.lower().endswith(".exe") else p)
                                    except OSError:
                                        pass
                        except OSError:
                            pass
            except OSError:
                pass
    return dirs


def find_dolphin_tool(cfg=None):
    cands = [(cfg or {}).get("dolphin_tool", ""), shutil.which("DolphinTool") or ""]
    cands += glob.glob(os.path.join(TOOLS_DIR, "**", "DolphinTool.exe"), recursive=True)
    for d in _reg_dolphin_dirs():
        cands.append(os.path.join(d, "DolphinTool.exe"))
    for base in (os.environ.get("ProgramFiles", ""), os.environ.get("ProgramFiles(x86)", ""), os.environ.get("LOCALAPPDATA", "")):
        if base:
            cands += glob.glob(os.path.join(base, "Dolphin*", "DolphinTool.exe")) + glob.glob(os.path.join(base, "Programs", "Dolphin*", "DolphinTool.exe"))
    la = os.environ.get("LOCALAPPDATA", "")
    if la:
        cands += glob.glob(os.path.join(la, "Microsoft", "WinGet", "Packages", "*Dolphin*", "**", "DolphinTool.exe"), recursive=True)
    up = os.environ.get("USERPROFILE", "")
    if up:
        for sub in ("Downloads", "Desktop", "Documents"):
            cands += glob.glob(os.path.join(up, sub, "Dolphin*", "DolphinTool.exe"))
        cands += glob.glob(os.path.join(up, "scoop", "apps", "dolphin*", "current", "DolphinTool.exe"))
    cands += glob.glob(r"C:\Dolphin*\DolphinTool.exe") + glob.glob(r"C:\Emulators\Dolphin*\DolphinTool.exe")
    for c in cands:
        if c and os.path.isfile(c):
            return os.path.realpath(c)
    return ""


def find_nodtool():
    for c in (shutil.which("nodtool") or "", os.path.join(TOOLS_DIR, "nodtool.exe")):
        if c and os.path.isfile(c):
            return c
    return ""


def _download_verified(url, expected_sha256, dst, label, log, cancel=lambda: False):
    """Télécharge url vers dst par blocs avec progression, annulation et contrôle SHA-256."""
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    part = dst + ".part"
    req = urllib.request.Request(url, headers={"User-Agent": "pbr-pc-port/" + VERSION})
    h = hashlib.sha256()
    try:
        with urllib.request.urlopen(req, timeout=120) as r, open(part, "wb") as f:
            total = int(r.headers.get("Content-Length") or 0)
            done = 0
            last = -1
            while True:
                if cancel():
                    raise PrepareError("Téléchargement annulé / Download cancelled.")
                blk = r.read(256 * 1024)
                if not blk:
                    break
                f.write(blk)
                h.update(blk)
                done += len(blk)
                if total > 0:
                    pc = done * 100 // total
                    if pc != last and pc % 5 == 0:
                        last = pc
                        log(f"  {pc} %")
    except PrepareError:
        try:
            os.remove(part)
        except OSError:
            pass
        raise
    except Exception as e:
        try:
            os.remove(part)
        except OSError:
            pass
        raise PrepareError(f"Téléchargement de {label} impossible / Failed to download {label} ({e}).")
    if h.hexdigest() != expected_sha256:
        try:
            os.remove(part)
        except OSError:
            pass
        raise PrepareError(f"Empreinte SHA-256 invalide pour {label} / Checksum mismatch for {label}.")
    os.replace(part, dst)
    return dst


def ensure_nodtool(log, cancel=lambda: False):
    p = find_nodtool()
    if p:
        return p
    log("Téléchargement de nodtool (extracteur de disque Wii open-source, 3,4 Mo) ...")
    return _download_verified(NODTOOL_URL, NODTOOL_SHA256, os.path.join(TOOLS_DIR, "nodtool.exe"), "nodtool", log, cancel)


def _resolve_gcc_candidate(cand):
    """Résout un chemin vers gcc (fichier direct ou dossier d'installation contenant gcc.exe / bin/gcc.exe)."""
    if not cand:
        return ""
    p = os.path.expanduser(os.path.expandvars(str(cand).strip().strip('"').strip("'")))
    if not p:
        return ""
    if os.path.isfile(p):
        return os.path.realpath(p)
    if os.path.isdir(p):
        subs = (
            ("gcc.exe",), ("bin", "gcc.exe"), ("mingw64", "bin", "gcc.exe"),
            ("ucrt64", "bin", "gcc.exe"), ("clang64", "bin", "gcc.exe"), ("mingw32", "bin", "gcc.exe"),
        ) if sys.platform.startswith("win") else (("gcc",), ("bin", "gcc"), ("clang",), ("bin", "clang"))
        for sub in subs:
            q = os.path.join(p, *sub)
            if os.path.isfile(q):
                return os.path.realpath(q)
    return ""


def _win_registry_path_dirs():
    """Lit les variables PATH actuelles du Registre Windows (HKCU + HKLM) pour détecter GCC installé après le démarrage du lanceur."""
    if not sys.platform.startswith("win"):
        return []
    dirs = []
    seen = set()
    try:
        import winreg
    except ImportError:
        return []
    keys = (
        (winreg.HKEY_CURRENT_USER, r"Environment"),
        (winreg.HKEY_LOCAL_MACHINE, r"SYSTEM\CurrentControlSet\Control\Session Manager\Environment"),
    )
    for root, subkey in keys:
        try:
            with winreg.OpenKey(root, subkey) as k:
                val, _ = winreg.QueryValueEx(k, "Path")
        except OSError:
            continue
        for raw in str(val).split(";"):
            d = os.path.expanduser(os.path.expandvars(raw.strip().strip('"')))
            if d:
                low = d.lower()
                if low not in seen:
                    seen.add(low)
                    dirs.append(d)
    return dirs


def _win_registry_gcc_install_dirs():
    """Cherche les dossiers d'installation MinGW / WinLibs / MSYS2 / TDM-GCC / w64devkit dans le Registre Windows (Uninstall)."""
    if not sys.platform.startswith("win"):
        return []
    out = []
    try:
        import winreg
    except ImportError:
        return []
    markers = ("mingw", "winlibs", "msys", "tdm-gcc", "w64devkit", "llvm-mingw")
    roots = (
        (winreg.HKEY_CURRENT_USER, r"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall"),
        (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall"),
        (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall"),
    )
    for root, sub in roots:
        try:
            with winreg.OpenKey(root, sub) as h:
                count = winreg.QueryInfoKey(h)[0]
                for i in range(count):
                    try:
                        name = winreg.EnumKey(h, i)
                        with winreg.OpenKey(h, name) as sk:
                            dn = ""
                            pub = ""
                            try:
                                dn = str(winreg.QueryValueEx(sk, "DisplayName")[0])
                            except OSError:
                                pass
                            try:
                                pub = str(winreg.QueryValueEx(sk, "Publisher")[0])
                            except OSError:
                                pass
                            hay = (name + " " + dn + " " + pub).lower()
                            if not any(m in hay for m in markers):
                                continue
                            for field in ("InstallLocation", "DisplayIcon"):
                                try:
                                    v = str(winreg.QueryValueEx(sk, field)[0]).split(",")[0].strip().strip('"')
                                except OSError:
                                    continue
                                if not v:
                                    continue
                                d = os.path.dirname(v) if os.path.isfile(v) else v
                                if d and d not in out:
                                    out.append(d)
                    except OSError:
                        continue
        except OSError:
            continue
    return out


def find_gcc(cfg=None):
    cands = [(cfg or {}).get("gcc", ""), os.environ.get("PBR_GCC", ""), shutil.which("gcc") or ""]
    if not sys.platform.startswith("win"):
        cands.append(shutil.which("clang") or "")
        for c in cands:
            r = _resolve_gcc_candidate(c)
            if r:
                return r
        return ""
    for d in _win_registry_path_dirs():
        cands.append(os.path.join(d, "gcc.exe"))
    cands += [os.path.join(TOOLS_DIR, "mingw64", "bin", "gcc.exe")]
    cands += glob.glob(os.path.join(TOOLS_DIR, "*", "bin", "gcc.exe"))
    cands += glob.glob(os.path.join(TOOLS_DIR, "*", "*", "bin", "gcc.exe"))
    cands += [
        r"C:\mingw64\bin\gcc.exe", r"C:\mingw32\bin\gcc.exe", r"C:\MinGW\bin\gcc.exe",
        r"C:\TDM-GCC-64\bin\gcc.exe", r"C:\TDM-GCC-32\bin\gcc.exe",
        r"C:\msys64\ucrt64\bin\gcc.exe", r"C:\msys64\mingw64\bin\gcc.exe",
        r"C:\msys64\clang64\bin\gcc.exe", r"C:\msys64\mingw32\bin\gcc.exe", r"C:\msys64\usr\bin\gcc.exe",
        r"C:\w64devkit\bin\gcc.exe", r"C:\llvm-mingw\bin\gcc.exe",
        r"C:\ProgramData\chocolatey\bin\gcc.exe",
    ]
    for root in (os.environ.get("ProgramFiles", r"C:\Program Files"), os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "C:\\"):
        if root and os.path.isdir(root):
            cands += glob.glob(os.path.join(root, "mingw*", "**", "bin", "gcc.exe"), recursive=True)
            cands += glob.glob(os.path.join(root, "WinLibs*", "**", "bin", "gcc.exe"), recursive=True)
            cands += glob.glob(os.path.join(root, "w64devkit*", "bin", "gcc.exe"))
    la = os.environ.get("LOCALAPPDATA", "")
    if la:
        cands += glob.glob(os.path.join(la, "Microsoft", "WinGet", "Packages", "*WinLibs*", "**", "bin", "gcc.exe"), recursive=True)
        cands += glob.glob(os.path.join(la, "Microsoft", "WinGet", "Packages", "*mingw*", "**", "bin", "gcc.exe"), recursive=True)
        cands += glob.glob(os.path.join(la, "Microsoft", "WinGet", "Packages", "*w64devkit*", "**", "bin", "gcc.exe"), recursive=True)
        cands += glob.glob(os.path.join(la, "Microsoft", "WinGet", "Packages", "*MSYS2*", "**", "bin", "gcc.exe"), recursive=True)
        cands.append(os.path.join(la, "Microsoft", "WinGet", "Links", "gcc.exe"))
        cands += glob.glob(os.path.join(la, "Programs", "*", "bin", "gcc.exe"))
        cands += glob.glob(os.path.join(la, "Programs", "*", "*", "bin", "gcc.exe"))
    up = os.environ.get("USERPROFILE", "")
    if up:
        cands += glob.glob(os.path.join(up, "scoop", "apps", "mingw*", "current", "bin", "gcc.exe"))
        cands += glob.glob(os.path.join(up, "scoop", "apps", "gcc*", "current", "bin", "gcc.exe"))
        cands.append(os.path.join(up, "scoop", "shims", "gcc.exe"))
        cands += glob.glob(os.path.join(up, "mingw*", "bin", "gcc.exe"))
        cands += glob.glob(os.path.join(up, "mingw*", "*", "bin", "gcc.exe"))
        cands.append(os.path.join(up, "w64devkit", "bin", "gcc.exe"))
    cands += glob.glob(r"C:\ProgramData\chocolatey\lib\mingw*\**\bin\gcc.exe", recursive=True)
    cands += _win_registry_gcc_install_dirs()
    for c in cands:
        r = _resolve_gcc_candidate(c)
        if r:
            return r
    return ""


def ensure_gcc(cfg, log, cancel=lambda: False):
    """Trouve MinGW-w64 gcc.exe ou l'installe automatiquement (WinLibs portable dans build/tools/, repli winget)."""
    def _activate(g):
        if g and sys.platform.startswith("win"):
            gd = os.path.dirname(g)
            if gd.lower() not in os.environ.get("PATH", "").lower():
                os.environ["PATH"] = gd + os.pathsep + os.environ.get("PATH", "")
        return g

    gcc = find_gcc(cfg)
    if gcc:
        return _activate(gcc)
    log("Téléchargement du compilateur MinGW-w64 portable (WinLibs, première installation uniquement) ...")
    zip_path = os.path.join(TOOLS_DIR, "winlibs.zip")
    dl_err = ""
    try:
        _download_verified(WINLIBS_URL, WINLIBS_SHA256, zip_path, "MinGW-w64 (WinLibs)", log, cancel)
        log("Extraction du compilateur MinGW-w64 ...")
        import zipfile
        tmp_dir = os.path.join(TOOLS_DIR, "_mingw_part")
        shutil.rmtree(tmp_dir, ignore_errors=True)
        with zipfile.ZipFile(zip_path) as z:
            members = z.infolist()
            for idx, m in enumerate(members):
                if idx % 200 == 0 and cancel():
                    raise PrepareError("Extraction du compilateur annulée / Compiler extraction cancelled.")
                z.extract(m, tmp_dir)
        dst_dir = os.path.join(TOOLS_DIR, "mingw64")
        shutil.rmtree(dst_dir, ignore_errors=True)
        src_sub = os.path.join(tmp_dir, "mingw64")
        _move_dir_retry(src_sub if os.path.isdir(src_sub) else tmp_dir, dst_dir)
        shutil.rmtree(tmp_dir, ignore_errors=True)
    except PrepareError as e:
        dl_err = str(e)
        if "annul" in dl_err.lower() or "cancel" in dl_err.lower():
            raise
        log("Téléchargement direct de MinGW-w64 échoué : " + dl_err)
    except Exception as e:   # noqa: BLE001
        dl_err = str(e)
        log("Extraction de MinGW-w64 échouée : " + dl_err)
    finally:
        try:
            if os.path.isfile(zip_path):
                os.remove(zip_path)
        except OSError:
            pass
    gcc = find_gcc(cfg)
    if gcc:
        return _activate(gcc)
    if shutil.which("winget"):
        log("Installation du compilateur MinGW-w64 par winget ...")
        try:
            r = subprocess.run(
                ["winget", "install", "-e", "--id", "BrechtSanders.WinLibs.POSIX.UCRT",
                 "--accept-package-agreements", "--accept-source-agreements", "--silent"],
                capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=900,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
            if r.returncode:
                log("winget (code %d) : %s" % (r.returncode, ((r.stdout or "") + (r.stderr or ""))[-400:].strip()))
        except Exception as e:   # noqa: BLE001
            log("winget indisponible : " + str(e))
        gcc = find_gcc(cfg)
        if gcc:
            return _activate(gcc)
    raise PrepareError(
        "Compilateur MinGW-w64 (gcc.exe) introuvable et installation automatique impossible / "
        "MinGW-w64 compiler (gcc.exe) not found and automatic install failed. "
        "Installez MinGW-w64 (winget install BrechtSanders.WinLibs.POSIX.UCRT) ou indiquez gcc.exe dans PBR-Launcher."
        + ((" (" + dl_err + ")") if dl_err else "")
    )


def _move_dir_retry(src, dst):
    """Déplace un dossier avec plusieurs essais (Windows Defender peut verrouiller brièvement un exécutable fraîchement extrait)."""
    import time
    last = None
    for _ in range(6):
        try:
            shutil.move(src, dst)
            return
        except OSError as e:
            last = e
            time.sleep(0.5)
    raise last


def find_symbols():
    for p in SYMBOLS_PATHS:
        if os.path.isfile(p):
            return p
    return ""


def find_exe():
    ext = ".exe" if sys.platform.startswith("win") else ""
    names = ["pbr_recomp_v3" + ext, "pbr_recomp" + ext] if cpu_has_avx2() else ["pbr_recomp" + ext]
    for n in names:
        for d in (BUILD_DIR, HERE, ROOT):
            p = os.path.join(d, n)
            if os.path.isfile(p):
                return p
    return ""


def sha1_file(path):
    h = hashlib.sha1()
    with open(path, "rb") as f:
        for blk in iter(lambda: f.read(1 << 20), b""):
            h.update(blk)
    return h.hexdigest()


def check_game_dir(d):
    """(ok, message) pour un dossier de disque extrait (sys/main.dol + files/)."""
    dol = os.path.join(d, "sys", "main.dol")
    if not os.path.isfile(dol):
        return False, "sys/main.dol introuvable"
    if not os.path.isfile(os.path.join(d, "files", "gsfsys.toc")):
        return False, "files/gsfsys.toc introuvable : extraction incomplète"
    try:
        with open(os.path.join(d, "sys", "boot.bin"), "rb") as f:
            gid = f.read(6).decode("ascii", "replace")
    except OSError:
        gid = "?"
    if gid != GAME_ID:
        return False, f"disque {gid} : seule la version européenne {GAME_ID} est prise en charge pour l'instant"
    if sha1_file(dol) != DOL_SHA1:
        return False, "main.dol différent de la révision attendue (les adresses des symboles ne correspondraient pas)"
    return True, "Disque détecté (" + GAME_ID + ")"


# ------------------------------------------------------------------------------------------------ étapes

def _locate_game_dir(root):
    """Dossier contenant sys/ et files/ à l'intérieur d'une extraction (DolphinTool crée DATA/)."""
    for dirpath, dirs, _ in os.walk(root):
        if "sys" in dirs and "files" in dirs and os.path.isfile(os.path.join(dirpath, "sys", "main.dol")):
            return dirpath
        if dirpath.count(os.sep) - root.count(os.sep) > 3:
            dirs[:] = []
    return ""


def game_dir(cfg=None):
    """Disque extrait utilisé par le jeu : game/ (ou PBR_GAME_DIR) s'il est valide, sinon le dossier déjà extrait choisi comme image,
    utilisé sur place (aucune copie de plusieurs Go)."""
    if os.path.isdir(GAME_DIR) and check_game_dir(GAME_DIR)[0]:
        return GAME_DIR
    image = (cfg or {}).get("image", "")
    if image and os.path.isdir(image):
        found = _locate_game_dir(image)
        if found and check_game_dir(found)[0]:
            return found
    return GAME_DIR


def extract_image(image, cfg, log, cancel=lambda: False):
    """Image (ISO ou format géré par DolphinTool) -> GAME_DIR ; un dossier déjà extrait est utilisé sur place. Renvoie le dossier du disque."""
    if os.path.isdir(image):
        found = _locate_game_dir(image)
        if not found:
            raise PrepareError("Ce dossier ne contient pas sys/main.dol et files/.")
        log("Dossier déjà extrait utilisé sur place : " + found)
        return found
    if not os.path.isfile(image):
        raise PrepareError("Image introuvable : " + image)
    tmp = os.path.join(ROOT, "build", "_extract")
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp, exist_ok=True)
    ext = os.path.splitext(image)[1].lower()
    done = False
    sys.path.insert(0, HERE)
    try:
        import wiidisc
        key = wiidisc.load_common_key(HERE)
        if ext == ".iso" and key:
            log("Extraction (ISO, clé commune fournie par l'utilisateur) ...")
            try:
                d = wiidisc.WiiDisc(image, key)
                try:
                    total = os.path.getsize(image)
                    state = {"n": 0, "last": -1}

                    def prog(n):
                        state["n"] += n
                        pc = state["n"] * 100 // max(1, total)
                        if pc != state["last"] and pc % 5 == 0:
                            state["last"] = pc
                            log(f"  {pc} %")
                    d.extract(os.path.join(tmp, "DATA"), prog, cancel)
                finally:
                    d.close()
                done = True
            except wiidisc.DiscError as e:
                log("Extraction interne impossible : " + str(e))
    finally:
        if HERE in sys.path:
            sys.path.remove(HERE)
    if not done:
        tool = find_dolphin_tool(cfg)
        if tool:
            log("Extraction par DolphinTool (cela peut prendre plusieurs minutes) ...")
            cmd = [tool, "extract", "-i", image, "-o", tmp, "-g", "-q"]
            tool_name = "DolphinTool"
        else:
            nod = ensure_nodtool(log, cancel)
            log("Extraction par nodtool (cela peut prendre plusieurs minutes) ...")
            cmd = [nod, "--no-color", "extract", "-q", "-p", "data", image, tmp]
            tool_name = "nodtool"
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace",
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        while True:
            try:
                out, _ = proc.communicate(timeout=0.5)
                break
            except subprocess.TimeoutExpired:
                if cancel():
                    proc.kill()
                    proc.communicate()
                    shutil.rmtree(tmp, ignore_errors=True)
                    raise PrepareError("Extraction annulée.")
        if proc.returncode:
            raise PrepareError(f"{tool_name} a échoué / {tool_name} failed : " + (out or "")[-400:])
    found = _locate_game_dir(tmp)
    if not found:
        raise PrepareError("L'extraction n'a produit ni sys/main.dol ni files/.")
    shutil.rmtree(GAME_DIR, ignore_errors=True)
    _move_dir_retry(found, GAME_DIR)
    shutil.rmtree(tmp, ignore_errors=True)
    return GAME_DIR


def ensure_symbols(log):
    p = find_symbols()
    if p:
        return p
    dst = SYMBOLS_PATHS[0]
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    log("Téléchargement de symbols.txt (projet de décompilation pbr-ret/pbr-decomp, 1,4 Mo) ...")
    try:
        with urllib.request.urlopen(SYMBOLS_URL, timeout=60) as r:
            data = r.read()
    except Exception as e:
        raise PrepareError("Téléchargement impossible (" + str(e) + "). Placez symbols.txt de pbr-decomp (config/RPBP01/) dans build/symbols.txt.")
    if hashlib.sha256(data).hexdigest() != SYMBOLS_SHA256:
        raise PrepareError("symbols.txt téléchargé ne correspond pas à la version attendue (empreinte différente).")
    with open(dst, "wb") as f:
        f.write(data)
    return dst


class _LogWriter(io.TextIOBase):
    def __init__(self, log):
        self.log, self.buf = log, ""

    def write(self, s):
        self.buf += s
        while "\n" in self.buf:
            line, self.buf = self.buf.split("\n", 1)
            if line.strip():
                self.log(line)
        return len(s)

    def flush(self):
        if self.buf.strip():
            self.log(self.buf)
        self.buf = ""


def _run_module(modname, argv, log, env=None):
    """Exécute recomp.<modname>.main() dans ce processus (sans Python séparé), en capturant sa sortie."""
    if ROOT not in sys.path:
        sys.path.insert(0, ROOT)
    saved_argv, saved_env = sys.argv, dict(os.environ)
    sys.argv = [modname] + argv
    os.environ.update(env or {})
    w = _LogWriter(log)
    try:
        mod = importlib.import_module("recomp." + modname)
        if modname == "build" and env and env.get("PBR_GCC"):
            setattr(mod, "GCC", env["PBR_GCC"])
        with contextlib.redirect_stdout(w), contextlib.redirect_stderr(w):
            try:
                rc = mod.main()
            except SystemExit as e:
                rc = e.code or 0
        w.flush()
        return int(rc or 0)
    finally:
        sys.argv = saved_argv
        os.environ.clear()
        os.environ.update(saved_env)


def generate(symbols, log, gdir=None):
    log("Génération du code C depuis main.dol (1 à 2 minutes) ...")
    rc = _run_module("gen", ["--dol", os.path.join(gdir or GAME_DIR, "sys", "main.dol"), "--symbols", symbols], log)
    if rc:
        raise PrepareError("La génération du code C a échoué (code %d)." % rc)


def compile_game(cfg, log, cancel=lambda: False):
    gcc = ensure_gcc(cfg, log, cancel) if sys.platform.startswith("win") else (find_gcc(cfg) or "")
    if not gcc:
        raise PrepareError("Compilateur C (gcc/clang) introuvable. Installez gcc/clang et libsdl2-dev.")
    env = {"PBR_GCC": gcc, "PATH": os.path.dirname(gcc) + os.pathsep + os.environ.get("PATH", "")}
    ext = ".exe" if sys.platform.startswith("win") else ""
    variants = [([], "pbr_recomp" + ext)] + ([(["--arch", "v3"], "pbr_recomp_v3" + ext)] if cpu_has_avx2() else [])
    for extra, exe in variants:
        log("Compilation de " + exe + " (la première fois : ~10 minutes) ...")
        ok = False
        for _attempt in range(2):   # une édition de liens peut échouer juste après une compilation complète : on la refait
            rc = _run_module("build", ["--opt=-O2"] + extra, log, env)
            if rc == 0 and os.path.isfile(os.path.join(BUILD_DIR, exe)):
                ok = True
                break
        if not ok:
            raise PrepareError("La compilation de " + exe + " a échoué (voir le journal).")


def pgo_training_ok(rc, journal):
    """L'entraînement PGO est représentatif si le jeu s'est terminé normalement et que le témoin du menu de combat (dernière étape de
    auto_battle_timed.txt, texte cherché en mémoire) s'est déclenché avant son délai de 3 000 lectures."""
    m = re.search(r"segment 8/8 declenche a la lecture \d+ \(attente (\d+)\)", journal)
    return rc == 0 and m is not None and int(m.group(1)) < 3000


def optimize_pgo(cfg, log):
    """Optimisation guidée par profil (facultative, ~35 min) : exécutable instrumenté, parcours automatique chronométré jusqu'au premier combat
    (recomp/tools/auto_battle_timed.txt, sans image de référence, en mode déterministe), puis recompilation avec le profil. Le parcours est
    validé par le témoin du menu de combat ; sinon le profil est jugé non représentatif et l'exécutable normal est conservé (renvoie False)."""
    gcc = find_gcc(cfg)
    if not gcc:
        raise PrepareError("Compilateur MinGW-w64 introuvable.")
    env = {"PBR_GCC": gcc, "PATH": os.path.dirname(gcc) + os.pathsep + os.environ.get("PATH", "")}
    arch = ["--arch", "v3"] if cpu_has_avx2() else []
    target = os.path.join(BUILD_DIR, "pbr_recomp_v3.exe" if arch else "pbr_recomp.exe")
    log("Optimisation guidée par profil : compilation instrumentée (~10 minutes) ...")
    if _run_module("build", ["--opt=-O2", "--pgo", "gen"] + arch, log, env) or not os.path.isfile(os.path.join(BUILD_DIR, "pbr_pgogen.exe")):
        raise PrepareError("La compilation instrumentée a échoué (voir le journal).")
    log("Entraînement : parcours automatique jusqu'au premier combat, sans fenêtre (~25 minutes) ...")
    work = os.path.join(BUILD_DIR, "pgo-train")
    os.makedirs(work, exist_ok=True)
    trace = os.path.join(work, "entrainement.log")
    gdir = game_dir(cfg)
    cmd = [os.path.join(BUILD_DIR, "pbr_pgogen.exe"), "--dol", os.path.join(gdir, "sys", "main.dol"), "--files", os.path.join(gdir, "files"),
           "--det", "--hidden", "--mute", "--auto", os.path.join(ROOT, "recomp", "tools", "auto_battle_timed.txt"),
           "--shot", "31000", os.path.join(work, "fin.bmp"), "--exit-after-shot"]
    with open(trace, "w", encoding="utf8", errors="replace") as lf:
        rc = subprocess.run(cmd, cwd=ROOT, stdout=lf, stderr=subprocess.STDOUT, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).returncode
    with open(trace, encoding="utf8", errors="replace") as tf:
        txt = tf.read()
    if not pgo_training_ok(rc, txt):
        log("Entraînement incomplet (combat non atteint) : optimisation abandonnée, l'exécutable normal est conservé.")
        return False
    log("Compilation optimisée par le profil (~10 minutes) ...")
    if _run_module("build", ["--opt=-O2", "--pgo", "use"] + arch, log, env) or not os.path.isfile(target):
        raise PrepareError("La compilation optimisée a échoué (voir le journal) ; relancez « Préparer le jeu » sans l'optimisation.")
    with open(PGO_MARK, "w") as f:
        f.write("optimise par profil" + chr(10))
    for tmp in (os.path.join(BUILD_DIR, "pbr_pgogen.exe"), os.path.join(work, "fin.bmp")):   # fichiers d'entraînement devenus inutiles
        try:
            os.remove(tmp)
        except OSError:
            pass
    log("Optimisation guidée par profil terminée.")
    return True


def source_stamps():
    """(générateur, moteur) : empreintes du recompilateur (recomp/*.py) et du moteur (recomp/runtime/*.c, *.h). Une nouvelle version du
    portage (mise à jour par RecompLauncher ou à la main) change ces fichiers : le code C est alors régénéré et/ou recompilé."""
    out = []
    for sub, pats in (("recomp", ("*.py", "hle.txt")), (os.path.join("recomp", "runtime"), ("*.c", "*.h", "*.S"))):
        h = hashlib.sha256()
        for pat in pats:
            for p in sorted(glob.glob(os.path.join(ROOT, sub, pat))):
                h.update(os.path.basename(p).encode())
                with open(p, "rb") as f:
                    h.update(f.read().replace(b"\r\n", b"\n"))
        out.append(h.hexdigest()[:16])
    return tuple(out)


def read_stamp():
    try:
        with open(BUILD_STAMP, encoding="utf8") as f:
            parts = f.read().split()
        return (parts[0], parts[1]) if len(parts) >= 2 else None
    except OSError:
        return None


def write_stamp(stamp):
    os.makedirs(BUILD_DIR, exist_ok=True)   # installation neuve : build/recomp n'existe pas encore
    with open(BUILD_STAMP, "w", encoding="utf8") as f:
        f.write(stamp[0] + " " + stamp[1] + chr(10))


def prepare(cfg, log, cancel=lambda: False):
    """Pipeline complet : image -> game/ -> symboles -> C -> exécutables. Chaque étape déjà faite est sautée ; après une mise à jour du
    portage (empreintes des sources différentes), le code C est régénéré si le recompilateur a changé et les exécutables sont recompilés."""
    image = cfg.get("image", "")
    gdir = game_dir(cfg)
    ok, _ = check_game_dir(gdir) if os.path.isdir(gdir) else (False, "")
    if not ok:
        if not image:
            raise PrepareError("Choisissez d'abord l'image de votre disque (ISO, RVZ, WBFS...) ou un dossier déjà extrait.")
        gdir = extract_image(image, cfg, log, cancel)
        ok, msg = check_game_dir(gdir)
        if not ok:
            raise PrepareError(msg)
    else:
        log("Disque déjà extrait : étape sautée.")
    sym = ensure_symbols(log)
    gen_dir = os.path.join(BUILD_DIR, "gen")
    cur, old = source_stamps(), read_stamp()
    if old is None and find_exe() and os.path.isfile(os.path.join(gen_dir, "sources.txt")):
        old = cur   # installation antérieure à l'empreinte : considérée à jour (comportement d'avant)
    if not os.path.isfile(os.path.join(gen_dir, "sources.txt")) or (old is not None and old[0] != cur[0]):
        write_stamp(("en-cours", "en-cours"))   # une préparation interrompue ne doit jamais sembler terminée (ni passer pour une installation ancienne)
        generate(sym, log, gdir)
        old = None
    else:
        log("Code C déjà généré : étape sautée.")
    if not find_exe() or old != cur:
        if os.path.isfile(PGO_MARK):
            os.remove(PGO_MARK)
        write_stamp((cur[0], "en-cours"))   # code C à jour, exécutables en cours : une reprise ne recompile que
        compile_game(cfg, log, cancel)
        write_stamp(cur)
    else:
        write_stamp(cur)
        log("Exécutable déjà compilé : étape sautée.")
    if cfg.get("pgo") and not os.path.isfile(PGO_MARK):
        optimize_pgo(cfg, log)
    log("Prêt. Vous pouvez lancer le jeu.")


# ------------------------------------------------------------------------------------------------ lancement

def build_command(cfg, st=None):
    exe = find_exe()
    gdir = game_dir(cfg)
    cmd = [exe, "--dol", os.path.join(gdir, "sys", "main.dol"), "--files", os.path.join(gdir, "files"),
           "--window", str(cfg["window"][0]), str(cfg["window"][1])]
    env = dict(os.environ)
    env["PBR_GXTHREAD"] = "1" if cfg.get("gx_thread", True) else "0"
    if os.environ.get("RECOMPLAUNCHER_MODE") == "bigpicture":
        cmd.append("--fullscreen")   # RecompLauncher, mode Big Picture : plein écran d'emblée
    if not cfg.get("mods", True):
        env["PBR_NOMODS"] = "1"   # mods/textures ignoré
    if cfg.get("mods_dir"):
        env["PBR_MODS"] = cfg["mods_dir"]   # dossier de packs de textures personnalisé
    if cfg.get("texdump", False):
        env["PBR_TEXDUMP_PNG"] = os.path.join(ROOT, "mods", "dump")   # textures du jeu en PNG, nommées comme les packs Dolphin
    if cfg.get("net_enable", False):
        cmd.append("--net")
        try:
            port = int(cfg.get("net_port", 27900))
        except (TypeError, ValueError):
            port = 27900
        if 1024 <= port <= 65000 and port != 27900:
            cmd += ["--net-port", str(port)]
        peer = (cfg.get("net_peer") or "").strip()
        if peer:
            cmd += ["--net-peer", peer]
    ds_save = (cfg.get("ds_save") or "").strip()
    if ds_save:
        cmd += ["--ds-save", ds_save]
    import shlex
    extra = cfg.get("extra_args", "").strip()
    if extra:
        try:
            toks = shlex.split(extra, posix=False)
        except ValueError:
            toks = extra.split()
        cmd += [t[1:-1] if len(t) >= 2 and t[0] == t[-1] and t[0] in ('"', "'") else t for t in toks]   # arguments supplémentaires (chemins Windows préservés)
    return cmd, env


def status(cfg):
    """État des prérequis : liste de (nom, ok, détail)."""
    out = []
    gdir = game_dir(cfg)
    ok, msg = check_game_dir(gdir) if os.path.isdir(gdir) else (False, "pas encore extrait")
    out.append(("Disque extrait", ok, (gdir + " — " + msg) if ok and msg else (gdir if ok else msg)))
    out.append(("symbols.txt", bool(find_symbols()), find_symbols() or "téléchargé automatiquement"))
    ext = find_dolphin_tool(cfg) or find_nodtool()
    out.append(("Extracteur disque", bool(ext), ext or "nodtool téléchargé automatiquement"))
    out.append(("Compilateur gcc", bool(find_gcc(cfg)), find_gcc(cfg) or "MinGW-w64 téléchargé automatiquement"))
    out.append(("Code C généré", os.path.isfile(os.path.join(BUILD_DIR, "gen", "sources.txt")), ""))
    out.append(("Exécutable", bool(find_exe()), find_exe() or "à compiler"))
    return out


def exit_message(code):
    """Explication d'un code de sortie anormal du jeu (codes de boot.c et erreurs Windows courantes au chargement)."""
    u = code & 0xFFFFFFFF
    if code == 2:
        return "Le programme du jeu (main.dol) est introuvable ou illisible. Relancez « Préparer le jeu » avec l'image de votre disque."
    if code == 3:
        return ("OpenGL 3.3 est indisponible : installez ou mettez à jour le pilote de la carte graphique (le pilote « Carte vidéo de base "
                "Microsoft » ne suffit pas), branchez l'écran sur cette carte, et évitez le Bureau à distance.")
    if u == 0xC0000135:
        return ("Une DLL nécessaire au jeu est introuvable (souvent libwinpthread-1.dll, avec un exécutable compilé avant le 23 novembre 2026). "
                "Supprimez build\\recomp\\pbr_recomp*.exe puis relancez « Préparer le jeu » pour recompiler.")
    if u == 0xC000001D:
        return "Instruction processeur non prise en charge : supprimez build\\recomp\\pbr_recomp_v3.exe pour utiliser la variante de base."
    if u == 0xC0000005:
        return "Le jeu s'est arrêté sur une erreur d'accès mémoire (code 0xC0000005). Consultez le journal (pbr-recomp.log) pour le détail."
    return "Code de sortie %d (0x%08X). Consultez le journal (pbr-recomp.log) pour le détail." % (code, u)


def launch(cfg, log=print):
    exe = find_exe()
    if not exe:
        raise PrepareError("Exécutable introuvable : lancez d'abord « Préparer le jeu ».")
    cmd, env = build_command(cfg)
    log = os.path.join(HERE, "pbr-recomp.log")
    for k in (2, 1):   # journaux des parties précédentes conservés (pbr-recomp.1.log, .2.log) : un gel ou un arrêt reste examinable
        older = os.path.join(HERE, "pbr-recomp.%d.log" % k)
        newer = log if k == 1 else os.path.join(HERE, "pbr-recomp.%d.log" % (k - 1))
        try:
            if os.path.isfile(newer):
                os.replace(newer, older)
        except OSError:
            pass
    logf = open(log, "w", encoding="utf8", errors="replace")
    # CREATE_NO_WINDOW : le jeu est un programme console ; lancé depuis le lanceur, sa sortie va dans le journal, sans fenêtre de console
    return subprocess.Popen(cmd, cwd=ROOT, env=env, stdout=logf, stderr=subprocess.STDOUT, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)), logf


# ------------------------------------------------------------------------------------------------ sauvegardes

NAND_DIR = os.path.join(BUILD_DIR, "nand")                # NAND du jeu : GeniusPbr/PbrSaveData + banner.bin
SAVE_BACKUPS = os.path.join(BUILD_DIR, "save-backups")    # copies datées (zip)


def save_present(nand=None):
    return os.path.isfile(os.path.join(nand or NAND_DIR, "GeniusPbr", "PbrSaveData"))


def backup_save(nand=None, dest_dir=None):
    """Copie datée de la sauvegarde (zip de GeniusPbr/ et banner.bin). Renvoie le chemin du zip, ou "" s'il n'y a rien à copier."""
    import time
    import zipfile
    nand = nand or NAND_DIR
    if not save_present(nand):
        return ""
    dest_dir = dest_dir or SAVE_BACKUPS
    os.makedirs(dest_dir, exist_ok=True)
    path = os.path.join(dest_dir, time.strftime("sauvegarde-%Y%m%d-%H%M%S.zip"))
    k = 1
    while os.path.exists(path):
        path = path[:-4] + "-%d.zip" % k
        k += 1
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for rel in ("GeniusPbr/PbrSaveData", "banner.bin"):
            p = os.path.join(nand, *rel.split("/"))
            if os.path.isfile(p):
                z.write(p, rel)
    return path


def _install_save(files, nand):
    """files : {"GeniusPbr/PbrSaveData": octets, "banner.bin": octets}. Sauvegarde actuelle copiée avant remplacement."""
    if "GeniusPbr/PbrSaveData" not in files:
        raise PrepareError("Ce fichier ne contient pas de sauvegarde (GeniusPbr/PbrSaveData).")
    backup_save(nand)
    for rel, data in files.items():
        p = os.path.join(nand, *rel.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)


def restore_save(zip_path, nand=None):
    import zipfile
    nand = nand or NAND_DIR
    with zipfile.ZipFile(zip_path) as z:
        files = {n: z.read(n) for n in ("GeniusPbr/PbrSaveData", "banner.bin") if n in z.namelist()}
    _install_save(files, nand)


def import_dolphin_save(folder, nand=None):
    """Dossier de sauvegarde Dolphin/Wii de la version européenne : .../0001000052504250 ou son sous-dossier data (GeniusPbr/ + banner.bin)."""
    nand = nand or NAND_DIR
    for base in (folder, os.path.join(folder, "data"), os.path.dirname(folder)):
        p = os.path.join(base, "GeniusPbr", "PbrSaveData")
        if os.path.isfile(p):
            with open(p, "rb") as f:
                files = {"GeniusPbr/PbrSaveData": f.read()}
            b = os.path.join(base, "banner.bin")
            if os.path.isfile(b):
                with open(b, "rb") as f:
                    files["banner.bin"] = f.read()
            _install_save(files, nand)
            return base
    raise PrepareError("Aucune sauvegarde trouvée : choisissez le dossier qui contient GeniusPbr (titre 00010000/52504250 de Dolphin).")


# ------------------------------------------------------------------------------------------------ gestionnaire de mods (.otr / .o2r / .zip / dossiers)

def mods_root(cfg=None):
    d = ((cfg or {}).get("mods_dir") or "").strip()
    return d if d else os.path.join(ROOT, "mods")


def _count_tex_in_dir(d):
    n = 0
    for _, _, fs in os.walk(d):
        for fn in fs:
            if fn.lower().startswith("tex1_") and fn.lower().endswith(".png"):
                n += 1
    return n


def _count_tex_in_zip(p):
    import zipfile
    try:
        with zipfile.ZipFile(p) as z:
            return sum(1 for n in z.namelist() if os.path.basename(n).lower().startswith("tex1_") and n.lower().endswith(".png"))
    except (OSError, zipfile.BadZipFile):
        return 0


def list_mod_packs(cfg=None):
    """Liste les packs de textures/mods installés : dossiers dans mods/textures/ et archives .otr/.o2r/.zip dans mods/."""
    root = mods_root(cfg)
    out = []
    if not os.path.isdir(root):
        return out
    # 1. Archives dans mods/ (format RecompLauncher .otr/.o2r/.zip)
    for fn in sorted(os.listdir(root)):
        full = os.path.join(root, fn)
        low = fn.lower()
        if os.path.isfile(full):
            dis = low.endswith(".disabled")
            base = fn[:-9] if dis else fn
            if os.path.splitext(base)[1].lower() in (".otr", ".o2r", ".zip"):
                out.append({"name": base, "path": full, "kind": os.path.splitext(base)[1].lower().lstrip(".").upper(),
                            "enabled": not dis, "textures": _count_tex_in_zip(full)})
    # 2. Dossiers et archives dans mods/textures/
    tdir = os.path.join(root, "textures")
    if os.path.isdir(tdir):
        loose = sum(1 for fn in os.listdir(tdir) if fn.lower().startswith("tex1_") and fn.lower().endswith(".png"))
        if loose:
            out.append({"name": "textures/ (fichiers directs)", "path": tdir, "kind": "PNG", "enabled": True, "textures": loose, "readonly": True})
        for fn in sorted(os.listdir(tdir)):
            full = os.path.join(tdir, fn)
            low = fn.lower()
            dis = low.endswith(".disabled")
            base = fn[:-9] if dis else fn
            if os.path.isdir(full):
                out.append({"name": base, "path": full, "kind": "Dossier", "enabled": not dis, "textures": _count_tex_in_dir(full)})
            elif os.path.isfile(full) and os.path.splitext(base)[1].lower() in (".otr", ".o2r", ".zip"):
                out.append({"name": base, "path": full, "kind": os.path.splitext(base)[1].lower().lstrip(".").upper(),
                            "enabled": not dis, "textures": _count_tex_in_zip(full)})
    return out


def toggle_mod_pack(path):
    """Active ou désactive un pack (suffixe .disabled ignoré par mods.c)."""
    if not os.path.exists(path):
        raise PrepareError("Pack introuvable : " + path)
    if path.lower().endswith(".disabled"):
        dst = path[:-9]
    else:
        dst = path + ".disabled"
    os.replace(path, dst)
    return dst


def install_mod_pack(src, cfg=None):
    """Installe un pack (.otr/.o2r/.zip ou dossier) dans mods/ ou mods/textures/."""
    root = mods_root(cfg)
    os.makedirs(root, exist_ok=True)
    name = os.path.basename(os.path.normpath(src))
    if os.path.isfile(src):
        if os.path.splitext(name)[1].lower() not in (".otr", ".o2r", ".zip"):
            raise PrepareError("Format de pack non pris en charge (utilisez .otr, .o2r, .zip ou un dossier).")
        dst = os.path.join(root, name)
        shutil.copy2(src, dst)
        return dst
    if os.path.isdir(src):
        tdir = os.path.join(root, "textures")
        os.makedirs(tdir, exist_ok=True)
        dst = os.path.join(tdir, name)
        if os.path.exists(dst):
            shutil.rmtree(dst)
        shutil.copytree(src, dst)
        return dst
    raise PrepareError("Source introuvable : " + src)


# ------------------------------------------------------------------------------------------------ inspecteur sauvegarde DS Gen 4 (.sav / .dsv)

def _ds_crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if (crc & 0x8000) else (crc << 1) & 0xFFFF
    return crc


def inspect_ds_save(path):
    """Analyse une sauvegarde Pokémon Gen 4 (.sav / .dsv, 512 Ko) : jeu, slot actif A/B, ID dresseur, équipe et boîtes."""
    import struct
    if not path or not os.path.isfile(path):
        return {"ok": False, "error": "Fichier introuvable."}
    try:
        with open(path, "rb") as f:
            raw = f.read(0x80000)
    except OSError as e:
        return {"ok": False, "error": str(e)}
    if len(raw) < 0x80000:
        return {"ok": False, "error": f"Taille insuffisante ({len(raw)} octets, 524 288 attendus)."}

    def chk_dp_pt(off, bsz):
        ftr = off + bsz - 0x14
        sz, mag = struct.unpack_from("<II", raw, ftr + 8)
        crc, = struct.unpack_from("<H", raw, ftr + 0x12)
        if sz != bsz or mag != 0x20060623 or _ds_crc16(raw[off:ftr]) != crc:
            return None
        return struct.unpack_from("<I", raw, ftr + 4)[0]

    def chk_hgss(off, bsz):
        ftr = off + bsz - 0x10
        sz, = struct.unpack_from("<I", raw, ftr + 4)
        crc, = struct.unpack_from("<H", raw, ftr + 0x0E)
        if sz != bsz or _ds_crc16(raw[off:ftr]) != crc:
            return None
        return struct.unpack_from("<I", raw, ftr)[0]

    def pick(c0, c1):
        if c0 is not None and c1 is not None:
            return 1 if ((c1 - c0) & 0xFFFFFFFF) < 0x80000000 and c1 != c0 else 0
        return 1 if c1 is not None else (0 if c0 is not None else -1)

    def count_box(buf, stride=0x88, boxes=18, per_box=30, box_step=0xFF0, start=4):
        n = 0
        for b in range(boxes):
            boff = start + b * box_step
            for i in range(per_box):
                pid, = struct.unpack_from("<I", buf, boff + i * stride)
                chk, = struct.unpack_from("<H", buf, boff + i * stride + 6)
                if pid or chk:
                    n += 1
        return n

    # 1. Diamant / Perle
    gs = pick(chk_dp_pt(0x00000, 0xC100), chk_dp_pt(0x40000, 0xC100))
    if gs >= 0:
        ss = pick(chk_dp_pt(0x0C100, 0x121E0), chk_dp_pt(0x4C100, 0x121E0))
        if ss < 0:
            ss = gs
        goff = 0x40000 if gs else 0x00000
        soff = 0x4C100 if ss else 0x0C100
        tid, = struct.unpack_from("<H", raw, goff + 0x64 + 0x10)
        gc = raw[goff + 0x64 + 0x1C]
        pcnt = min(6, struct.unpack_from("<I", raw, goff + 0x94)[0])
        bcnt = count_box(raw, start=soff + 4, box_step=0xFF0)
        game = "Pokémon Perle" if gc == 11 else "Pokémon Diamant"
        return {"ok": True, "game": game, "slot": "B" if gs else "A", "trainer_id": tid, "party": pcnt, "boxes": bcnt,
                "summary": f"{game} (Slot {'B' if gs else 'A'}) — ID {tid:05d} | Équipe : {pcnt}/6 | Boîtes PC : {bcnt}"}

    # 2. Platine
    gs = pick(chk_dp_pt(0x00000, 0xCF2C), chk_dp_pt(0x40000, 0xCF2C))
    if gs >= 0:
        ss = pick(chk_dp_pt(0x0CF2C, 0x121E4), chk_dp_pt(0x4CF2C, 0x121E4))
        if ss < 0:
            ss = gs
        goff = 0x40000 if gs else 0x00000
        soff = 0x4CF2C if ss else 0x0CF2C
        tid, = struct.unpack_from("<H", raw, goff + 0x68 + 0x10)
        pcnt = min(6, struct.unpack_from("<I", raw, goff + 0x9C)[0])
        bcnt = count_box(raw, start=soff + 4, box_step=0xFF0)
        return {"ok": True, "game": "Pokémon Platine", "slot": "B" if gs else "A", "trainer_id": tid, "party": pcnt, "boxes": bcnt,
                "summary": f"Pokémon Platine (Slot {'B' if gs else 'A'}) — ID {tid:05d} | Équipe : {pcnt}/6 | Boîtes PC : {bcnt}"}

    # 3. HeartGold / SoulSilver
    gs = pick(chk_hgss(0x00000, 0xF628), chk_hgss(0x40000, 0xF628))
    if gs >= 0:
        ss = pick(chk_hgss(0x0F700, 0x12310), chk_hgss(0x4F700, 0x12310))
        if ss < 0:
            ss = gs
        goff = 0x40000 if gs else 0x00000
        soff = 0x4F700 if ss else 0x0F700
        tid, = struct.unpack_from("<H", raw, goff + 0x64 + 0x10)
        gc = raw[goff + 0x64 + 0x1C]
        pcnt = min(6, struct.unpack_from("<I", raw, goff + 0x94)[0])
        bcnt = count_box(raw, start=soff, box_step=0x1000)
        game = "Pokémon Argent SoulSilver" if gc == 8 else "Pokémon Or HeartGold"
        return {"ok": True, "game": game, "slot": "B" if gs else "A", "trainer_id": tid, "party": pcnt, "boxes": bcnt,
                "summary": f"{game} (Slot {'B' if gs else 'A'}) — ID {tid:05d} | Équipe : {pcnt}/6 | Boîtes PC : {bcnt}"}

    return {"ok": False, "error": "Sauvegarde Gen 4 non reconnue ou CRC-16 invalide (Diamant / Perle / Platine / HG / SS 512 Ko)."}


def local_lan_ip():
    """Renvoie l'adresse IPv4 locale LAN du PC (sans envoyer aucun paquet sur le réseau)."""
    import socket
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("10.255.255.255", 1))
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


# ------------------------------------------------------------------------------------------------ v1.5 : matériel, profils, cache shaders, captures & diagnostic

def _format_bytes(n):
    n = int(n or 0)
    if n < 1024:
        return f"{n} o"
    if n < 1024 * 1024:
        return f"{n / 1024:.1f} Ko"
    if n < 1024 * 1024 * 1024:
        return f"{n / (1024 * 1024):.1f} Mo"
    return f"{n / (1024 * 1024 * 1024):.2f} Go"


def _detect_gpu_name():
    """Nom du GPU depuis le journal OpenGL récent (rapide et exact) ou le registre Windows (aucun processus lancé)."""
    for log_path in (os.path.join(HERE, "pbr-recomp.log"), os.path.join(ROOT, "pbr-recomp.log")):
        if os.path.isfile(log_path):
            try:
                with open(log_path, encoding="utf-8", errors="ignore") as f:
                    for line in f:
                        m = re.search(r"OpenGL\s*:\s*([^(\r\n]+)", line)
                        if m:
                            name = m.group(1).strip()
                            if name and "microsoft" not in name.lower():
                                return name
            except OSError:
                pass
    if sys.platform.startswith("win"):
        try:
            import winreg
            base = r"SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}"
            gpus = []
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, base) as k:
                for i in range(16):
                    try:
                        sub = winreg.EnumKey(k, i)
                    except OSError:
                        break
                    if not sub.isdigit():
                        continue
                    try:
                        with winreg.OpenKey(k, sub) as sk:
                            desc, _ = winreg.QueryValueEx(sk, "DriverDesc")
                            if desc and "basic display" not in desc.lower():
                                gpus.append(str(desc).strip())
                    except OSError:
                        pass
            for g in gpus:
                if any(tok in g.lower() for tok in ("rtx", "gtx", "radeon rx", "arc ", "quadro")):
                    return g
            if gpus:
                return gpus[0]
        except Exception:
            pass
    return "GPU OpenGL 3.3"


def detect_hardware():
    """Détection matérielle instantanée (CPU, cœurs, AVX2, RAM, écran Hz, GPU) sans lancer de processus externe."""
    import platform
    hw = {
        "os": f"{platform.system()} {platform.release()}",
        "arch": platform.machine() or "x86_64",
        "cpu": platform.processor() or "Processeur inconnu",
        "cores": os.cpu_count() or 1,
        "avx2": cpu_has_avx2(),
        "ram_gb": 0.0,
        "gpu": _detect_gpu_name(),
        "display_w": 1920,
        "display_h": 1080,
        "display_hz": 60,
    }
    if sys.platform.startswith("win"):
        try:
            import winreg
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as k:
                hw["cpu"] = str(winreg.QueryValueEx(k, "ProcessorNameString")[0]).strip()
        except Exception:
            pass
        try:
            import ctypes
            class MEMSTAT(ctypes.Structure):
                _fields_ = [("dwLength", ctypes.c_uint32), ("dwMemoryLoad", ctypes.c_uint32),
                            ("ullTotalPhys", ctypes.c_uint64), ("ullAvailPhys", ctypes.c_uint64),
                            ("ullTotalPageFile", ctypes.c_uint64), ("ullAvailPageFile", ctypes.c_uint64),
                            ("ullTotalVirtual", ctypes.c_uint64), ("ullAvailVirtual", ctypes.c_uint64),
                            ("ullAvailExtendedVirtual", ctypes.c_uint64)]
            ms = MEMSTAT()
            ms.dwLength = ctypes.sizeof(ms)
            if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(ms)):
                hw["ram_gb"] = round(ms.ullTotalPhys / (1024 ** 3), 1)
        except Exception:
            pass
        try:
            import ctypes
            class DEVMODEW(ctypes.Structure):
                _fields_ = [("dmDeviceName", ctypes.c_wchar * 32), ("dmSpecVersion", ctypes.c_uint16),
                            ("dmDriverVersion", ctypes.c_uint16), ("dmSize", ctypes.c_uint16),
                            ("dmDriverExtra", ctypes.c_uint16), ("dmFields", ctypes.c_uint32),
                            ("dmPositionX", ctypes.c_int32), ("dmPositionY", ctypes.c_int32),
                            ("dmDisplayOrientation", ctypes.c_uint32), ("dmDisplayFixedOutput", ctypes.c_uint32),
                            ("dmColor", ctypes.c_int16), ("dmDuplex", ctypes.c_int16),
                            ("dmYResolution", ctypes.c_int16), ("dmTTOption", ctypes.c_int16),
                            ("dmCollate", ctypes.c_int16), ("dmFormName", ctypes.c_wchar * 32),
                            ("dmLogPixels", ctypes.c_uint16), ("dmBitsPerPel", ctypes.c_uint32),
                            ("dmPelsWidth", ctypes.c_uint32), ("dmPelsHeight", ctypes.c_uint32),
                            ("dmDisplayFlags", ctypes.c_uint32), ("dmDisplayFrequency", ctypes.c_uint32)]
            dm = DEVMODEW()
            dm.dmSize = ctypes.sizeof(dm)
            if ctypes.windll.user32.EnumDisplaySettingsW(None, -1, ctypes.byref(dm)):
                if dm.dmPelsWidth >= 640 and dm.dmPelsHeight >= 480:
                    hw["display_w"] = int(dm.dmPelsWidth)
                    hw["display_h"] = int(dm.dmPelsHeight)
                if 24 <= dm.dmDisplayFrequency <= 500:
                    hw["display_hz"] = int(dm.dmDisplayFrequency)
        except Exception:
            pass
    elif sys.platform.startswith("linux"):
        try:
            with open("/proc/cpuinfo", encoding="utf8", errors="ignore") as f:
                for line in f:
                    if line.lower().startswith("model name"):
                        hw["cpu"] = line.split(":", 1)[1].strip()
                        break
        except OSError:
            pass
        try:
            with open("/proc/meminfo", encoding="utf8", errors="ignore") as f:
                for line in f:
                    if line.startswith("MemTotal:"):
                        kb = int(line.split()[1])
                        hw["ram_gb"] = round(kb / (1024 ** 2), 1)
                        break
        except OSError:
            pass
    return hw


def recommend_preset(hw):
    """Suggère un profil graphique cohérent avec le matériel détecté : (clé_preset, explication)."""
    gpu = (hw.get("gpu") or "").lower()
    ram = float(hw.get("ram_gb") or 0)
    cores = int(hw.get("cores") or 1)
    high_gpu = any(t in gpu for t in ("rtx 40", "rtx 50", "rtx 307", "rtx 308", "rtx 309", "rx 7800", "rx 7900", "rx 6800", "rx 6900"))
    mid_gpu = any(t in gpu for t in ("rtx 30", "rtx 20", "gtx 16", "gtx 107", "gtx 108", "rx 6600", "rx 6700", "rx 7600", "rx 7700", "arc a7", "arc b5"))
    igpu = any(t in gpu for t in ("uhd", "iris", "vega", "radeon(tm) graphics", "610m", "680m", "780m", "hd graphics"))
    if high_gpu and ram >= 15 and cores >= 8:
        return "ultra", "GPU haut de gamme détecté : rendu 5x, TSR, SMAA, SSAO Moyen et Flux optique HQ."
    if (high_gpu or mid_gpu) and ram >= 7 and cores >= 6:
        return "quality", "GPU dédié performant : rendu 3x 1440p, MSAA 4x, FSR 1, SMAA, Bloom subtil et 144 FPS."
    if igpu or (ram > 0 and ram < 7.5) or cores <= 4:
        return "low", "Configuration légère / iGPU détectée : rendu natif 1x, VSync 60 Hz, charge GPU réduite."
    return "balanced", "Profil polyvalent 1080p : rendu 2x, MSAA 2x, CAS, Bloom subtil et fluidité 120 FPS."


def export_profile(path, st):
    """Exporte les réglages du jeu (pbr-settings.cfg) vers un profil portable."""
    with open(path, "w", encoding="utf8") as f:
        f.write(f"# Profil PBR PC Port v{VERSION}\n")
        for k in DEFAULT_SETTINGS:
            f.write(f"{k}={int(st.get(k, DEFAULT_SETTINGS[k]))}\n")


def import_profile(path):
    """Charge et valide un profil .cfg exporté. Renvoie le dictionnaire de réglages complet."""
    st = dict(DEFAULT_SETTINGS)
    found = 0
    with open(path, encoding="utf8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            k, _, v = line.partition("=")
            k = k.strip()
            if k in st:
                try:
                    st[k] = int(v.strip())
                    found += 1
                except ValueError:
                    pass
    if found == 0:
        raise PrepareError("Ce fichier ne contient aucun réglage PBR reconnu.")
    return st


def shader_cache_info():
    p = os.path.join(BUILD_DIR, "shader-cache.bin")
    if os.path.isfile(p):
        sz = os.path.getsize(p)
        return {"path": p, "exists": True, "size_bytes": sz, "size_human": _format_bytes(sz)}
    return {"path": p, "exists": False, "size_bytes": 0, "size_human": "0 o"}


def clear_shader_cache():
    info = shader_cache_info()
    if not info["exists"]:
        return False, "Aucun cache de shaders à supprimer."
    try:
        os.remove(info["path"])
        return True, f"Cache supprimé ({info['size_human']} libérés)."
    except OSError as e:
        return False, f"Impossible de supprimer le cache (jeu en cours ?) : {e}"


def list_screenshots():
    """Liste les captures d'écran (screenshots/*.png et *.bmp), les plus récentes d'abord."""
    sdir = os.path.join(ROOT, "screenshots")
    if not os.path.isdir(sdir):
        return []
    out = []
    for fn in os.listdir(sdir):
        if os.path.splitext(fn)[1].lower() not in (".png", ".bmp"):
            continue
        p = os.path.join(sdir, fn)
        if not os.path.isfile(p):
            continue
        try:
            st = os.stat(p)
            out.append({"name": fn, "path": p, "size_bytes": st.st_size,
                        "size_human": _format_bytes(st.st_size), "mtime": st.st_mtime})
        except OSError:
            pass
    out.sort(key=lambda x: x["mtime"], reverse=True)
    return out


def delete_screenshot(path):
    """Supprime une capture située strictement dans screenshots/."""
    sdir = os.path.realpath(os.path.join(ROOT, "screenshots"))
    real = os.path.realpath(path)
    if not real.startswith(sdir + os.sep) or not os.path.isfile(real):
        raise PrepareError("Capture introuvable ou hors du dossier screenshots/.")
    os.remove(real)


def run_diagnostics(cfg):
    """System Doctor : vérifie disque, empreintes, compilateur, fraîcheur du binaire, AVX2, cache shaders, sauvegarde et matériel."""
    rows = []
    gdir = game_dir(cfg)
    dok, dmsg = check_game_dir(gdir) if os.path.isdir(gdir) else (False, "Non extrait")
    rows.append(("Disque européen (RPBP01)", "ok" if dok else "err", dmsg))

    sym = find_symbols()
    rows.append(("Table des symboles", "ok" if sym else "warn", sym or "Sera téléchargée au premier build"))

    gcc = find_gcc(cfg)
    rows.append(("Compilateur C (GCC/Clang)", "ok" if gcc else "warn", gcc or "Installé automatiquement à la préparation"))

    ext_tool = find_dolphin_tool(cfg) or find_nodtool()
    rows.append(("Extracteur d'image Wii", "ok" if ext_tool else "warn", ext_tool or "nodtool téléchargé automatiquement"))

    exe = find_exe()
    if exe:
        cur, old = source_stamps(), read_stamp()
        fresh = (old == cur) or (old is None)
        variant = "AVX2 (x86-64-v3)" if "_v3" in os.path.basename(exe) else "Standard (x86-64)"
        if fresh:
            rows.append(("Exécutable compilé", "ok", f"{os.path.basename(exe)} [{variant}] — à jour"))
        else:
            rows.append(("Exécutable compilé", "warn", f"{os.path.basename(exe)} — sources modifiées, recompilation recommandée"))
    else:
        rows.append(("Exécutable compilé", "err", "Absent — cliquez sur « Préparer le jeu »"))

    shc = shader_cache_info()
    rows.append(("Cache shaders OpenGL", "ok" if shc["exists"] else "warn",
                 f"{shc['size_human']} ({os.path.basename(shc['path'])})" if shc["exists"] else "Pas encore créé (créé au 1er lancement)"))

    if save_present():
        sp = os.path.join(NAND_DIR, "GeniusPbr", "PbrSaveData")
        rows.append(("Sauvegarde Wii", "ok", f"Présente ({_format_bytes(os.path.getsize(sp))})"))
    else:
        rows.append(("Sauvegarde Wii", "warn", "Aucune (créée automatiquement à la 1re partie)"))

    packs = list_mod_packs(cfg)
    act_packs = sum(1 for p in packs if p["enabled"])
    rows.append(("Packs de textures / Mods", "ok", f"{act_packs}/{len(packs)} actif(s)"))

    hw = detect_hardware()
    rows.append(("Matériel détecté", "ok",
                 f"{hw['cpu']} ({hw['cores']} threads, AVX2={'oui' if hw['avx2'] else 'non'}) · {hw['ram_gb']} Go RAM · {hw['gpu']} · {hw['display_w']}×{hw['display_h']}@{hw['display_hz']} Hz"))
    return rows

