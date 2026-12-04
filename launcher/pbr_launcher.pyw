"""Lanceur du portage natif de Pokémon Battle Revolution (Windows, Linux, macOS) — v1.5.0.

Aucun contenu du jeu n'est fourni ni téléchargé : le lanceur prend VOTRE image de disque
(ISO, RVZ, WIA, GCZ, WBFS, CISO ou dossier déjà extrait), l'extrait automatiquement,
génère puis compile le jeu sur votre machine, et le lance. Les réglages sont partagés
avec le menu en jeu (F1) via pbr-settings.cfg.

  python launcher/pbr_launcher.pyw                     interface graphique
  python launcher/pbr_launcher.pyw --status            état des prérequis
  python launcher/pbr_launcher.pyw --prepare IMAGE     extraction + génération + compilation
  python launcher/pbr_launcher.pyw --play              lance le jeu
  python launcher/pbr_launcher.pyw --print-cmd         affiche la ligne de commande
"""
import datetime
import os
import re
import shutil
import subprocess
import sys
import threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pbr_core as core   # noqa: E402

try:
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk
except ImportError:   # Python sans Tk : seules les options en ligne de commande fonctionnent
    tk = None

# -------------------------------------------------------------------------------- listes d'options

WINDOWS = [
    ("1024 x 768", (1024, 768)),
    ("1280 x 720 (HD)", (1280, 720)),
    ("1280 x 960", (1280, 960)),
    ("1600 x 900", (1600, 900)),
    ("1600 x 1200", (1600, 1200)),
    ("1920 x 1080 (Full HD)", (1920, 1080)),
    ("2560 x 1440 (QHD)", (2560, 1440)),
    ("3840 x 2160 (4K UHD)", (3840, 2160)),
    ("Personnalisée…", None),
]
SCALES = [
    ("1x — Natif Wii (640x528)", 1),
    ("2x — HD (1280x1056)", 2),
    ("3x — 1440p (1920x1584)", 3),
    ("4x — QHD+ (2560x2112)", 4),
    ("5x — ~4K (3200x2640)", 5),
    ("6x — 4K+ (très lourd)", 6),
    ("8x — Extrême (5120x4224)", 8),
]
MSAAS = [("Désactivé", 0), ("2x MSAA matériel", 2), ("4x MSAA matériel", 4), ("8x MSAA matériel", 8)]
UPSCALE = [
    ("Bilinéaire (d'origine)", 0),
    ("AMD FSR 1 (EASU + RCAS)", 1),
    ("NVIDIA Image Scaling (NIS)", 2),
    ("AMD FidelityFX CAS", 3),
    ("Qualcomm Snapdragon GSR v1", 4),
    ("Temporal Super Resolution (TSR)", 5),
    ("Lanczos-3 (haute précision)", 6),
]
SHARP = [("Maximale", 0), ("Forte", 1), ("Moyenne", 2), ("Faible", 3), ("Minimale", 4)]
AAS = [("Désactivé", 0), ("FXAA standard", 1), ("FXAA fort", 2), ("SMAA (haute qualité)", 3)]
ANISO = [("Désactivé (d'origine)", 0), ("2x", 2), ("4x", 4), ("8x", 8), ("16x", 16)]
TEXFILTERS = [("Auto (jeu)", 0), ("Bilinéaire forcé", 1), ("Plus proche (pixel-art)", 2)]
SSAOS = [("Désactivé", 0), ("Subtil (léger)", 1), ("Moyen (profondeur)", 2)]
BLOOMS = [("Désactivé", 0), ("Subtil", 1), ("Fort", 2)]
FPSCAPS = [
    ("60 FPS (natif Wii)", 60),
    ("90 FPS", 90),
    ("120 FPS", 120),
    ("144 FPS", 144),
    ("165 FPS", 165),
    ("240 FPS", 240),
    ("Auto (fréquence écran)", 0),
    ("Illimité (déverrouillé)", -1),
]
FRAMEGENS = [
    ("Désactivé (répétition 60 Hz)", 0),
    ("Standard (Flux optique GPU)", 1),
    ("Haute qualité (Flux optique lissé)", 2),
]
HUDS = [("Masqué", 0), ("Compact (FPS)", 1), ("Télémétrie + Graphe 60 trames (F3)", 2)]
HUD_POS = [("Haut gauche", 0), ("Haut droite", 1), ("Bas gauche", 2), ("Bas droite", 3)]
TONEMAPS = [
    ("Désactivé (couleurs d'origine)", 0),
    ("ACES Filmic (cinéma)", 1),
    ("Reinhard HDR (équilibré)", 2),
    ("Pokétopia vif (contraste chaud)", 3),
]
COLORBLINDS = [
    ("Désactivé", 0),
    ("Protanopie (rouge-vert)", 1),
    ("Deutéranopie (vert-rouge)", 2),
    ("Tritanopie (bleu-jaune)", 3),
]
CRTS = [("Désactivé", 0), ("Scanlines fines", 1), ("Écran CRT (grille + vignette)", 2)]
ASPECTS = [
    ("Format conservé (4:3 ou 16:9)", 0),
    ("Étiré à la fenêtre", 1),
    ("Pixels entiers (bordures noires possibles)", 2),
    ("Ultrawide 21:9", 3),
    ("4:3 forcé", 4),
]
MONITORS = [("Principal (Auto)", 0), ("Écran 1", 1), ("Écran 2", 2), ("Écran 3", 3), ("Écran 4", 4)]
AUDIOBUFS = [("Faible latence (45 ms)", 0), ("Standard (90 ms)", 1), ("Tampon sûr (140 ms)", 2)]
RUMBLESTRS = [("25 %", 25), ("50 %", 50), ("75 %", 75), ("100 %", 100)]
FFSPEEDS = [("2x", 2), ("3x", 3), ("4x", 4), ("Illimitée", 0)]
LANGS = [("Anglais", 1), ("Allemand", 2), ("Français", 3), ("Espagnol", 4), ("Italien", 5), ("Néerlandais", 6)]
SOUNDS = [("Mono", 0), ("Stéréo", 1), ("Surround", 2)]

THEMES = {
    "sombre": dict(
        BG="#0b0e14", SIDEBAR="#101520", SIDEBAR_HOV="#172033", SIDEBAR_ACT="#1b2944",
        CARD="#141a26", CARD2="#1b2334", BORDER="#243047", HERO="#101f3d", HERO_LINE="#213c73",
        FG="#eef2f8", MUTED="#8a96b0", ACCENT="#f2c12e", ACCENT_HOV="#ffd147",
        ACCENT2="#3a6ee8", ACCENT2_HOV="#5080f5", OK="#34d399", WARN="#f59e0b", ERR="#f87171",
    ),
    "clair": dict(
        BG="#f2f5fa", SIDEBAR="#e6ecf6", SIDEBAR_HOV="#d8e2f2", SIDEBAR_ACT="#c7d6f0",
        CARD="#ffffff", CARD2="#eef2f9", BORDER="#ccd6e8", HERO="#18336b", HERO_LINE="#2a52a3",
        FG="#111827", MUTED="#52607a", ACCENT="#d49e00", ACCENT_HOV="#e6ad00",
        ACCENT2="#2552c2", ACCENT2_HOV="#3664d8", OK="#15803d", WARN="#b45309", ERR="#dc2626",
    ),
}

STRINGS = {
    "fr": {
        "nav_home": "Accueil", "nav_graphics": "Rendu & FPS", "nav_image": "Affichage & Image",
        "nav_audio": "Audio & Wii", "nav_pads": "Contrôles", "nav_mods": "Mods & Textures",
        "nav_saves": "Sauvegardes & DS", "nav_network": "Wi-Fi LAN", "nav_shots": "Captures",
        "nav_tools": "Diagnostic & Outils",
        "play": "JOUER", "prepare": "Préparer le jeu", "cancel": "Annuler",
        "ready": "Prêt à jouer", "not_ready": "À préparer", "preparing": "Préparation…", "running": "Jeu en cours",
        "open_dir": "Dossier", "open_shots": "Captures", "open_log": "Journal",
        "search_ph": "Rechercher (Ctrl+F)…",
        "hero_sub": "Recompilation statique native OpenGL 3.3 / GLES 3.2 — sans émulateur. Utilise votre propre disque européen (RPBP01).",
        "presets_title": "Préréglages graphiques rapides (appliqués immédiatement)",
        "p_low_t": "Performance APU", "p_low_d": "1x · MSAA Off · 60 FPS\niGPU / configs légères",
        "p_bal_t": "Équilibré 1080p", "p_bal_d": "2x · MSAA 2x · CAS · Bloom\nFlux optique 120 FPS",
        "p_qual_t": "Qualité 1440p", "p_qual_d": "3x · MSAA 4x · FSR1 · SMAA\nSSAO · ACES · 144 FPS",
        "p_ult_t": "Ultra 4K", "p_ult_d": "5x · MSAA 4x · TSR · SMAA\nSSAO Moyen · Bloom Fort",
        "p_pur_t": "Fidèle Wii", "p_pur_d": "2x · Lanczos-3 · 60 Hz\nFaible latence · sans FX",
        "disc_title": "Votre image de disque (tous formats Wii pris en charge)",
        "disc_hint": "Formats reconnus : .iso, .rvz, .wia, .gcz, .wbfs, .ciso ou dossier extrait (sys + files). "
                     "L'extracteur (nodtool) et le compilateur (MinGW-w64) sont téléchargés automatiquement sur Windows si absents.",
    },
    "en": {
        "nav_home": "Home", "nav_graphics": "Render & FPS", "nav_image": "Display & Image",
        "nav_audio": "Audio & Wii", "nav_pads": "Controls", "nav_mods": "Mods & Textures",
        "nav_saves": "Saves & DS", "nav_network": "Wi-Fi LAN", "nav_shots": "Screenshots",
        "nav_tools": "Doctor & Tools",
        "play": "PLAY", "prepare": "Prepare Game", "cancel": "Cancel",
        "ready": "Ready to Play", "not_ready": "Setup Needed", "preparing": "Preparing…", "running": "Game Running",
        "open_dir": "Folder", "open_shots": "Screenshots", "open_log": "Log",
        "search_ph": "Search any setting (Ctrl+F)…",
        "hero_sub": "Native OpenGL 3.3 / GLES 3.2 static recompilation — no emulator. Uses your own European disc (RPBP01).",
        "presets_title": "Quick Graphics Presets (one-click)",
        "p_low_t": "APU Performance", "p_low_d": "1x · MSAA Off · 60 FPS\nLow-spec / iGPU friendly",
        "p_bal_t": "Balanced 1080p", "p_bal_d": "2x · MSAA 2x · CAS · Bloom\n120 FPS Optical Flow",
        "p_qual_t": "Quality 1440p", "p_qual_d": "3x · MSAA 4x · FSR 1 · SMAA\nSSAO · ACES · 144 FPS",
        "p_ult_t": "Ultra 4K", "p_ult_d": "5x · MSAA 4x · TSR · SMAA\nMedium SSAO · Strong Bloom",
        "p_pur_t": "Wii Purist", "p_pur_d": "2x · Lanczos-3 · 60 Hz\nLow-latency · clean image",
        "disc_title": "Your Disc Image (all Wii formats supported)",
        "disc_hint": "Supported formats: .iso, .rvz, .wia, .gcz, .wbfs, .ciso or extracted folder (sys + files). "
                     "Disc extractor (nodtool) and compiler (MinGW-w64) are downloaded automatically on Windows if needed.",
    },
}

NAV_ITEMS = [
    ("home", "nav_home", "Tableau de bord, détecteur matériel, préréglages et disque"),
    ("graphics", "nav_graphics", "Résolution 1x-8x, MSAA, FSR/NIS/CAS/SGSR/TSR/Lanczos-3, filtrage, > 60 FPS, faible latence"),
    ("image", "nav_image", "Moniteur, 21:9, overscan, Bloom, débandement, étalonnage, daltonisme, vignette, grain, CRT"),
    ("audio", "nav_audio", "Volume, muet arrière-plan, tampon latence, largeur stéréo, limiteur, langue et horloge Wii"),
    ("pads", "nav_pads", "Vibrations, sensibilité pointeur, zone morte, confinement souris, avance rapide F2, manettes 1-4"),
    ("mods", "nav_mods", "Packs de textures (.otr, .o2r, .zip, dossiers Dolphin) et extraction PNG"),
    ("saves", "nav_saves", "Sauvegarde Wii, import Dolphin et inspecteur de sauvegarde Nintendo DS Gen 4"),
    ("network", "nav_network", "Multijoueur PC-à-PC en UDP (LAN, Internet ou VPN, 2 fenêtres locales)"),
    ("shots", "nav_shots", "Galerie des captures d'écran PNG (F12) avec aperçu et gestion"),
    ("tools", "nav_tools", "Diagnostic System Doctor, profils .cfg, cache shaders, benchmark 15 s, journaux"),
]

# Index de recherche instantanée : (mots-clés, libellé affiché, clé de page)
SEARCH_INDEX = [
    ("resolution scale interne 4k 1440p 1080p", "Résolution interne (1x à 8x)", "graphics"),
    ("msaa antialiasage materiel", "Antialiasage matériel (MSAA 2x/4x/8x)", "graphics"),
    ("upscaler fsr nis cas sgsr tsr lanczos netteté", "Upscaler GPU (FSR / NIS / CAS / SGSR / TSR / Lanczos-3)", "graphics"),
    ("fxaa smaa post antialiasage", "Post-antialiasage (FXAA / SMAA)", "graphics"),
    ("anisotrope filtrage texture mipmap lod bias pixel", "Filtrage anisotrope, Mode textures & Biais LOD", "graphics"),
    ("ssao occlusion ambiante ombres", "Occlusion ambiante (SSAO)", "graphics"),
    ("fps cadence 120 144 240 framegen flux optique", "Cadence > 60 FPS & Flux optique GPU", "graphics"),
    ("vsync synchronisation verticale dechirement", "Synchronisation verticale (VSync)", "graphics"),
    ("latence lowlat faible reactivite cpu gp", "Mode faible latence CPU/GP (0 image)", "graphics"),
    ("hud telemetrie graphe coin position f3", "HUD performances & Graphe 60 trames (position)", "graphics"),
    ("fenetre taille moniteur ecran multi plein ecran", "Fenêtre, Moniteur cible & Plein écran", "image"),
    ("format aspect 16:9 4:3 21:9 ultrawide overscan bordure", "Format d'écran (16:9 / 21:9 / 4:3) & Overscan", "image"),
    ("bloom halo lumineux lueur", "Bloom (halo lumineux)", "image"),
    ("tonemap aces reinhard poketopia hdr", "Tone Mapping HDR (ACES / Reinhard / Pokétopia)", "image"),
    ("deband debandement degradé ciel", "Débandement (Debanding 8 bits)", "image"),
    ("luminosite contraste saturation vibrance gamma couleur", "Étalonnage couleur (Luminosité, Contraste, Vibrance, Gamma)", "image"),
    ("daltonisme colorblind protanopie deuteranopie tritanopie accessibilite", "Filtre daltonisme (Protan / Deutan / Tritan)", "image"),
    ("vignette grain pellicule crt scanlines", "Vignette, Grain pellicule & Filtre rétro CRT", "image"),
    ("volume son muet arriere plan bgmute", "Volume principal & Coupure en arrière-plan", "audio"),
    ("reverb reverberation axfx", "Réverbération audio AXFX", "audio"),
    ("tampon latence audio 45 90 140 ms craquement", "Tampon de latence audio (45 / 90 / 140 ms)", "audio"),
    ("stereo largeur mid side mono surround", "Largeur stéréo Mid/Side & Mode sonore Wii", "audio"),
    ("limiteur crete saturation", "Limiteur de crêtes doux", "audio"),
    ("langue horloge date console wii", "Langue et Date/Heure de la console Wii", "audio"),
    ("vibration rumble intensite retour haptique", "Vibrations manette & Intensité (25-100 %)", "pads"),
    ("pointeur sensibilite stick deadzone zone morte inverser y", "Pointeur stick droit (Sensibilité, Zone morte, Inverser Y)", "pads"),
    ("souris curseur confiner clipcursor", "Curseur système & Confinement souris (ClipCursor)", "pads"),
    ("avance rapide f2 vitesse multiplicateur", "Vitesse avance rapide F2 (2x / 3x / 4x / Illimitée)", "pads"),
    ("manette pad xinput directinput mapping touches", "Mapping des manettes 1 à 4 (pbr-padmap.cfg)", "pads"),
    ("mod pack texture otr o2r zip dump", "Gestionnaire de mods & packs de textures", "mods"),
    ("sauvegarde wii dolphin nand backup restaurer", "Sauvegarde Wii & Import Dolphin", "saves"),
    ("ds diamant perle platine heartgold soulsilver sav dsv", "Importation Nintendo DS Gen 4 (.sav / .dsv)", "saves"),
    ("wifi reseau lan udp multijoueur port pair ip", "Multijoueur Wi-Fi PC-à-PC (UDP)", "network"),
    ("capture screenshot png galerie f12", "Galerie des captures d'écran (F12)", "shots"),
    ("diagnostic doctor systeme materiel gpu cpu", "System Doctor (diagnostic complet)", "tools"),
    ("profil exporter importer cfg sauvegarde reglages", "Exporter / Importer un profil de réglages (.cfg)", "tools"),
    ("shader cache vider compiler benchmark fps", "Cache shaders OpenGL & Benchmark 15 s", "tools"),
    ("journal log pgo priorite arriere plan pause", "Journaux, PGO, Priorité haute & Pause arrière-plan", "tools"),
]

CONTROLS_TEXT = (
    "Souris : pointeur Wiimote (curseur Poké Ball) · Clic gauche = A · Clic droit / molette = B · Molette = Haut/Bas.\n"
    "Clavier : Entrée / Espace = A · Retour / X / C = B · Flèches / ZQSD = Croix · 1 / 2 · + / - (P / M) · Échap / Tab = HOME.\n"
    "Manettes 1 à 4 : XInput (Xbox), DirectInput (PlayStation, Switch Pro) et SDL2 (Linux/macOS/Android), stick droit = pointeur.\n"
    "Raccourcis en jeu : F1 (ou Back+Start) = Menu 7 onglets · F2 = Avance rapide · F3 = HUD + graphe 60 trames · "
    "F11 / Alt+Entrée = Plein écran · F12 = Capture PNG (screenshots/)."
)


def parse_clock(txt):
    """« JJ/MM/AAAA HH:MM » (ou vide = horloge du PC) -> AAAAMMJJHHMM ; ValueError si invalide."""
    txt = txt.strip()
    if not txt:
        return 0
    d = datetime.datetime.strptime(txt, "%d/%m/%Y %H:%M")
    if not 2000 <= d.year <= 2035:
        raise ValueError("année hors de 2000-2035")
    return int(d.strftime("%Y%m%d%H%M"))


def format_clock(v):
    v = int(v or 0)
    if not v:
        return ""
    s = "%012d" % v
    return "%s/%s/%s %s:%s" % (s[6:8], s[4:6], s[0:4], s[8:10], s[10:12])


def _asset(name):
    p = os.path.join(core.HERE, "assets", name)
    return p if os.path.isfile(p) else ""


def _combo_label(choices, val, fallback=None):
    return next((n for n, v in choices if v == val), fallback or choices[0][0])


def _draw_nav_icon(canvas, key, fg):
    """Icône géométrique vectorielle 16x16 nette (zéro emoji, zéro icône floue)."""
    canvas.delete("all")
    if key == "home":
        canvas.create_polygon(8, 2, 14, 7, 14, 14, 2, 14, 2, 7, outline=fg, fill="", width=1.4)
        canvas.create_rectangle(6, 9, 10, 14, outline=fg, width=1.2)
    elif key == "graphics":
        for y, cx in ((4, 6), (8, 11), (12, 5)):
            canvas.create_line(2, y, 14, y, fill=fg, width=1.3)
            canvas.create_oval(cx - 2, y - 2, cx + 2, y + 2, fill=fg, outline=fg)
    elif key == "image":
        canvas.create_rectangle(2, 3, 14, 13, outline=fg, width=1.4)
        canvas.create_oval(5, 5, 8, 8, outline=fg, width=1.2)
        canvas.create_line(3, 12, 7, 8, 10, 10, 13, 6, fill=fg, width=1.3)
    elif key == "audio":
        canvas.create_polygon(2, 6, 6, 6, 10, 3, 10, 13, 6, 10, 2, 10, outline=fg, fill="", width=1.3)
        canvas.create_arc(9, 4, 14, 12, start=-50, extent=100, style="arc", outline=fg, width=1.3)
    elif key == "pads":
        canvas.create_rectangle(2, 5, 14, 12, outline=fg, width=1.4)
        canvas.create_line(5, 7, 5, 10, fill=fg, width=1.4)
        canvas.create_line(3.5, 8.5, 6.5, 8.5, fill=fg, width=1.4)
        canvas.create_oval(10, 7, 12, 9, fill=fg, outline=fg)
        canvas.create_oval(11, 9, 13, 11, fill=fg, outline=fg)
    elif key == "mods":
        canvas.create_polygon(8, 2, 14, 5, 8, 8, 2, 5, outline=fg, fill="", width=1.3)
        canvas.create_line(2, 8.5, 8, 11.5, 14, 8.5, fill=fg, width=1.3)
        canvas.create_line(2, 11.5, 8, 14.5, 14, 11.5, fill=fg, width=1.3)
    elif key == "saves":
        canvas.create_rectangle(3, 2, 13, 14, outline=fg, width=1.4)
        canvas.create_rectangle(5, 2, 11, 6, outline=fg, width=1.1)
        canvas.create_rectangle(5, 9, 11, 14, outline=fg, width=1.1)
    elif key == "network":
        canvas.create_arc(2, 3, 14, 15, start=40, extent=100, style="arc", outline=fg, width=1.3)
        canvas.create_arc(4.5, 6, 11.5, 13, start=40, extent=100, style="arc", outline=fg, width=1.3)
        canvas.create_oval(7, 11, 9, 13, fill=fg, outline=fg)
    elif key == "shots":
        canvas.create_rectangle(2, 4, 14, 13, outline=fg, width=1.4)
        canvas.create_line(5, 4, 6.5, 2, 9.5, 2, 11, 4, fill=fg, width=1.3)
        canvas.create_oval(5.5, 6, 10.5, 11, outline=fg, width=1.3)
    else:
        canvas.create_oval(4, 4, 12, 12, outline=fg, width=1.4)
        for ang in ((8, 1, 8, 3), (8, 13, 8, 15), (1, 8, 3, 8), (13, 8, 15, 8)):
            canvas.create_line(*ang, fill=fg, width=1.4)


# -------------------------------------------------------------------------------- interface graphique

class App(tk.Tk if tk else object):
    def __init__(self):
        super().__init__()
        self.cfg = core.load_config()
        self.st = core.load_settings()
        self.theme_name = self.cfg.get("theme", "sombre")
        if self.theme_name not in THEMES:
            self.theme_name = "sombre"
        self.ui_lang = self.cfg.get("ui_lang", "fr")
        if self.ui_lang not in STRINGS:
            self.ui_lang = "fr"
        self.pal = dict(THEMES[self.theme_name])
        self.hw = core.detect_hardware()
        self.rec_preset, self.rec_reason = core.recommend_preset(self.hw)
        self.proc = None
        self.logf = None
        self.busy = False
        self.cancel = False
        self.current_page = "home"
        self._session_lines = []
        self._nav_widgets = {}
        self._pages = {}
        self._page_canvases = {}
        self._search_popup = None
        self._shot_preview_img = None
        self._shot_paths = {}

        self.title("Pokémon Battle Revolution — Portage PC v" + core.VERSION)
        self.configure(bg=self.pal["BG"])
        if _asset("pbr.ico") and sys.platform.startswith("win"):
            try:
                self.iconbitmap(default=_asset("pbr.ico"))
            except tk.TclError:
                pass

        wx, wy, ww, wh = 0, 0, self.winfo_screenwidth(), self.winfo_screenheight() - 48
        if sys.platform.startswith("win"):
            try:
                import ctypes
                from ctypes import wintypes
                r = wintypes.RECT()
                if ctypes.windll.user32.SystemParametersInfoW(0x30, 0, ctypes.byref(r), 0):
                    wx, wy, ww, wh = r.left, r.top, r.right - r.left, r.bottom - r.top
            except Exception:
                pass
        win_w = min(1140, max(960, ww - 70))
        win_h = min(800, max(640, wh - 60))
        self.geometry("%dx%d+%d+%d" % (win_w, win_h, wx + max(0, (ww - win_w) // 2), wy + max(0, (wh - win_h) // 2)))
        self.minsize(920, 620)

        self._style()
        self._build()
        self._refresh()
        self._select_initial_page()
        self.bind_all("<Control-f>", self._focus_search)
        self.bind_all("<Control-F>", self._focus_search)
        self.after(20, self._apply_win_titlebar)

    def _apply_win_titlebar(self):
        if not sys.platform.startswith("win"):
            return
        try:
            import ctypes
            hwnd = ctypes.windll.user32.GetParent(self.winfo_id())
            val = ctypes.c_int(1 if self.theme_name == "sombre" else 0)
            for attr in (20, 19):
                if ctypes.windll.dwmapi.DwmSetWindowAttribute(hwnd, attr, ctypes.byref(val), ctypes.sizeof(val)) == 0:
                    break
        except Exception:
            pass

    def _tr(self, key):
        return STRINGS[self.ui_lang].get(key, STRINGS["fr"].get(key, key))

    def _select_initial_page(self):
        env_tab = (os.environ.get("PBR_TAB") or "").strip().lower()
        aliases = {
            "jeu": "home", "home": "home", "accueil": "home",
            "graphismes": "graphics", "graphics": "graphics", "rendu": "graphics",
            "image": "image", "affichage": "image",
            "son": "audio", "audio": "audio", "console wii": "audio", "wii": "audio",
            "manettes": "pads", "pads": "pads", "controllers": "pads", "controles": "pads",
            "mods": "mods",
            "sauvegardes": "saves", "saves": "saves", "ds": "saves",
            "wifi": "network", "wi-fi": "network", "network": "network", "réseau": "network",
            "captures": "shots", "shots": "shots", "screenshots": "shots",
            "avancé": "tools", "outils": "tools", "tools": "tools", "logs": "tools", "doctor": "tools",
        }
        self._show_page(aliases.get(env_tab, self.current_page))

    # ------------------------------------------------------------------ styles
    def _style(self):
        p = self.pal
        st = ttk.Style(self)
        st.theme_use("clam")
        ui_font = "Segoe UI" if sys.platform.startswith("win") else ("SF Pro Text" if sys.platform == "darwin" else "DejaVu Sans")
        ui_semi = "Segoe UI Semibold" if sys.platform.startswith("win") else ui_font
        self._f_ui, self._f_semi = ui_font, ui_semi
        st.configure(".", background=p["BG"], foreground=p["FG"], fieldbackground=p["CARD2"],
                     bordercolor=p["BORDER"], lightcolor=p["CARD"], darkcolor=p["CARD"], font=(ui_font, 10))
        st.configure("TFrame", background=p["BG"])
        st.configure("Card.TFrame", background=p["CARD"])
        st.configure("Card2.TFrame", background=p["CARD2"])
        st.configure("Hero.TFrame", background=p["HERO"])
        st.configure("Bar.TFrame", background=p["SIDEBAR"])
        st.configure("TLabel", background=p["BG"], foreground=p["FG"], font=(ui_font, 10))
        st.configure("Card.TLabel", background=p["CARD"], foreground=p["FG"], font=(ui_font, 10))
        st.configure("CardBold.TLabel", background=p["CARD"], foreground=p["FG"], font=(ui_semi, 10))
        st.configure("Muted.TLabel", background=p["CARD"], foreground=p["MUTED"], font=(ui_font, 9))
        st.configure("BgMuted.TLabel", background=p["BG"], foreground=p["MUTED"], font=(ui_font, 9))
        st.configure("BarMuted.TLabel", background=p["SIDEBAR"], foreground=p["MUTED"], font=(ui_font, 9))
        st.configure("H.TLabel", background=p["CARD"], foreground=p["ACCENT"], font=(ui_semi, 11))
        st.configure("PageTitle.TLabel", background=p["BG"], foreground=p["FG"], font=(ui_semi, 15))
        st.configure("TCheckbutton", background=p["CARD"], foreground=p["FG"], font=(ui_font, 10))
        st.map("TCheckbutton", background=[("active", p["CARD"])],
               indicatorcolor=[("selected", p["ACCENT"]), ("!selected", p["CARD2"])])
        st.configure("TCombobox", fieldbackground=p["CARD2"], background=p["CARD2"], foreground=p["FG"],
                     arrowcolor=p["ACCENT"], bordercolor=p["BORDER"], padding=5)
        st.map("TCombobox",
               fieldbackground=[("readonly", p["CARD2"])],
               foreground=[("readonly", p["FG"])],
               selectbackground=[("readonly", p["CARD2"])],
               selectforeground=[("readonly", p["FG"])])
        self.option_add("*TCombobox*Listbox.background", p["CARD2"])
        self.option_add("*TCombobox*Listbox.foreground", p["FG"])
        self.option_add("*TCombobox*Listbox.selectBackground", p["ACCENT2"])
        self.option_add("*TCombobox*Listbox.selectForeground", "#ffffff")
        st.configure("TButton", background=p["ACCENT2"], foreground="#ffffff", font=(ui_semi, 9),
                     padding=(12, 6), borderwidth=0)
        st.map("TButton", background=[("active", p["ACCENT2_HOV"]), ("disabled", p["CARD2"])],
               foreground=[("disabled", p["MUTED"])])
        st.configure("Sub.TButton", background=p["CARD2"], foreground=p["FG"], font=(ui_font, 9),
                     padding=(10, 6), borderwidth=1)
        st.map("Sub.TButton", background=[("active", p["SIDEBAR_HOV"]), ("disabled", p["CARD2"])],
               foreground=[("disabled", p["MUTED"])])
        st.configure("Play.TButton", background=p["ACCENT"], foreground="#111520",
                     font=(ui_semi, 12), padding=(32, 9), borderwidth=0)
        st.map("Play.TButton", background=[("active", p["ACCENT_HOV"]), ("disabled", p["CARD2"])],
               foreground=[("disabled", p["MUTED"])])
        st.configure("TEntry", fieldbackground=p["CARD2"], foreground=p["FG"], insertcolor=p["FG"],
                     bordercolor=p["BORDER"], padding=5)
        st.configure("Horizontal.TScale", background=p["CARD"], troughcolor=p["CARD2"])
        st.configure("TProgressbar", background=p["ACCENT"], troughcolor=p["CARD2"], thickness=6)
        st.configure("Treeview", background=p["CARD2"], fieldbackground=p["CARD2"], foreground=p["FG"],
                     rowheight=26, borderwidth=0, font=(ui_font, 9))
        st.configure("Treeview.Heading", background=p["SIDEBAR"], foreground=p["ACCENT"],
                     font=(ui_semi, 9), relief="flat")
        st.map("Treeview", background=[("selected", p["ACCENT2"])], foreground=[("selected", "#ffffff")])
        st.configure("Vertical.TScrollbar", background=p["BORDER"], troughcolor=p["SIDEBAR"],
                     arrowcolor=p["MUTED"], bordercolor=p["SIDEBAR"], lightcolor=p["BORDER"], darkcolor=p["BORDER"])
        st.map("Vertical.TScrollbar", background=[("active", p["ACCENT2"])])

    # ------------------------------------------------------------------ widgets utilitaires
    def _card(self, parent, title=None):
        outer = tk.Frame(parent, bg=self.pal["CARD"], highlightbackground=self.pal["BORDER"],
                         highlightthickness=1, bd=0)
        outer.pack(fill="x", pady=(0, 12))
        inner = ttk.Frame(outer, style="Card.TFrame", padding=(16, 12))
        inner.pack(fill="both", expand=True)
        if title:
            hdr = tk.Frame(inner, bg=self.pal["CARD"])
            hdr.grid(row=0, column=0, columnspan=6, sticky="ew", pady=(0, 9))
            tk.Frame(hdr, bg=self.pal["ACCENT"], width=3, height=15).pack(side="left", padx=(0, 8))
            ttk.Label(hdr, text=title, style="H.TLabel").pack(side="left")
        inner.columnconfigure(1, weight=1)
        return inner

    def _combo(self, parent, row, col, label, choices, current, width=32, fallback=None):
        ttk.Label(parent, text=label, style="Card.TLabel").grid(row=row, column=col, sticky="w", pady=4, padx=(0, 12))
        var = tk.StringVar(value=_combo_label(choices, current, fallback))
        cb = ttk.Combobox(parent, textvariable=var, values=[n for n, _ in choices], state="readonly", width=width)
        cb.grid(row=row, column=col + 1, sticky="w", pady=4, padx=(0, 16))
        return var

    def _check(self, parent, row, text, value, col=0, span=6):
        var = tk.BooleanVar(value=bool(value))
        ttk.Checkbutton(parent, text=text, variable=var).grid(row=row, column=col, columnspan=span, sticky="w", pady=2)
        return var

    def _slider(self, parent, row, label, val, lo, hi, unit="%", length=300):
        ttk.Label(parent, text=label, style="Card.TLabel").grid(row=row, column=0, sticky="w", pady=4, padx=(0, 12))
        var = tk.IntVar(value=int(val))
        fmt = (lambda x: f"{x:+d}{unit}" if unit == " LOD" else f"{x} {unit}".strip())
        box = ttk.Frame(parent, style="Card.TFrame")
        box.grid(row=row, column=1, columnspan=3, sticky="w", pady=4)
        lbl = ttk.Label(box, text=fmt(var.get()), style="CardBold.TLabel", width=8)
        ttk.Scale(box, from_=lo, to=hi, variable=var, orient="horizontal", length=length,
                  command=lambda v, l=lbl, x=var, f=fmt: (x.set(int(round(float(v)))), l.configure(text=f(x.get())))).pack(side="left", padx=(0, 10))
        lbl.pack(side="left")
        return var, lbl

    def _make_scroll_page(self, key):
        holder = ttk.Frame(self.page_stack, style="TFrame")
        canvas = tk.Canvas(holder, bg=self.pal["BG"], highlightthickness=0, bd=0)
        sb = ttk.Scrollbar(holder, orient="vertical", command=canvas.yview)
        inner = ttk.Frame(canvas, style="TFrame", padding=(0, 2, 10, 12))
        win_id = canvas.create_window((0, 0), window=inner, anchor="nw")
        inner.bind("<Configure>", lambda e: canvas.configure(scrollregion=canvas.bbox("all")))
        canvas.bind("<Configure>", lambda e: canvas.itemconfigure(win_id, width=e.width))
        canvas.configure(yscrollcommand=sb.set)
        sb.pack(side="right", fill="y")
        canvas.pack(side="left", fill="both", expand=True)
        self._pages[key] = holder
        self._page_canvases[key] = canvas
        return inner

    def _on_mousewheel(self, event):
        c = self._page_canvases.get(self.current_page)
        if c is None:
            return
        w = self.winfo_containing(event.x_root, event.y_root)
        if isinstance(w, (tk.Text, ttk.Treeview, tk.Listbox)):
            return
        if getattr(event, "num", None) == 4:
            c.yview_scroll(-3, "units")
        elif getattr(event, "num", None) == 5:
            c.yview_scroll(3, "units")
        elif event.delta:
            c.yview_scroll(int(-event.delta / 120), "units")

    # ------------------------------------------------------------------ recherche instantanée Ctrl+F
    def _focus_search(self, _ev=None):
        try:
            self.ent_search.focus_set()
            self.ent_search.selection_range(0, "end")
        except tk.TclError:
            pass

    def _close_search_popup(self):
        if self._search_popup is not None:
            try:
                self._search_popup.destroy()
            except tk.TclError:
                pass
            self._search_popup = None

    def _on_search_change(self, *_):
        q = self.var_search.get().strip().lower()
        if not q or q == self._tr("search_ph").lower():
            self._close_search_popup()
            return
        toks = [t for t in q.split() if t]
        hits = []
        for kws, label, page in SEARCH_INDEX:
            hay = (kws + " " + label).lower()
            if all(t in hay for t in toks):
                hits.append((label, page))
        if not hits:
            self._close_search_popup()
            return
        self._close_search_popup()
        p = self.pal
        pop = tk.Toplevel(self)
        pop.overrideredirect(True)
        pop.configure(bg=p["BORDER"])
        x = self.ent_search.winfo_rootx()
        y = self.ent_search.winfo_rooty() + self.ent_search.winfo_height() + 2
        pop.geometry("+%d+%d" % (x, y))
        box = tk.Frame(pop, bg=p["CARD"], padx=4, pady=4)
        box.pack(fill="both", expand=True, padx=1, pady=1)
        page_names = {k: self._tr(tk_k) for k, tk_k, _ in NAV_ITEMS}
        for label, page in hits[:8]:
            row = tk.Frame(box, bg=p["CARD"], cursor="hand2")
            row.pack(fill="x", pady=1)
            l1 = tk.Label(row, text=label, bg=p["CARD"], fg=p["FG"], font=(self._f_ui, 9), anchor="w", padx=8, pady=4)
            l1.pack(side="left", fill="x", expand=True)
            l2 = tk.Label(row, text=page_names.get(page, page), bg=p["CARD"], fg=p["ACCENT"], font=(self._f_semi, 8), padx=8)
            l2.pack(side="right")
            for w in (row, l1, l2):
                w.bind("<Button-1>", lambda e, pg=page: (self._close_search_popup(), self.var_search.set(""), self._show_page(pg)))
                w.bind("<Enter>", lambda e, r=row, a=l1, b=l2: (r.configure(bg=p["SIDEBAR_HOV"]), a.configure(bg=p["SIDEBAR_HOV"]), b.configure(bg=p["SIDEBAR_HOV"])))
                w.bind("<Leave>", lambda e, r=row, a=l1, b=l2: (r.configure(bg=p["CARD"]), a.configure(bg=p["CARD"]), b.configure(bg=p["CARD"])))
        self._search_popup = pop

    # ------------------------------------------------------------------ construction principale
    def _build(self):
        p = self.pal
        self._nav_widgets = {}
        self._pages = {}
        self._page_canvases = {}

        root_row = tk.Frame(self, bg=p["BG"])
        root_row.pack(fill="both", expand=True)

        # --- Barre latérale gauche
        sidebar = tk.Frame(root_row, bg=p["SIDEBAR"], width=224)
        sidebar.pack(side="left", fill="y")
        sidebar.pack_propagate(False)
        tk.Frame(root_row, bg=p["BORDER"], width=1).pack(side="left", fill="y")

        brand = tk.Frame(sidebar, bg=p["SIDEBAR"], padx=14, pady=14)
        brand.pack(fill="x")
        self._icon_small = None
        self._icon_hero = None
        if _asset("icon96.png"):
            try:
                raw_ico = tk.PhotoImage(file=_asset("icon96.png"))
                self._icon_hero = raw_ico
                self._icon_small = raw_ico.subsample(2, 2)
                tk.Label(brand, image=self._icon_small, bg=p["SIDEBAR"], bd=0).pack(side="left", padx=(0, 10))
            except tk.TclError:
                pass
        btxt = tk.Frame(brand, bg=p["SIDEBAR"])
        btxt.pack(side="left", fill="x")
        tk.Label(btxt, text="PBR PC Port", bg=p["SIDEBAR"], fg=p["FG"], font=(self._f_semi, 12)).pack(anchor="w")
        arch_tag = "AVX2" if self.hw.get("avx2") else self.hw.get("arch", "x64")
        tk.Label(btxt, text="v%s · %s" % (core.VERSION, arch_tag), bg=p["SIDEBAR"], fg=p["ACCENT"], font=(self._f_semi, 8)).pack(anchor="w")
        tk.Frame(sidebar, bg=p["BORDER"], height=1).pack(fill="x", padx=12, pady=(0, 8))

        nav_box = tk.Frame(sidebar, bg=p["SIDEBAR"])
        nav_box.pack(fill="both", expand=True, padx=8)
        for key, tr_key, _sub in NAV_ITEMS:
            row = tk.Frame(nav_box, bg=p["SIDEBAR"], cursor="hand2")
            row.pack(fill="x", pady=1)
            bar = tk.Frame(row, bg=p["SIDEBAR"], width=3)
            bar.pack(side="left", fill="y")
            ico = tk.Canvas(row, width=16, height=16, bg=p["SIDEBAR"], highlightthickness=0, bd=0)
            ico.pack(side="left", padx=(10, 6), pady=7)
            _draw_nav_icon(ico, key, p["MUTED"])
            lbl = tk.Label(row, text=self._tr(tr_key), bg=p["SIDEBAR"], fg=p["FG"],
                           font=(self._f_ui, 10), anchor="w", padx=2, pady=6)
            lbl.pack(side="left", fill="x", expand=True)
            for w in (row, bar, ico, lbl):
                w.bind("<Button-1>", lambda e, k=key: (self._close_search_popup(), self._show_page(k)))
                w.bind("<Enter>", lambda e, k=key: self._nav_hover(k, True))
                w.bind("<Leave>", lambda e, k=key: self._nav_hover(k, False))
            self._nav_widgets[key] = (row, bar, ico, lbl)

        tk.Frame(sidebar, bg=p["BORDER"], height=1).pack(fill="x", padx=12, pady=6)
        sfoot = tk.Frame(sidebar, bg=p["SIDEBAR"], padx=12, pady=10)
        sfoot.pack(fill="x", side="bottom")
        ttk.Button(sfoot, text="Clair" if self.theme_name == "sombre" else "Sombre",
                   style="Sub.TButton", command=self._toggle_theme, width=8).pack(side="left", padx=(0, 6))
        ttk.Button(sfoot, text="EN" if self.ui_lang == "fr" else "FR",
                   style="Sub.TButton", command=self._toggle_lang, width=5).pack(side="left")

        # --- Colonne principale droite
        right = tk.Frame(root_row, bg=p["BG"])
        right.pack(side="left", fill="both", expand=True)

        hdr = tk.Frame(right, bg=p["BG"], padx=20, pady=11)
        hdr.pack(fill="x")
        hl = tk.Frame(hdr, bg=p["BG"])
        hl.pack(side="left", fill="x", expand=True)
        self.lbl_page_title = ttk.Label(hl, text="", style="PageTitle.TLabel")
        self.lbl_page_title.pack(anchor="w")
        self.lbl_page_sub = ttk.Label(hl, text="", style="BgMuted.TLabel")
        self.lbl_page_sub.pack(anchor="w")

        hr = tk.Frame(hdr, bg=p["BG"])
        hr.pack(side="right")
        self.var_search = tk.StringVar(value="")
        self.var_search.trace_add("write", self._on_search_change)
        self.ent_search = ttk.Entry(hr, textvariable=self.var_search, width=28)
        self.ent_search.pack(side="left", padx=(0, 10))
        self.ent_search.insert(0, self._tr("search_ph"))
        self.ent_search.bind("<FocusIn>", lambda e: (self.ent_search.delete(0, "end") if self.var_search.get() == self._tr("search_ph") else None))
        self.ent_search.bind("<FocusOut>", lambda e: self.after(160, self._close_search_popup))
        self.ent_search.bind("<Escape>", lambda e: (self.var_search.set(""), self._close_search_popup()))
        self.lbl_pill = tk.Label(hr, text="…", bg=p["CARD2"], fg=p["ACCENT"],
                                 font=(self._f_semi, 9), padx=12, pady=5)
        self.lbl_pill.pack(side="right")

        tk.Frame(right, bg=p["BORDER"], height=1).pack(fill="x")

        # Barre d'action inférieure persistante
        tk.Frame(right, bg=p["BORDER"], height=1).pack(side="bottom", fill="x")
        bottom = tk.Frame(right, bg=p["SIDEBAR"], padx=18, pady=10)
        bottom.pack(side="bottom", fill="x")
        self.btn = ttk.Button(bottom, text=self._tr("play"), style="Play.TButton", command=self._play)
        self.btn.pack(side="right")
        ttk.Button(bottom, text=self._tr("open_log"), style="Sub.TButton", command=self._open_log).pack(side="left")
        ttk.Button(bottom, text=self._tr("open_dir"), style="Sub.TButton", command=lambda: core.open_path(core.ROOT)).pack(side="left", padx=6)
        ttk.Button(bottom, text=self._tr("open_shots"), style="Sub.TButton", command=self._open_shots).pack(side="left")
        self.lbl_run = ttk.Label(bottom, text="", style="BarMuted.TLabel")
        self.lbl_run.pack(side="left", padx=12)
        self.prog = ttk.Progressbar(bottom, mode="indeterminate", length=130)

        self.page_stack = ttk.Frame(right, style="TFrame", padding=(18, 12, 10, 6))
        self.page_stack.pack(fill="both", expand=True)
        self.bind_all("<MouseWheel>", self._on_mousewheel)
        self.bind_all("<Button-4>", self._on_mousewheel)
        self.bind_all("<Button-5>", self._on_mousewheel)

        self._build_home()
        self._build_graphics()
        self._build_image()
        self._build_audio()
        self._build_pads()
        self._build_mods()
        self._build_saves()
        self._build_network()
        self._build_shots()
        self._build_tools()

    # ------------------------------------------------------------------ 1. Accueil
    def _draw_hero_bg(self, ev=None):
        c = self.hero_canvas
        w = max(400, c.winfo_width())
        h = max(124, c.winfo_height())
        p = self.pal
        c.delete("bg")
        # Liseré supérieur doré + géométrie technique Pokétopia discrète à droite
        c.create_rectangle(0, 0, w, 3, fill=p["ACCENT"], outline="", tags="bg")
        cx, cy = w - 76, h // 2 + 4
        c.create_oval(cx - 86, cy - 86, cx + 86, cy + 86, outline=p["HERO_LINE"], width=1.5, tags="bg")
        c.create_oval(cx - 56, cy - 56, cx + 56, cy + 56, outline=p["HERO_LINE"], width=1.5, tags="bg")
        c.create_line(cx - 86, cy, cx - 18, cy, fill=p["HERO_LINE"], width=1.5, tags="bg")
        c.create_line(cx + 18, cy, cx + 86, cy, fill=p["HERO_LINE"], width=1.5, tags="bg")
        c.create_oval(cx - 18, cy - 18, cx + 18, cy + 18, outline=p["ACCENT"], width=1.5, tags="bg")
        c.create_oval(cx - 6, cy - 6, cx + 6, cy + 6, fill=p["HERO_LINE"], outline="", tags="bg")

    def _build_home(self):
        t = self._make_scroll_page("home")
        p = self.pal

        # Bannière Hero architecturale sur Canvas
        hero_wrap = tk.Frame(t, bg=p["HERO"], highlightbackground=p["BORDER"], highlightthickness=1)
        hero_wrap.pack(fill="x", pady=(0, 12))
        self.hero_canvas = tk.Canvas(hero_wrap, bg=p["HERO"], height=122, highlightthickness=0, bd=0)
        self.hero_canvas.pack(fill="x")
        self.hero_canvas.bind("<Configure>", self._draw_hero_bg)
        hero = tk.Frame(self.hero_canvas, bg=p["HERO"])
        self.hero_canvas.create_window(18, 16, anchor="nw", window=hero)
        if self._icon_hero:
            tk.Label(hero, image=self._icon_hero, bg=p["HERO"], bd=0).pack(side="left", padx=(0, 16))
        ht = tk.Frame(hero, bg=p["HERO"])
        ht.pack(side="left", fill="x")
        tk.Label(ht, text="Pokémon Battle Revolution", bg=p["HERO"], fg="#ffffff", font=(self._f_semi, 18)).pack(anchor="w")
        tk.Label(ht, text=self._tr("hero_sub"), bg=p["HERO"], fg="#c9d6f2", font=(self._f_ui, 9), wraplength=600, justify="left").pack(anchor="w", pady=(2, 8))
        pills = tk.Frame(ht, bg=p["HERO"])
        pills.pack(anchor="w")
        self.hero_badges = {}
        for k in ("disc", "exe", "mods", "save"):
            lbl = tk.Label(pills, text="…", bg="#0c1730", fg="#cbd7f5", font=(self._f_semi, 8), padx=8, pady=3)
            lbl.pack(side="left", padx=(0, 6))
            self.hero_badges[k] = lbl

        # Détecteur matériel & Profil recommandé
        hwc = self._card(t, "Détection matérielle & Recommandation")
        hw = self.hw
        hw_line = "%s  (%d threads%s)  ·  %.1f Go RAM  ·  %s  ·  %dx%d @ %d Hz" % (
            hw["cpu"], hw["cores"], ", AVX2" if hw["avx2"] else "", hw["ram_gb"],
            hw["gpu"], hw["display_w"], hw["display_h"], hw["display_hz"])
        ttk.Label(hwc, text=hw_line, style="CardBold.TLabel", wraplength=620, justify="left").grid(row=1, column=0, columnspan=3, sticky="w")
        ttk.Label(hwc, text="Conseil : " + self.rec_reason, style="Muted.TLabel", wraplength=600, justify="left").grid(
            row=2, column=0, columnspan=3, sticky="w", pady=(3, 0))
        ttk.Button(hwc, text="Appliquer profil recommandé", command=lambda: self._apply_preset(self.rec_preset)).grid(
            row=1, column=3, rowspan=2, sticky="e", padx=(12, 0))

        # Préréglages rapides (5 cartes cliquables)
        pc = self._card(t, self._tr("presets_title"))
        prow = tk.Frame(pc, bg=p["CARD"])
        prow.grid(row=1, column=0, columnspan=6, sticky="ew")
        for idx, (pkey, tk_t, tk_d) in enumerate((
            ("low", "p_low_t", "p_low_d"),
            ("balanced", "p_bal_t", "p_bal_d"),
            ("quality", "p_qual_t", "p_qual_d"),
            ("ultra", "p_ult_t", "p_ult_d"),
            ("purist", "p_pur_t", "p_pur_d"),
        )):
            prow.columnconfigure(idx, weight=1, uniform="pre")
            is_rec = (pkey == self.rec_preset)
            box = tk.Frame(prow, bg=p["CARD2"],
                           highlightbackground=p["ACCENT"] if is_rec else p["BORDER"],
                           highlightthickness=1, padx=9, pady=8, cursor="hand2")
            box.grid(row=0, column=idx, sticky="nsew", padx=(0 if idx == 0 else 6, 0))
            title_txt = self._tr(tk_t) + (" *" if is_rec else "")
            l1 = tk.Label(box, text=title_txt, bg=p["CARD2"], fg=p["ACCENT"], font=(self._f_semi, 9), anchor="w")
            l1.pack(fill="x")
            l2 = tk.Label(box, text=self._tr(tk_d), bg=p["CARD2"], fg=p["MUTED"], font=(self._f_ui, 8), anchor="w", justify="left")
            l2.pack(fill="x", pady=(3, 0))
            base_bd = p["ACCENT"] if is_rec else p["BORDER"]
            for w in (box, l1, l2):
                w.bind("<Button-1>", lambda e, k=pkey: self._apply_preset(k))
                w.bind("<Enter>", lambda e, b=box: b.configure(highlightbackground=p["ACCENT"]))
                w.bind("<Leave>", lambda e, b=box, c=base_bd: b.configure(highlightbackground=c))

        # Disque & Préparation
        g = self._card(t, self._tr("disc_title"))
        ttk.Label(g, text="Image / Dossier", style="Card.TLabel").grid(row=1, column=0, sticky="w", padx=(0, 8))
        self.var_img = tk.StringVar(value=self.cfg.get("image", ""))
        ttk.Entry(g, textvariable=self.var_img).grid(row=1, column=1, sticky="ew", padx=(0, 8))
        ttk.Button(g, text="Image…", command=self._pick_image).grid(row=1, column=2, padx=(0, 4))
        ttk.Button(g, text="Dossier…", style="Sub.TButton", command=self._pick_folder).grid(row=1, column=3)
        ttk.Label(g, text=self._tr("disc_hint"), style="Muted.TLabel", wraplength=780, justify="left").grid(
            row=2, column=0, columnspan=4, sticky="w", pady=(6, 8))

        self.lbl_status = {}
        for i, n in enumerate(["Disque extrait", "symbols.txt", "Code C généré", "Exécutable"]):
            lbl = ttk.Label(g, text=n, style="Card.TLabel", wraplength=760, justify="left")
            lbl.grid(row=3 + i, column=0, columnspan=4, sticky="w", pady=1)
            self.lbl_status[n] = lbl

        bar = ttk.Frame(g, style="Card.TFrame")
        bar.grid(row=7, column=0, columnspan=4, sticky="w", pady=(10, 4))
        self.btn_prep = ttk.Button(bar, text=self._tr("prepare"), command=self._prepare)
        self.btn_prep.pack(side="left")
        self.btn_cancel = ttk.Button(bar, text=self._tr("cancel"), style="Sub.TButton", command=self._cancel)
        self.btn_cancel.pack(side="left", padx=6)
        self.btn_cancel.state(["disabled"])
        ttk.Button(bar, text="Vérifier le disque", style="Sub.TButton", command=self._check_disc).pack(side="left", padx=6)
        ttk.Button(bar, text="Ouvrir le dossier extrait", style="Sub.TButton", command=self._open_game_dir).pack(side="left")
        self.var_pgo = self._check(g, 8, "Optimisation guidée par profil PGO (facultative : ~35 min en plus, ~6 % CPU en moins)", self.cfg.get("pgo", False))

        lc = self._card(t, "Journal de session")
        self.txt = tk.Text(lc, height=6, bg=p["CARD2"], fg=p["FG"], insertbackground=p["FG"],
                           relief="flat", font=("Consolas", 9), wrap="word", bd=0, padx=10, pady=8)
        self.txt.grid(row=1, column=0, columnspan=4, sticky="ew")
        if self._session_lines:
            self.txt.insert("end", "\n".join(self._session_lines) + "\n")
        self.txt.configure(state="disabled")

    # ------------------------------------------------------------------ 2. Rendu & FPS
    def _build_graphics(self):
        t = self._make_scroll_page("graphics")

        a = self._card(t, "Rendu 3D, MSAA matériel, Upscaling & Textures")
        self.var_scale = self._combo(a, 1, 0, "Résolution interne", SCALES, self.st.get("scale", 1))
        self.var_msaa = self._combo(a, 2, 0, "Antialiasage matériel (MSAA)", MSAAS, self.st.get("msaa", 0))
        self.var_up = self._combo(a, 3, 0, "Upscaler GPU", UPSCALE, self.st.get("upscale", 0))
        self.var_sharp = self._combo(a, 4, 0, "Netteté (FSR / NIS / CAS / TSR)", SHARP, self.st.get("sharp", 2))
        self.var_aa = self._combo(a, 5, 0, "Post-antialiasage", AAS, self.st.get("aa", 0))
        self.var_aniso = self._combo(a, 6, 0, "Filtrage anisotrope", ANISO, self.st.get("aniso", 0))
        self.var_texfilter = self._combo(a, 7, 0, "Mode de filtrage textures", TEXFILTERS, self.st.get("texfilter", 0))
        self.var_lodbias, self.lbl_lodbias = self._slider(a, 8, "Biais LOD mipmap (-8 net / +8 flou)", self.st.get("lodbias", 0), -8, 8, unit=" LOD")
        self.var_ssao = self._combo(a, 9, 0, "Occlusion ambiante (SSAO)", SSAOS, self.st.get("ssao", 0))
        ttk.Label(a, text="FSR 1, NIS, CAS, Snapdragon GSR v1, TSR, Lanczos-3, SMAA, SSAO et MSAA matériel fonctionnent sur tous les GPU OpenGL 3.3 / GLES 3.2.",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=10, column=0, columnspan=4, sticky="w", pady=(6, 0))

        f = self._card(t, "Cadence > 60 FPS, Latence & HUD Télémétrie")
        self.var_fpscap = self._combo(f, 1, 0, "Cadence d'affichage cible", FPSCAPS, self.st.get("fpscap", 60))
        self.var_framegen = self._combo(f, 2, 0, "Génération d'images > 60 FPS", FRAMEGENS, self.st.get("framegen", 0))
        self.var_fps = self._combo(f, 3, 0, "HUD performances (F3)", HUDS, self.st.get("fps", 0))
        self.var_hudpos = self._combo(f, 4, 0, "Position du HUD", HUD_POS, self.st.get("hud_pos", 0), width=24)
        self.var_vsync = self._check(f, 5, "Synchronisation verticale V-Sync (supprime le déchirement d'écran)", self.st.get("vsync", 0))
        self.var_lowlat = self._check(f, 6, "Mode faible latence CPU/GP (file d'avance à 0 image : réactivité maximale)", self.st.get("lowlat", 0))
        self.var_lim = self._check(f, 7, "Cadencer la logique Wii à 60 Hz exacts (recommandé : garde vitesse et audio fidèles)", self.st.get("limit60", 1))

    # ------------------------------------------------------------------ 3. Affichage & Image
    def _build_image(self):
        t = self._make_scroll_page("image")

        d = self._card(t, "Fenêtre, Moniteur & Format d'affichage")
        self.var_win = self._combo(d, 1, 0, "Taille de la fenêtre", WINDOWS, tuple(self.cfg["window"]), width=26, fallback=WINDOWS[-1][0])
        cbox = ttk.Frame(d, style="Card.TFrame")
        cbox.grid(row=1, column=2, columnspan=3, sticky="w")
        ttk.Label(cbox, text="Perso :", style="Muted.TLabel").pack(side="left", padx=(0, 4))
        self.var_ww = tk.StringVar(value=str(self.cfg["window"][0]))
        self.var_wh = tk.StringVar(value=str(self.cfg["window"][1]))
        ttk.Entry(cbox, textvariable=self.var_ww, width=6).pack(side="left")
        ttk.Label(cbox, text="x", style="Card.TLabel").pack(side="left", padx=3)
        ttk.Entry(cbox, textvariable=self.var_wh, width=6).pack(side="left")
        self.var_monitor = self._combo(d, 2, 0, "Moniteur cible (plein écran)", MONITORS, self.st.get("monitor", 0), width=26)
        self.var_aspect = self._combo(d, 3, 0, "Format d'affichage", ASPECTS, self.st.get("aspect", 0), width=36)
        self.var_overscan, self.lbl_overscan = self._slider(d, 4, "Rognage overscan (bords noirs Wii)", self.st.get("overscan", 0), 0, 8, unit="%")
        self.var_full = self._check(d, 5, "Plein écran sans bordure au lancement (F11 ou Alt+Entrée en jeu)", self.st.get("fullscreen", 0))
        self.var_wide = self._check(d, 6, "Écran large 16:9 natif Wii (appliqué au lancement)", self.st.get("widescreen", 0))

        c = self._card(t, "Étalonnage couleur (100 % = image d'origine)")
        self.img_vars, self.img_lbls = {}, {}
        for row, (key, label, lo, hi) in enumerate((
            ("bright", "Luminosité", 50, 150),
            ("contrast", "Contraste", 50, 150),
            ("satur", "Saturation", 0, 200),
            ("vibrance", "Vibrance intelligente", 0, 200),
            ("gamma", "Correction gamma", 50, 200),
        ), start=1):
            v, l = self._slider(c, row, label, self.st.get(key, 100), lo, hi, unit="%")
            self.img_vars[key] = v
            self.img_lbls[key] = l

        e = self._card(t, "Effets Post-FX, Cinéma & Accessibilité")
        self.var_bloom = self._combo(e, 1, 0, "Bloom (halo lumineux)", BLOOMS, self.st.get("bloom", 0), width=34)
        self.var_tonemap = self._combo(e, 2, 0, "Tone Mapping HDR", TONEMAPS, self.st.get("tonemap", 0), width=34)
        self.var_colorblind = self._combo(e, 3, 0, "Accessibilité daltonisme", COLORBLINDS, self.st.get("colorblind", 0), width=34)
        self.var_crt = self._combo(e, 4, 0, "Filtre rétro CRT", CRTS, self.st.get("crt", 0), width=34)
        self.var_vignette, self.lbl_vignette = self._slider(e, 5, "Vignette cinématique", self.st.get("vignette", 0), 0, 100, unit="%")
        self.var_grain, self.lbl_grain = self._slider(e, 6, "Grain pellicule", self.st.get("grain", 0), 0, 100, unit="%")
        self.var_deband = self._check(e, 7, "Débandement (Debanding 8 bits : lisse les dégradés du ciel)", self.st.get("deband", 0))
        self.var_pixf = self._check(e, 8, "Mise à l'échelle nette (pixels du rendu visibles, sans lissage)", self.st.get("pixfilter", 0))
        ttk.Button(e, text="Rétablir l'image d'origine", style="Sub.TButton", command=self._reset_image).grid(row=9, column=0, sticky="w", pady=(10, 0))

    def _reset_image(self):
        for k, v in self.img_vars.items():
            v.set(100)
            self.img_lbls[k].configure(text="100 %")
        self.var_bloom.set(BLOOMS[0][0])
        self.var_tonemap.set(TONEMAPS[0][0])
        self.var_colorblind.set(COLORBLINDS[0][0])
        self.var_crt.set(CRTS[0][0])
        self.var_vignette.set(0); self.lbl_vignette.configure(text="0 %")
        self.var_grain.set(0); self.lbl_grain.configure(text="0 %")
        self.var_overscan.set(0); self.lbl_overscan.configure(text="0 %")
        self.var_deband.set(False)
        self.var_pixf.set(False)

    # ------------------------------------------------------------------ 4. Audio & Console Wii
    def _build_audio(self):
        t = self._make_scroll_page("audio")
        s = self._card(t, "Audio, Latence & Traitement Stéréo")
        self.var_vol, self.lbl_vol = self._slider(s, 1, "Volume principal", self.st.get("volume", 100), 0, 100, unit="%")
        self.var_stereowidth, self.lbl_stereowidth = self._slider(s, 2, "Largeur stéréo Mid/Side (100 % = natif)", self.st.get("stereowidth", 100), 0, 200, unit="%")
        self.var_audiobuf = self._combo(s, 3, 0, "Tampon de latence audio", AUDIOBUFS, self.st.get("audiobuf", 1), width=26)
        self.var_snd = self._combo(s, 4, 0, "Mode sonore console Wii", SOUNDS, self.st.get("soundmode", 1), width=26)
        self.var_mute = self._check(s, 5, "Couper le son (muet)", self.st.get("mute", 0))
        self.var_bgmute = self._check(s, 6, "Couper automatiquement le son en arrière-plan (Alt+Tab)", self.st.get("bgmute", 0))
        self.var_rev = self._check(s, 7, "Réverbération audio AXFX (implémentation C native asynchrone)", self.st.get("reverb", 1))
        self.var_limiter = self._check(s, 8, "Limiteur de crêtes doux (empêche la saturation sur les attaques bruyantes)", self.st.get("limiter", 1))

        w = self._card(t, "Console Wii (Langue & Horloge)")
        self.var_lang = self._combo(w, 1, 0, "Langue de la console", LANGS, self.st.get("language", 3), width=24)
        ttk.Label(w, text="Date et heure", style="Card.TLabel").grid(row=2, column=0, sticky="w", pady=4)
        cbox = ttk.Frame(w, style="Card.TFrame")
        cbox.grid(row=2, column=1, columnspan=3, sticky="w", pady=4)
        self.var_clock = tk.StringVar(value=format_clock(self.st.get("clock", 0)))
        ttk.Entry(cbox, textvariable=self.var_clock, width=22).pack(side="left", padx=(0, 8))
        ttk.Button(cbox, text="Horloge du PC", style="Sub.TButton", command=lambda: self.var_clock.set("")).pack(side="left")
        ttk.Label(w, text="Format date : JJ/MM/AAAA HH:MM (vide = horloge du PC). Une sauvegarde n'est acceptée que dans sa langue de création.",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=3, column=0, columnspan=4, sticky="w", pady=(6, 0))

    # ------------------------------------------------------------------ 5. Contrôles & Manettes
    def _build_pads(self):
        t = self._make_scroll_page("pads")

        opt = self._card(t, "Pointeur, Vibrations, Souris & Avance rapide")
        self.var_ptrsens, self.lbl_ptrsens = self._slider(opt, 1, "Sensibilité pointeur stick droit", self.st.get("ptrsens", 100), 50, 200, unit="%")
        self.var_deadzone, self.lbl_deadzone = self._slider(opt, 2, "Zone morte des sticks", self.st.get("deadzone", 20), 5, 40, unit="%")
        self.var_rumblestr = self._combo(opt, 3, 0, "Intensité des vibrations", RUMBLESTRS, self.st.get("rumble_str", 100), width=18)
        self.var_ffspeed = self._combo(opt, 4, 0, "Vitesse avance rapide (F2)", FFSPEEDS, self.st.get("ffspeed", 2), width=18)
        self.var_rumble = self._check(opt, 5, "Vibrations de la manette (XInput / SDL2 Rumble)", self.st.get("rumble", 1))
        self.var_invy = self._check(opt, 6, "Inverser l'axe Y du pointeur au stick droit", self.st.get("invy", 0))
        self.var_oscur = self._check(opt, 7, "Afficher le curseur système au-dessus du jeu", self.st.get("oscursor", 0))
        self.var_clipcur = self._check(opt, 8, "Confiner la souris à la fenêtre en plein écran (multi-écrans)", self.st.get("clipcursor", 0))

        m = self._card(t, "Mapping des manettes 1 à 4 (pbr-padmap.cfg)")
        top = ttk.Frame(m, style="Card.TFrame")
        top.grid(row=1, column=0, columnspan=4, sticky="w", pady=(0, 8))
        ttk.Label(top, text="Manette :", style="Card.TLabel").pack(side="left", padx=(0, 8))
        self.var_pad = tk.StringVar(value="Manette 1 (joueur 1)")
        ttk.Combobox(top, textvariable=self.var_pad, state="readonly", width=22,
                     values=["Manette %d (joueur %d)" % (i + 1, i + 1) for i in range(4)]).pack(side="left", padx=(0, 10))
        self.var_pad.trace_add("write", lambda *a: self._pad_show())
        ttk.Button(top, text="Détecter", command=self._pad_detect).pack(side="left", padx=(0, 6))
        ttk.Button(top, text="Enregistrer", command=self._pad_save).pack(side="left", padx=(0, 6))
        ttk.Button(top, text="Défaut XInput", style="Sub.TButton", command=self._pad_default).pack(side="left", padx=(0, 6))
        ttk.Button(top, text="Éditer .cfg", style="Sub.TButton", command=self._pad_open).pack(side="left")

        gridf = ttk.Frame(m, style="Card.TFrame")
        gridf.grid(row=2, column=0, columnspan=4, sticky="ew")
        self.pad_vars = {}
        for idx, act in enumerate(core.PAD_ACTIONS):
            r, col = idx // 2, (idx % 2) * 2
            ttk.Label(gridf, text=core.PAD_ACTION_LABELS[act], style="Card.TLabel", width=13).grid(row=r, column=col, sticky="w", pady=3)
            var = tk.StringVar()
            cb = ttk.Combobox(gridf, textvariable=var, state="readonly", width=26)
            cb.grid(row=r, column=col + 1, sticky="w", padx=(0, 18), pady=3)
            self.pad_vars[act] = (var, cb)
        self._pad_show()

        ctrl = self._card(t, "Commandes & Raccourcis en jeu")
        ttk.Label(ctrl, text=CONTROLS_TEXT, style="Card.TLabel", wraplength=780, justify="left").grid(row=1, column=0, columnspan=4, sticky="w")

    # ------------------------------------------------------------------ 6. Mods & Textures
    def _build_mods(self):
        t = self._make_scroll_page("mods")
        m = self._card(t, "Gestionnaire de mods et packs de textures (.otr, .o2r, .zip, dossiers)")
        self.var_mods = self._check(m, 1, "Activer les packs de textures / mods (archives .otr, .o2r, .zip et dossiers tex1_*.png)", self.cfg.get("mods", True))
        self.var_dump = self._check(m, 2, "Extraire les textures du jeu pendant la partie vers mods/dump (création de packs)", self.cfg.get("texdump", False))

        prow = ttk.Frame(m, style="Card.TFrame")
        prow.grid(row=3, column=0, columnspan=4, sticky="ew", pady=(8, 6))
        prow.columnconfigure(1, weight=1)
        ttk.Label(prow, text="Dossier personnalisé :", style="Card.TLabel").grid(row=0, column=0, sticky="w", padx=(0, 8))
        self.var_modsdir = tk.StringVar(value=self.cfg.get("mods_dir", ""))
        ttk.Entry(prow, textvariable=self.var_modsdir).grid(row=0, column=1, sticky="ew", padx=(0, 6))
        ttk.Button(prow, text="Parcourir…", style="Sub.TButton",
                   command=lambda: self._pick_dir(self.var_modsdir, "Dossier des packs de mods")).grid(row=0, column=2)

        bbar = ttk.Frame(m, style="Card.TFrame")
        bbar.grid(row=4, column=0, columnspan=4, sticky="w", pady=(4, 8))
        ttk.Button(bbar, text="Installer un pack (.otr / .o2r / .zip)…", command=self._mod_install_file).pack(side="left")
        ttk.Button(bbar, text="Installer un dossier…", style="Sub.TButton", command=self._mod_install_dir).pack(side="left", padx=6)
        ttk.Button(bbar, text="Activer / Désactiver", style="Sub.TButton", command=self._mod_toggle).pack(side="left", padx=6)
        ttk.Button(bbar, text="Actualiser", style="Sub.TButton", command=self._mods_refresh).pack(side="left", padx=6)
        ttk.Button(bbar, text="Ouvrir mods/", style="Sub.TButton", command=self._open_mods).pack(side="left")

        cols = ("name", "kind", "count", "state")
        self.mod_tree = ttk.Treeview(m, columns=cols, show="headings", height=8)
        self.mod_tree.heading("name", text="Pack")
        self.mod_tree.heading("kind", text="Format")
        self.mod_tree.heading("count", text="Textures PNG")
        self.mod_tree.heading("state", text="État")
        self.mod_tree.column("name", width=380)
        self.mod_tree.column("kind", width=90, anchor="center")
        self.mod_tree.column("count", width=110, anchor="center")
        self.mod_tree.column("state", width=110, anchor="center")
        self.mod_tree.grid(row=5, column=0, columnspan=4, sticky="ew", pady=(4, 4))
        self.mod_tree.bind("<Double-1>", lambda e: self._mod_toggle())
        self._mod_paths = {}

        self.lbl_mods_info = ttk.Label(m, text="", style="Muted.TLabel")
        self.lbl_mods_info.grid(row=6, column=0, columnspan=4, sticky="w", pady=(4, 0))

    # ------------------------------------------------------------------ 7. Sauvegardes & DS
    def _build_saves(self):
        t = self._make_scroll_page("saves")
        v = self._card(t, "Sauvegarde Wii (Pokémon Battle Revolution)")
        self.lbl_save = ttk.Label(v, text="", style="Card.TLabel", wraplength=780, justify="left")
        self.lbl_save.grid(row=1, column=0, columnspan=4, sticky="w")
        bar = ttk.Frame(v, style="Card.TFrame")
        bar.grid(row=2, column=0, columnspan=4, sticky="w", pady=(10, 4))
        ttk.Button(bar, text="Copier ma sauvegarde", command=self._save_backup).pack(side="left")
        ttk.Button(bar, text="Restaurer une copie…", style="Sub.TButton", command=self._save_restore).pack(side="left", padx=6)
        ttk.Button(bar, text="Importer depuis Dolphin…", style="Sub.TButton", command=self._save_import).pack(side="left", padx=6)
        ttk.Button(bar, text="Ouvrir NAND", style="Sub.TButton", command=self._open_saves).pack(side="left")
        ttk.Label(v, text="Une sauvegarde automatique datée est créée avant chaque restauration ou importation (build/recomp/save-backups).",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=3, column=0, columnspan=4, sticky="w", pady=(6, 0))

        ds = self._card(t, "Importation Nintendo DS Génération 4 (Diamant / Perle / Platine / HeartGold / SoulSilver)")
        ttk.Label(ds, text="Fichier .sav / .dsv", style="Card.TLabel").grid(row=1, column=0, sticky="w", padx=(0, 8))
        self.var_dssave = tk.StringVar(value=self.cfg.get("ds_save", ""))
        ttk.Entry(ds, textvariable=self.var_dssave).grid(row=1, column=1, sticky="ew", padx=(0, 6))
        ttk.Button(ds, text="Parcourir…", command=self._pick_ds_save).grid(row=1, column=2, padx=(0, 4))
        ttk.Button(ds, text="Retirer", style="Sub.TButton", command=self._clear_ds_save).grid(row=1, column=3)

        self.lbl_ds_inspect = tk.Label(ds, text="", bg=self.pal["CARD2"], fg=self.pal["FG"],
                                       font=(self._f_semi, 9), anchor="w", justify="left", padx=12, pady=8, wraplength=760)
        self.lbl_ds_inspect.grid(row=2, column=0, columnspan=4, sticky="ew", pady=(10, 6))

        ttk.Label(ds, text="Choisissez votre sauvegarde DS 512 Ko, lancez le jeu puis ouvrez Stockage -> Copier les Pokémon : "
                           "le jeu importe directement votre dresseur, votre équipe (jusqu'à 6) et vos 18 boîtes PC.",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=3, column=0, columnspan=4, sticky="w")

    # ------------------------------------------------------------------ 8. Wi-Fi LAN
    def _build_network(self):
        t = self._make_scroll_page("network")
        nw = self._card(t, "Multijoueur PC-à-PC en UDP (remplace Nintendo WFC fermé)")
        self.var_net = self._check(nw, 1, "Activer le Wi-Fi PC-à-PC (UDP)", self.cfg.get("net_enable", False))

        ip = core.local_lan_ip()
        ipbar = tk.Frame(nw, bg=self.pal["CARD2"], padx=12, pady=8)
        ipbar.grid(row=2, column=0, columnspan=4, sticky="ew", pady=(8, 8))
        tk.Label(ipbar, text="Votre adresse IP locale (LAN) :  " + ip, bg=self.pal["CARD2"],
                 fg=self.pal["ACCENT"], font=(self._f_semi, 10)).pack(side="left")
        ttk.Button(ipbar, text="Copier IP:Port", style="Sub.TButton",
                   command=lambda i=ip: self._copy_net_addr(i)).pack(side="right")

        ttk.Label(nw, text="Port UDP local", style="Card.TLabel").grid(row=3, column=0, sticky="w", pady=4, padx=(0, 10))
        self.var_netport = tk.StringVar(value=str(self.cfg.get("net_port", 27900)))
        ttk.Entry(nw, textvariable=self.var_netport, width=12).grid(row=3, column=1, sticky="w", pady=4)

        ttk.Label(nw, text="Pair distant IP[:PORT]", style="Card.TLabel").grid(row=4, column=0, sticky="w", pady=4, padx=(0, 10))
        self.var_netpeer = tk.StringVar(value=self.cfg.get("net_peer", ""))
        ttk.Entry(nw, textvariable=self.var_netpeer, width=36).grid(row=4, column=1, columnspan=2, sticky="ew", pady=4)

        pbar = ttk.Frame(nw, style="Card.TFrame")
        pbar.grid(row=5, column=0, columnspan=4, sticky="w", pady=(10, 4))
        ttk.Button(pbar, text="Mode Hôte LAN (27900)", command=lambda: self._net_preset(True, 27900, "")).pack(side="left")
        ttk.Button(pbar, text="2e fenêtre locale (27901 -> 127.0.0.1:27900)", style="Sub.TButton",
                   command=lambda: self._net_preset(True, 27901, "127.0.0.1:27900")).pack(side="left", padx=6)
        ttk.Button(pbar, text="Désactiver", style="Sub.TButton", command=lambda: self._net_preset(False, 27900, "")).pack(side="left")

        ttk.Label(nw, text="Laissez « Pair distant » vide pour la découverte automatique sur le réseau local (LAN). "
                           "Pour jouer par Internet ou VPN (Tailscale, ZeroTier, Hamachi), indiquez l'adresse IP:PORT de votre ami.",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=6, column=0, columnspan=4, sticky="w", pady=(8, 0))

    # ------------------------------------------------------------------ 9. Galerie Captures (F12)
    def _build_shots(self):
        t = self._make_scroll_page("shots")
        sc = self._card(t, "Galerie des captures d'écran (F12 -> screenshots/)")
        bar = ttk.Frame(sc, style="Card.TFrame")
        bar.grid(row=1, column=0, columnspan=4, sticky="w", pady=(0, 8))
        ttk.Button(bar, text="Actualiser", command=self._shots_refresh).pack(side="left")
        ttk.Button(bar, text="Ouvrir l'image", style="Sub.TButton", command=self._shot_open).pack(side="left", padx=6)
        ttk.Button(bar, text="Ouvrir screenshots/", style="Sub.TButton", command=self._open_shots).pack(side="left", padx=6)
        ttk.Button(bar, text="Supprimer", style="Sub.TButton", command=self._shot_delete).pack(side="left")

        body = tk.Frame(sc, bg=self.pal["CARD"])
        body.grid(row=2, column=0, columnspan=4, sticky="ew")
        body.columnconfigure(0, weight=1)
        body.columnconfigure(1, weight=1)

        self.shot_tree = ttk.Treeview(body, columns=("name", "size", "date"), show="headings", height=11)
        self.shot_tree.heading("name", text="Fichier")
        self.shot_tree.heading("size", text="Taille")
        self.shot_tree.heading("date", text="Date")
        self.shot_tree.column("name", width=240)
        self.shot_tree.column("size", width=75, anchor="e")
        self.shot_tree.column("date", width=125, anchor="center")
        self.shot_tree.grid(row=0, column=0, sticky="nsew", padx=(0, 12))
        self.shot_tree.bind("<<TreeviewSelect>>", self._shot_select)
        self.shot_tree.bind("<Double-1>", lambda e: self._shot_open())

        pbox = tk.Frame(body, bg=self.pal["CARD2"], highlightbackground=self.pal["BORDER"], highlightthickness=1, width=320, height=240)
        pbox.grid(row=0, column=1, sticky="nsew")
        pbox.pack_propagate(False)
        self.lbl_shot_preview = tk.Label(pbox, text="Sélectionnez une capture PNG\npour afficher son aperçu.",
                                         bg=self.pal["CARD2"], fg=self.pal["MUTED"], font=(self._f_ui, 9))
        self.lbl_shot_preview.pack(fill="both", expand=True)

        self.lbl_shots_info = ttk.Label(sc, text="", style="Muted.TLabel")
        self.lbl_shots_info.grid(row=3, column=0, columnspan=4, sticky="w", pady=(8, 0))

    # ------------------------------------------------------------------ 10. Diagnostic & Outils
    def _build_tools(self):
        t = self._make_scroll_page("tools")

        # System Doctor
        doc = self._card(t, "System Doctor — Diagnostic complet")
        self.doc_tree = ttk.Treeview(doc, columns=("item", "state", "detail"), show="headings", height=9)
        self.doc_tree.heading("item", text="Composant")
        self.doc_tree.heading("state", text="État")
        self.doc_tree.heading("detail", text="Détail")
        self.doc_tree.column("item", width=185)
        self.doc_tree.column("state", width=70, anchor="center")
        self.doc_tree.column("detail", width=510)
        self.doc_tree.tag_configure("ok", foreground=self.pal["OK"])
        self.doc_tree.tag_configure("warn", foreground=self.pal["WARN"])
        self.doc_tree.tag_configure("err", foreground=self.pal["ERR"])
        self.doc_tree.grid(row=1, column=0, columnspan=4, sticky="ew", pady=(0, 8))
        dbar = ttk.Frame(doc, style="Card.TFrame")
        dbar.grid(row=2, column=0, columnspan=4, sticky="w")
        ttk.Button(dbar, text="Relancer le diagnostic", command=self._doctor_refresh).pack(side="left")
        ttk.Button(dbar, text="Exporter profil (.cfg)…", style="Sub.TButton", command=self._export_profile).pack(side="left", padx=6)
        ttk.Button(dbar, text="Importer profil (.cfg)…", style="Sub.TButton", command=self._import_profile).pack(side="left", padx=6)
        ttk.Button(dbar, text="Mesurer les i/s (15 s)", style="Sub.TButton", command=self._benchmark).pack(side="left")

        # Système & Cache shaders
        p = self._card(t, "Système, Cache shaders & Réglages")
        self.var_thr = self._check(p, 1, "Fil de rendu GX dédié (recommandé sur processeur multicœur)", self.cfg.get("gx_thread", True))
        self.var_prio = self._check(p, 2, "Priorité haute pour le jeu (moins de micro-saccades)", self.st.get("priority", 0))
        self.var_bgp = self._check(p, 3, "Mettre en pause quand la fenêtre du jeu est en arrière-plan", self.st.get("bgpause", 0))
        self.var_min = self._check(p, 4, "Réduire le lanceur pendant la partie", self.cfg.get("minimize", True))
        self.lbl_shc = ttk.Label(p, text="", style="Muted.TLabel")
        self.lbl_shc.grid(row=5, column=0, columnspan=4, sticky="w", pady=(6, 6))
        bar = ttk.Frame(p, style="Card.TFrame")
        bar.grid(row=6, column=0, columnspan=4, sticky="w")
        ttk.Button(bar, text="Vider le cache shaders", style="Sub.TButton", command=self._clear_shaders).pack(side="left")
        ttk.Button(bar, text="Réglages par défaut", style="Sub.TButton", command=self._defaults).pack(side="left", padx=6)
        ttk.Button(bar, text="Voir la commande", style="Sub.TButton", command=self._show_cmd).pack(side="left")

        o = self._card(t, "Outils avancés & Arguments CLI (facultatif)")
        ttk.Label(o, text="DolphinTool", style="Card.TLabel").grid(row=1, column=0, sticky="w", pady=3, padx=(0, 8))
        self.var_dol = tk.StringVar(value=self.cfg.get("dolphin_tool", ""))
        ttk.Entry(o, textvariable=self.var_dol).grid(row=1, column=1, sticky="ew", padx=(0, 6))
        ttk.Button(o, text="Parcourir…", style="Sub.TButton",
                   command=lambda: self._pick_file(self.var_dol, "DolphinTool", [("DolphinTool", "DolphinTool*")])).grid(row=1, column=2)

        ttk.Label(o, text="Compilateur C", style="Card.TLabel").grid(row=2, column=0, sticky="w", pady=3, padx=(0, 8))
        self.var_gcc = tk.StringVar(value=self.cfg.get("gcc", ""))
        ttk.Entry(o, textvariable=self.var_gcc).grid(row=2, column=1, sticky="ew", padx=(0, 6))
        ttk.Button(o, text="Parcourir…", style="Sub.TButton",
                   command=lambda: self._pick_file(self.var_gcc, "gcc / clang", [("Compilateur", "gcc* clang*")])).grid(row=2, column=2, padx=(0, 4))
        if sys.platform.startswith("win"):
            ttk.Button(o, text="Installer…", style="Sub.TButton", command=self._install_gcc).grid(row=2, column=3)

        ttk.Label(o, text="Arguments CLI", style="Card.TLabel").grid(row=3, column=0, sticky="w", pady=3, padx=(0, 8))
        self.var_extra = tk.StringVar(value=self.cfg.get("extra_args", ""))
        ttk.Entry(o, textvariable=self.var_extra).grid(row=3, column=1, columnspan=2, sticky="ew", padx=(0, 6))
        self.lbl_tools = ttk.Label(o, text="", style="Muted.TLabel", wraplength=780, justify="left")
        self.lbl_tools.grid(row=4, column=0, columnspan=4, sticky="w", pady=(6, 0))

        lv = self._card(t, "Visionneuse de journaux intégrée")
        lbar = ttk.Frame(lv, style="Card.TFrame")
        lbar.grid(row=1, column=0, columnspan=4, sticky="w", pady=(0, 6))
        self.var_logsrc = tk.StringVar(value="pbr-recomp.log")
        ttk.Combobox(lbar, textvariable=self.var_logsrc, state="readonly", width=22,
                     values=["pbr-recomp.log", "pbr-prepare.log"]).pack(side="left", padx=(0, 8))
        self.var_logsrc.trace_add("write", lambda *a: self._load_log_view())
        ttk.Button(lbar, text="Actualiser", style="Sub.TButton", command=self._load_log_view).pack(side="left", padx=(0, 6))
        ttk.Button(lbar, text="Ouvrir dans l'éditeur", style="Sub.TButton", command=self._open_log).pack(side="left")
        self.txt_logview = tk.Text(lv, height=8, bg=self.pal["CARD2"], fg=self.pal["FG"], relief="flat",
                                   font=("Consolas", 9), wrap="word", bd=0, padx=10, pady=8)
        self.txt_logview.grid(row=2, column=0, columnspan=4, sticky="ew")
        self.txt_logview.configure(state="disabled")

        ab = self._card(t, "À propos — Portage Natif v" + core.VERSION)
        ttk.Label(ab, text=(
            "Recompilation statique de main.dol (Wii RPBP01) + runtime natif OpenGL 3.3 (Windows / Linux / macOS) & OpenGL ES 3.2 (Android).\n"
            "Aucun contenu du jeu n'est distribué : tout est extrait et compilé localement à partir de VOTRE disque personnel.\n"
            "Dépôt public : github.com/wk0t/pbr-pc-port · Runtime CPython embarqué (runtime/PYTHON-LICENSE.txt)."
        ), style="Card.TLabel", wraplength=780, justify="left").grid(row=1, column=0, columnspan=4, sticky="w")

    # ------------------------------------------------------------------ navigation
    def _nav_hover(self, key, enter):
        if key == self.current_page:
            return
        row, bar, ico, lbl = self._nav_widgets[key]
        bg = self.pal["SIDEBAR_HOV"] if enter else self.pal["SIDEBAR"]
        row.configure(bg=bg); bar.configure(bg=bg); ico.configure(bg=bg); lbl.configure(bg=bg)

    def _show_page(self, key):
        if key not in self._pages:
            key = "home"
        self.current_page = key
        p = self.pal
        for k, holder in self._pages.items():
            holder.pack_forget()
            row, bar, ico, lbl = self._nav_widgets[k]
            if k == key:
                row.configure(bg=p["SIDEBAR_ACT"]); bar.configure(bg=p["ACCENT"])
                ico.configure(bg=p["SIDEBAR_ACT"]); _draw_nav_icon(ico, k, p["ACCENT"])
                lbl.configure(bg=p["SIDEBAR_ACT"], fg=p["ACCENT"], font=(self._f_semi, 10))
            else:
                row.configure(bg=p["SIDEBAR"]); bar.configure(bg=p["SIDEBAR"])
                ico.configure(bg=p["SIDEBAR"]); _draw_nav_icon(ico, k, p["MUTED"])
                lbl.configure(bg=p["SIDEBAR"], fg=p["FG"], font=(self._f_ui, 10))
        self._pages[key].pack(fill="both", expand=True)
        for k, tr_key, sub in NAV_ITEMS:
            if k == key:
                self.lbl_page_title.configure(text=self._tr(tr_key))
                self.lbl_page_sub.configure(text=sub)
                break
        if key == "mods":
            self._mods_refresh()
        elif key == "saves":
            self._ds_refresh()
        elif key == "shots":
            self._shots_refresh()
        elif key == "tools":
            self._doctor_refresh()
            self._load_log_view()

    # ------------------------------------------------------------------ préréglages, profils & thème
    def _apply_preset(self, key):
        pre = core.GRAPHICS_PRESETS.get(key)
        if not pre:
            return
        self.var_scale.set(_combo_label(SCALES, pre["scale"]))
        self.var_msaa.set(_combo_label(MSAAS, pre["msaa"]))
        self.var_aniso.set(_combo_label(ANISO, pre["aniso"]))
        self.var_texfilter.set(_combo_label(TEXFILTERS, pre.get("texfilter", 0)))
        self.var_up.set(_combo_label(UPSCALE, pre["upscale"]))
        self.var_sharp.set(_combo_label(SHARP, pre["sharp"]))
        self.var_aa.set(_combo_label(AAS, pre["aa"]))
        self.var_ssao.set(_combo_label(SSAOS, pre["ssao"]))
        self.var_bloom.set(_combo_label(BLOOMS, pre.get("bloom", 0)))
        self.var_deband.set(bool(pre.get("deband", 0)))
        self.var_fpscap.set(_combo_label(FPSCAPS, pre["fpscap"]))
        self.var_framegen.set(_combo_label(FRAMEGENS, pre["framegen"]))
        self.var_tonemap.set(_combo_label(TONEMAPS, pre["tonemap"]))
        self.var_crt.set(_combo_label(CRTS, pre["crt"]))
        self.var_rev.set(bool(pre["reverb"]))
        self.var_vsync.set(bool(pre["vsync"]))
        self.var_lowlat.set(bool(pre.get("lowlat", 0)))
        self._collect()
        core.save_settings(self.st)
        self._logline("Préréglage graphique « %s » appliqué et enregistré." % key)

    def _export_profile(self):
        self._collect()
        f = filedialog.asksaveasfilename(title="Exporter un profil de réglages", defaultextension=".cfg",
                                         initialfile="pbr-profil.cfg", filetypes=[("Profil PBR", "*.cfg"), ("Tous", "*.*")])
        if not f:
            return
        try:
            core.export_profile(f, self.st)
            messagebox.showinfo("Profil exporté", "Réglages enregistrés dans :\n" + f)
        except OSError as e:
            messagebox.showerror("Export impossible", str(e))

    def _import_profile(self):
        f = filedialog.askopenfilename(title="Importer un profil de réglages", filetypes=[("Profil PBR", "*.cfg"), ("Tous", "*.*")])
        if not f:
            return
        try:
            st = core.import_profile(f)
            self.st = st
            core.save_settings(self.st)
            self._rebuild_ui()
            self._logline("Profil importé : " + f)
        except (core.PrepareError, OSError) as e:
            messagebox.showerror("Import impossible", str(e))

    def _rebuild_ui(self):
        self._close_search_popup()
        self._collect()
        core.save_config(self.cfg)
        core.save_settings(self.st)
        self.pal = dict(THEMES[self.theme_name])
        self.configure(bg=self.pal["BG"])
        for w in self.winfo_children():
            w.destroy()
        self._style()
        self._build()
        self._refresh()
        self._show_page(self.current_page)
        self.after(20, self._apply_win_titlebar)

    def _toggle_theme(self):
        self.theme_name = "clair" if self.theme_name == "sombre" else "sombre"
        self.cfg["theme"] = self.theme_name
        self._rebuild_ui()

    def _toggle_lang(self):
        self.ui_lang = "en" if self.ui_lang == "fr" else "fr"
        self.cfg["ui_lang"] = self.ui_lang
        self._rebuild_ui()

    # ------------------------------------------------------------------ captures & doctor
    def _shots_refresh(self):
        for iid in self.shot_tree.get_children():
            self.shot_tree.delete(iid)
        self._shot_paths = {}
        shots = core.list_screenshots()
        for s in shots:
            dt = datetime.datetime.fromtimestamp(s["mtime"]).strftime("%d/%m/%Y %H:%M")
            iid = self.shot_tree.insert("", "end", values=(s["name"], s["size_human"], dt))
            self._shot_paths[iid] = s["path"]
        self.lbl_shots_info.configure(text="%d capture(s) dans %s" % (len(shots), os.path.join(core.ROOT, "screenshots")))
        if not shots:
            self._shot_preview_img = None
            self.lbl_shot_preview.configure(image="", text="Aucune capture pour l'instant.\nAppuyez sur F12 en jeu pour capturer en PNG.")

    def _shot_select(self, _ev=None):
        sel = self.shot_tree.selection()
        if not sel:
            return
        p = self._shot_paths.get(sel[0], "")
        if not p or not p.lower().endswith(".png"):
            self._shot_preview_img = None
            self.lbl_shot_preview.configure(image="", text="Aperçu disponible pour les fichiers PNG\n(double-cliquez pour ouvrir).")
            return
        try:
            raw = tk.PhotoImage(file=p)
            sub = max(1, raw.width() // 310, raw.height() // 225)
            img = raw.subsample(sub, sub) if sub > 1 else raw
            self._shot_preview_img = img
            self.lbl_shot_preview.configure(image=img, text="")
        except tk.TclError:
            self._shot_preview_img = None
            self.lbl_shot_preview.configure(image="", text="Impossible d'afficher l'aperçu.")

    def _shot_open(self):
        sel = self.shot_tree.selection()
        if sel and self._shot_paths.get(sel[0]):
            core.open_path(self._shot_paths[sel[0]])

    def _shot_delete(self):
        sel = self.shot_tree.selection()
        if not sel:
            return
        p = self._shot_paths.get(sel[0])
        if not p:
            return
        if not messagebox.askyesno("Supprimer la capture", "Supprimer définitivement :\n" + os.path.basename(p) + " ?"):
            return
        try:
            core.delete_screenshot(p)
        except (core.PrepareError, OSError) as e:
            messagebox.showerror("Suppression", str(e))
        self._shots_refresh()

    def _doctor_refresh(self):
        for iid in self.doc_tree.get_children():
            self.doc_tree.delete(iid)
        labels = {"ok": "OK", "warn": "INFO", "err": "ERREUR"}
        for name, st, detail in core.run_diagnostics(self.cfg):
            self.doc_tree.insert("", "end", values=(name, labels.get(st, st), detail), tags=(st,))
        shc = core.shader_cache_info()
        self.lbl_shc.configure(text=("Cache shaders OpenGL : %s (%s)" % (shc["size_human"], shc["path"]))
                               if shc["exists"] else "Cache shaders OpenGL : vide (généré automatiquement en jeu).")

    # ------------------------------------------------------------------ mods
    def _mods_refresh(self):
        self._collect()
        for item in self.mod_tree.get_children():
            self.mod_tree.delete(item)
        self._mod_paths = {}
        packs = core.list_mod_packs(self.cfg)
        for p in packs:
            st = "Actif" if p["enabled"] else "Désactivé"
            iid = self.mod_tree.insert("", "end", values=(p["name"], p["kind"], str(p["textures"]), st))
            self._mod_paths[iid] = p["path"]
        active = sum(1 for p in packs if p["enabled"])
        total_tex = sum(p["textures"] for p in packs if p["enabled"])
        self.lbl_mods_info.configure(text="%d pack(s) détecté(s) (%d actif(s), %d texture(s) PNG) dans %s" %
                                     (len(packs), active, total_tex, core.mods_root(self.cfg)))

    def _mod_toggle(self):
        sel = self.mod_tree.selection()
        if not sel:
            return
        path = self._mod_paths.get(sel[0])
        if not path:
            return
        try:
            core.toggle_mod_pack(path)
        except (core.PrepareError, OSError) as e:
            messagebox.showerror("Mods", str(e))
        self._mods_refresh()
        self._refresh()

    def _mod_install_file(self):
        f = filedialog.askopenfilename(title="Installer un pack de textures / mod",
                                       filetypes=[("Packs PBR / OTR / ZIP", "*.otr *.o2r *.zip"), ("Tous les fichiers", "*.*")])
        if not f:
            return
        try:
            dst = core.install_mod_pack(f, self.cfg)
            self._logline("Pack installé : " + dst)
        except (core.PrepareError, OSError) as e:
            messagebox.showerror("Mods", str(e))
        self._mods_refresh()
        self._refresh()

    def _mod_install_dir(self):
        d = filedialog.askdirectory(title="Installer un dossier de textures (tex1_*.png)")
        if not d:
            return
        try:
            dst = core.install_mod_pack(d, self.cfg)
            self._logline("Dossier de textures installé : " + dst)
        except (core.PrepareError, OSError) as e:
            messagebox.showerror("Mods", str(e))
        self._mods_refresh()
        self._refresh()

    def _open_mods(self):
        d = core.mods_root(self.cfg)
        os.makedirs(d, exist_ok=True)
        core.open_path(d)

    # ------------------------------------------------------------------ DS & Wi-Fi
    def _pick_ds_save(self):
        f = filedialog.askopenfilename(title="Sauvegarde Nintendo DS Gen 4 (512 Ko)",
                                       filetypes=[("Sauvegarde DS", "*.sav *.dsv"), ("Tous les fichiers", "*.*")])
        if f:
            self.var_dssave.set(os.path.normpath(f))
            self._collect()
            core.save_config(self.cfg)
            self._ds_refresh()

    def _clear_ds_save(self):
        self.var_dssave.set("")
        self._collect()
        core.save_config(self.cfg)
        self._ds_refresh()

    def _ds_refresh(self):
        path = self.var_dssave.get().strip()
        if not path:
            self.lbl_ds_inspect.configure(text="Aucune sauvegarde Nintendo DS sélectionnée.", fg=self.pal["MUTED"])
            return
        info = core.inspect_ds_save(path)
        if info["ok"]:
            self.lbl_ds_inspect.configure(text="VALIDE · " + info["summary"], fg=self.pal["OK"])
        else:
            self.lbl_ds_inspect.configure(text="INVALIDE · " + info["error"], fg=self.pal["ERR"])

    def _copy_net_addr(self, ip):
        port = self.var_netport.get().strip() or "27900"
        addr = f"{ip}:{port}"
        self.clipboard_clear()
        self.clipboard_append(addr)
        self._logline("Adresse copiée dans le presse-papiers : " + addr)

    def _net_preset(self, enable, port, peer):
        self.var_net.set(enable)
        self.var_netport.set(str(port))
        self.var_netpeer.set(peer)
        self._collect()
        core.save_config(self.cfg)
        self._logline("Réglage réseau UDP appliqué (actif=%s, port=%d, pair=%s)." % (enable, port, peer or "auto LAN"))

    # ------------------------------------------------------------------ manettes
    def _pad_src_label(self, srcs):
        lab = {src: name for name, src in core.PAD_SOURCES}
        parts = [lab.get(x, x) for x in srcs]
        return "Aucun" if parts == ["none"] else " + ".join(parts)

    def _pad_label_src(self, label):
        for name, src in core.PAD_SOURCES:
            if name == label:
                return [src]
        out = []
        for part in label.split(" + "):
            part = part.strip()
            for name, src in core.PAD_SOURCES:
                if name == part:
                    out.append(src)
                    break
            else:
                out.append(part)
        return out or ["none"]

    def _pad_show(self):
        pad = int(self.var_pad.get().split()[1]) - 1
        eff = core.padmap_effective(core.load_padmap())[pad]
        for act, (var, cb) in self.pad_vars.items():
            cur = self._pad_src_label(eff[act])
            values = [name for name, _ in core.PAD_SOURCES]
            if cur not in values:
                values.append(cur)
            cb.configure(values=values)
            var.set(cur)

    def _pad_save(self):
        pad = int(self.var_pad.get().split()[1]) - 1
        pm = core.load_padmap()
        pm.setdefault(pad, {})
        for act, (var, _cb) in self.pad_vars.items():
            pm[pad][act] = self._pad_label_src(var.get())
        core.save_padmap(pm)
        self._logline("Mapping manette %d enregistré dans pbr-padmap.cfg." % (pad + 1))

    def _pad_default(self):
        pad = int(self.var_pad.get().split()[1]) - 1
        pm = core.load_padmap()
        pm[pad] = {act: list(core.PAD_DEFAULTS[act]) for act in core.PAD_ACTIONS}
        core.save_padmap(pm)
        self._pad_show()
        self._logline("Mapping XInput par défaut rétabli pour la manette %d." % (pad + 1))

    def _pad_detect(self):
        self._logline("Détection des manettes (--padlist)…")
        def work():
            out = core.list_pads()
            for line in out.strip().splitlines():
                self._logline("  " + line)
        threading.Thread(target=work, daemon=True).start()

    def _pad_open(self):
        if not os.path.isfile(core.PADMAP):
            core.save_padmap({0: {act: list(core.PAD_DEFAULTS[act]) for act in core.PAD_ACTIONS}})
        core.open_path(core.PADMAP)

    # ------------------------------------------------------------------ état & sauvegarde config
    def _logline(self, s):
        self._session_lines.append(s)
        if len(self._session_lines) > 500:
            self._session_lines = self._session_lines[-500:]
        def put():
            try:
                self.txt.configure(state="normal")
                self.txt.insert("end", s + "\n")
                self.txt.see("end")
                self.txt.configure(state="disabled")
            except tk.TclError:
                pass
        self.after(0, put)

    def _load_log_view(self):
        fn = self.var_logsrc.get()
        p = os.path.join(core.HERE, fn)
        content = "(fichier absent : %s)" % fn
        if os.path.isfile(p):
            try:
                with open(p, encoding="utf-8", errors="replace") as f:
                    lines = f.readlines()[-200:]
                content = "".join(lines) or "(journal vide)"
            except OSError as e:
                content = str(e)
        self.txt_logview.configure(state="normal")
        self.txt_logview.delete("1.0", "end")
        self.txt_logview.insert("end", content)
        self.txt_logview.see("end")
        self.txt_logview.configure(state="disabled")

    def _collect(self):
        self.cfg["image"] = self.var_img.get().strip()
        self.cfg["dolphin_tool"] = self.var_dol.get().strip()
        self.cfg["gcc"] = self.var_gcc.get().strip()
        w = dict(WINDOWS).get(self.var_win.get())
        if w is None:
            try:
                w = (int(self.var_ww.get()), int(self.var_wh.get()))
                w = (min(max(w[0], 320), 7680), min(max(w[1], 240), 4320))
            except ValueError:
                w = (1280, 960)
                self.var_ww.set("1280"); self.var_wh.set("960")
        self.cfg["window"] = list(w)
        self.cfg["mods_dir"] = self.var_modsdir.get().strip()
        self.cfg["extra_args"] = self.var_extra.get().strip()
        self.cfg["gx_thread"] = bool(self.var_thr.get())
        self.cfg["pgo"] = bool(self.var_pgo.get())
        self.cfg["minimize"] = bool(self.var_min.get())
        self.cfg["mods"] = bool(self.var_mods.get())
        self.cfg["texdump"] = bool(self.var_dump.get())
        self.cfg["ds_save"] = self.var_dssave.get().strip()
        self.cfg["net_enable"] = bool(self.var_net.get())
        try:
            np = int(self.var_netport.get().strip())
            self.cfg["net_port"] = np if 1024 <= np <= 65000 else 27900
        except ValueError:
            self.cfg["net_port"] = 27900
        self.cfg["net_peer"] = self.var_netpeer.get().strip()
        self.cfg["theme"] = self.theme_name
        self.cfg["ui_lang"] = self.ui_lang

        self.st.update(
            scale=dict(SCALES)[self.var_scale.get()],
            msaa=dict(MSAAS)[self.var_msaa.get()],
            aniso=dict(ANISO)[self.var_aniso.get()],
            texfilter=dict(TEXFILTERS)[self.var_texfilter.get()],
            lodbias=int(self.var_lodbias.get()),
            upscale=dict(UPSCALE)[self.var_up.get()],
            sharp=dict(SHARP)[self.var_sharp.get()],
            aa=dict(AAS)[self.var_aa.get()],
            ssao=dict(SSAOS)[self.var_ssao.get()],
            bloom=dict(BLOOMS)[self.var_bloom.get()],
            deband=int(self.var_deband.get()),
            colorblind=dict(COLORBLINDS)[self.var_colorblind.get()],
            vignette=int(self.var_vignette.get()),
            grain=int(self.var_grain.get()),
            overscan=int(self.var_overscan.get()),
            monitor=dict(MONITORS)[self.var_monitor.get()],
            fpscap=dict(FPSCAPS)[self.var_fpscap.get()],
            framegen=dict(FRAMEGENS)[self.var_framegen.get()],
            fps=dict(HUDS)[self.var_fps.get()],
            hud_pos=dict(HUD_POS)[self.var_hudpos.get()],
            tonemap=dict(TONEMAPS)[self.var_tonemap.get()],
            crt=dict(CRTS)[self.var_crt.get()],
            fullscreen=int(self.var_full.get()),
            limit60=int(self.var_lim.get()),
            lowlat=int(self.var_lowlat.get()),
            volume=int(self.var_vol.get()),
            mute=int(self.var_mute.get()),
            bgmute=int(self.var_bgmute.get()),
            reverb=int(self.var_rev.get()),
            audiobuf=dict(AUDIOBUFS)[self.var_audiobuf.get()],
            stereowidth=int(self.var_stereowidth.get()),
            limiter=int(self.var_limiter.get()),
            widescreen=int(self.var_wide.get()),
            language=dict(LANGS)[self.var_lang.get()],
            soundmode=dict(SOUNDS)[self.var_snd.get()],
            vsync=int(self.var_vsync.get()),
            aspect=dict(ASPECTS)[self.var_aspect.get()],
            oscursor=int(self.var_oscur.get()),
            clipcursor=int(self.var_clipcur.get()),
            priority=int(self.var_prio.get()),
            bgpause=int(self.var_bgp.get()),
            pixfilter=int(self.var_pixf.get()),
            rumble=int(self.var_rumble.get()),
            rumble_str=dict(RUMBLESTRS)[self.var_rumblestr.get()],
            ptrsens=int(self.var_ptrsens.get()),
            deadzone=int(self.var_deadzone.get()),
            invy=int(self.var_invy.get()),
            ffspeed=dict(FFSPEEDS)[self.var_ffspeed.get()],
            **{k: int(v.get()) for k, v in self.img_vars.items()},
        )
        try:
            self.st["clock"] = parse_clock(self.var_clock.get())
        except ValueError:
            self.st["clock"] = 0
            self.var_clock.set("")
            messagebox.showwarning("Date de la console", "Date invalide (format JJ/MM/AAAA HH:MM, années 2000 à 2035) : l'horloge du PC est utilisée.")

    def _refresh(self):
        st = {n: (ok, d) for n, ok, d in core.status(self.cfg)}
        p = self.pal
        for n, lbl in self.lbl_status.items():
            ok, d = st[n]
            lbl.configure(text=("OK  " if ok else "KO  ") + n + (" — " + d if d else ""),
                          foreground=(p["OK"] if ok else p["ERR"]))
        ext_ok, ext_d = st["Extracteur disque"]
        gcc_ok, gcc_d = st["Compilateur gcc"]
        self.lbl_tools.configure(text="Extracteur : %s\nCompilateur : %s" % (ext_d, gcc_d))

        ready = bool(core.find_exe()) and st["Disque extrait"][0]
        self.btn.state(["!disabled"] if ready and not self.proc else ["disabled"])
        self.btn_prep.state(["disabled"] if self.busy else ["!disabled"])

        packs = core.list_mod_packs(self.cfg)
        active_mods = sum(1 for x in packs if x["enabled"])
        has_save = core.save_present()
        self.hero_badges["disc"].configure(text="Disque OK" if st["Disque extrait"][0] else "Disque manquant",
                                           fg=p["OK"] if st["Disque extrait"][0] else p["WARN"])
        self.hero_badges["exe"].configure(text="Exécutable prêt" if bool(core.find_exe()) else "À compiler",
                                          fg=p["OK"] if bool(core.find_exe()) else p["WARN"])
        self.hero_badges["mods"].configure(text="%d mod(s) actif(s)" % active_mods,
                                           fg="#93c5fd" if active_mods else "#cbd7f5")
        self.hero_badges["save"].configure(text="Sauvegarde OK" if has_save else "Nouvelle partie",
                                           fg=p["OK"] if has_save else "#cbd7f5")

        self.lbl_save.configure(text=("Sauvegarde présente : " + os.path.join(core.NAND_DIR, "GeniusPbr", "PbrSaveData"))
                                if has_save else "Aucune sauvegarde pour l'instant : créée automatiquement à la première partie.")
        self._ds_refresh()

        if self.busy:
            pill, col = self._tr("preparing"), p["ACCENT"]
        elif self.proc:
            pill, col = self._tr("running"), p["OK"]
        elif ready:
            pill, col = self._tr("ready"), p["OK"]
        else:
            pill, col = self._tr("not_ready"), p["ERR"]
        self.lbl_pill.configure(text=pill, fg=col)
        if not self.proc and not self.busy:
            self.lbl_run.configure(text="Prêt — F1 menu 7 onglets · F2 avance rapide · F3 graphe · F12 capture." if ready else "Choisissez votre disque puis cliquez sur « Préparer le jeu ».")

    # ------------------------------------------------------------------ actions fichiers / outils
    def _pick_image(self):
        f = filedialog.askopenfilename(title="Image du disque Wii",
                                       filetypes=[("Images Wii", "*.iso *.rvz *.wia *.gcz *.wbfs *.ciso"), ("Tous les fichiers", "*.*")])
        if f:
            self.var_img.set(os.path.normpath(f))

    def _pick_folder(self):
        d = filedialog.askdirectory(title="Dossier du disque extrait (contient sys et files)")
        if d:
            self.var_img.set(os.path.normpath(d))

    def _pick_dir(self, var, title):
        d = filedialog.askdirectory(title=title)
        if d:
            var.set(os.path.normpath(d))
            self._collect()
            core.save_config(self.cfg)
            self._refresh()
            if self.current_page == "mods":
                self._mods_refresh()

    def _pick_file(self, var, title, types):
        f = filedialog.askopenfilename(title=title, filetypes=types + [("Tous les fichiers", "*.*")])
        if f:
            var.set(os.path.normpath(f))
            self._collect()
            core.save_config(self.cfg)
            self._refresh()

    def _open_game_dir(self):
        d = core.game_dir(self.cfg)
        if os.path.isdir(d):
            core.open_path(d)
        else:
            messagebox.showinfo("Disque", "Le dossier extrait n'existe pas encore : lancez d'abord « Préparer le jeu ».")

    def _open_shots(self):
        d = os.path.join(core.ROOT, "screenshots")
        os.makedirs(d, exist_ok=True)
        core.open_path(d)

    def _open_saves(self):
        d = os.path.join(core.ROOT, "build", "recomp", "nand")
        os.makedirs(d, exist_ok=True)
        core.open_path(d)

    def _open_log(self):
        log = os.path.join(core.HERE, "pbr-recomp.log")
        if os.path.isfile(log):
            core.open_path(log)
        else:
            messagebox.showinfo("Journal", "Aucun journal pour l'instant.")

    def _check_disc(self):
        self._collect()
        core.save_config(self.cfg)
        gdir = core.game_dir(self.cfg)
        ok, msg = core.check_game_dir(gdir) if os.path.isdir(gdir) else (False, "pas encore extrait (choisissez l'image du disque)")
        (messagebox.showinfo if ok else messagebox.showwarning)("Disque", msg + "\n\nDossier : " + gdir)
        self._refresh()

    def _show_cmd(self):
        self._collect()
        core.save_config(self.cfg)
        try:
            cmd, env = core.build_command(self.cfg)
            self._logline("Commande : " + " ".join(cmd))
            extra = {k: v for k, v in env.items() if k.startswith("PBR_")}
            if extra:
                self._logline("Variables : " + " ".join(k + "=" + v for k, v in sorted(extra.items())))
            messagebox.showinfo("Ligne de commande", " ".join(cmd))
        except Exception as e:   # noqa: BLE001
            self._logline("Ligne de commande indisponible : " + repr(e))

    def _save_backup(self):
        z = core.backup_save()
        messagebox.showinfo("Sauvegarde", ("Copie créée : " + z) if z else "Aucune sauvegarde à copier.")

    def _save_restore(self):
        if self.proc:
            messagebox.showwarning("Sauvegarde", "Fermez le jeu avant de restaurer une sauvegarde.")
            return
        f = filedialog.askopenfilename(title="Copie de sauvegarde", initialdir=core.SAVE_BACKUPS, filetypes=[("Copies de sauvegarde", "*.zip")])
        if f:
            try:
                core.restore_save(f)
                messagebox.showinfo("Sauvegarde", "Sauvegarde restaurée (l'ancienne a été copiée).")
            except (core.PrepareError, OSError, ValueError) as e:
                messagebox.showerror("Sauvegarde", str(e))
            self._refresh()

    def _save_import(self):
        if self.proc:
            messagebox.showwarning("Sauvegarde", "Fermez le jeu avant d'importer une sauvegarde.")
            return
        d = filedialog.askdirectory(title="Dossier de sauvegarde Dolphin (Wii/title/00010000/52504250/data)")
        if d:
            try:
                core.import_dolphin_save(d)
                messagebox.showinfo("Sauvegarde", "Sauvegarde importée (l'ancienne a été copiée).")
            except (core.PrepareError, OSError) as e:
                messagebox.showerror("Sauvegarde", str(e))
            self._refresh()

    def _benchmark(self):
        if self.proc:
            messagebox.showwarning("Mesure", "Le jeu tourne déjà.")
            return
        self._collect()
        core.save_config(self.cfg)
        core.save_settings(self.st)
        self._show_page("home")
        self._logline("Mesure des performances (15 s)…")
        def work():
            core.benchmark(self.cfg, self._logline, seconds=15)
            self.after(0, self._refresh)
        threading.Thread(target=work, daemon=True).start()

    def _clear_shaders(self):
        ok, msg = core.clear_shader_cache()
        messagebox.showinfo("Cache shaders", msg)
        if self.current_page == "tools":
            self._doctor_refresh()

    def _defaults(self):
        if not messagebox.askyesno("Réglages par défaut", "Rétablir tous les réglages graphiques, son et système ? (langue et date Wii conservées)"):
            return
        keep = {k: self.st.get(k) for k in ("language", "clock")}
        self.st = dict(core.DEFAULT_SETTINGS)
        self.st.update(keep)
        core.save_settings(self.st)
        self._rebuild_ui()

    def _install_gcc(self):
        if not shutil.which("winget"):
            messagebox.showinfo("Compilateur", "winget est introuvable. Note : « Préparer le jeu » télécharge aussi MinGW-w64 automatiquement.")
            return
        if not messagebox.askyesno("Installer MinGW-w64", "Lancer winget install BrechtSanders.WinLibs.POSIX.UCRT (~300 Mo) ?"):
            return
        self._logline("Installation de MinGW-w64 par winget…")
        def work():
            r = subprocess.run(["winget", "install", "-e", "--id", "BrechtSanders.WinLibs.POSIX.UCRT",
                                "--accept-package-agreements", "--accept-source-agreements"],
                               capture_output=True, text=True, encoding="utf-8", errors="replace",
                               creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            self._logline((r.stdout or "")[-600:] + (r.stderr or "")[-300:])
            gcc = core.find_gcc(self.cfg)
            if gcc:
                gdir = os.path.dirname(gcc)
                if gdir.lower() not in os.environ.get("PATH", "").lower():
                    os.environ["PATH"] = gdir + os.pathsep + os.environ.get("PATH", "")
                self._logline("Compilateur MinGW-w64 détecté : " + gcc)
            self.after(0, self._refresh)
        threading.Thread(target=work, daemon=True).start()

    def _cancel(self):
        self.cancel = True
        self._logline("Annulation demandée…")

    def _prepare(self):
        self._collect()
        core.save_config(self.cfg)
        self.busy, self.cancel = True, False
        self.btn_cancel.state(["!disabled"])
        self.prog.pack(side="left", padx=10)
        self.prog.start(70)
        self._refresh()
        def work():
            try:
                core.prepare(self.cfg, self._logline, lambda: self.cancel)
            except core.PrepareError as e:
                self._logline("ERREUR : " + str(e))
            except Exception as e:   # noqa: BLE001
                self._logline("ERREUR inattendue : " + repr(e))
            finally:
                self.busy = False
                self.after(0, lambda: (self.btn_cancel.state(["disabled"]), self.prog.stop(), self.prog.pack_forget(), self._refresh()))
        threading.Thread(target=work, daemon=True).start()

    def _play(self):
        self._collect()
        self._pad_save()
        core.save_config(self.cfg)
        core.save_settings(self.st)
        try:
            self.proc, self.logf = core.launch(self.cfg)
        except (core.PrepareError, OSError) as e:
            messagebox.showerror("Lancement impossible", str(e))
            return
        self.lbl_run.configure(text="Jeu en cours…")
        if self.cfg.get("minimize", True):
            self.iconify()
        self._refresh()
        threading.Thread(target=self._wait, daemon=True).start()

    def _wait(self):
        code = self.proc.wait()
        if self.logf:
            self.logf.close()
        self.after(0, lambda: self._ended(code))

    def _ended(self, code):
        self.proc = None
        self.deiconify()
        self.st = core.load_settings()
        self.lbl_run.configure(text="" if not code else "Jeu terminé (code %d)" % code)
        self._refresh()
        if code not in (0, None):
            messagebox.showwarning("Le jeu s'est arrêté", core.exit_message(code))


# -------------------------------------------------------------------------------- CLI & RecompLauncher

def attach_console():
    """Force UTF-8 (errors='replace') sur stdout/stderr et rattache les tubes de RecompLauncher si sys.stdout vaut None."""
    for name in ("stdout", "stderr"):
        for attr in (name, "__" + name + "__"):
            s = getattr(sys, attr, None)
            if s is not None and hasattr(s, "reconfigure"):
                try:
                    s.reconfigure(encoding="utf-8", errors="replace", line_buffering=True)
                except (OSError, AttributeError, ValueError):
                    pass
    if not sys.platform.startswith("win"):
        return
    if sys.stdout is not None and sys.__stdout__ is not None:
        return
    try:
        import ctypes
        import msvcrt
        k32 = ctypes.windll.kernel32
        k32.GetStdHandle.restype = ctypes.c_void_p
        for name, std in (("stdout", -11), ("stderr", -12)):
            if getattr(sys, name, None) is not None and getattr(sys, "__" + name + "__", None) is not None:
                continue
            h = k32.GetStdHandle(std)
            if h and h != ctypes.c_void_p(-1).value:
                f = os.fdopen(msvcrt.open_osfhandle(h, os.O_WRONLY), "w", encoding="utf-8", errors="replace", buffering=1)
                setattr(sys, name, f)
                setattr(sys, "__" + name + "__", f)
    except (OSError, AttributeError, ValueError):
        pass


PROGRESS_MARKS = (
    ("Téléchargement de nodtool", 0.03, "Downloading disc extractor (nodtool)"),
    ("Extraction", 0.05, "Extracting your disc"),
    ("Dossier déjà extrait", 0.2, "Using your extracted folder"),
    ("Disque déjà extrait", 0.2, "Disc already extracted"),
    ("Téléchargement de symbols", 0.22, "Downloading symbols.txt"),
    ("Génération du code C", 0.25, "Generating C code from main.dol"),
    ("Code C déjà généré", 0.4, "C code already generated"),
    ("Téléchargement du compilateur MinGW-w64", 0.405, "Downloading MinGW-w64 compiler (first time only)"),
    ("Extraction du compilateur MinGW-w64", 0.412, "Extracting MinGW-w64 compiler"),
    ("Installation du compilateur MinGW-w64", 0.415, "Installing MinGW-w64 compiler"),
    ("Compilation de pbr_recomp", 0.42, "Compiling the game (about 10 minutes)"),
    ("Compilation de pbr_recomp_v3", 0.7, "Compiling the AVX2 version"),
    ("Exécutable déjà compilé", 0.98, "Already built"),
    ("Optimisation guidée", 0.9, "Profile-guided optimisation"),
    ("Prêt.", 1.0, "Ready"),
)


def progress_line(msg):
    for key, frac, text in PROGRESS_MARKS:
        if msg.startswith(key):
            return "progress %g %s" % (frac, text)
    m = re.search(r"(\d+) ?%", msg)
    if m and msg.strip().endswith("%") and msg.strip()[:-1].strip().isdigit():
        return "progress %.3f Working (%s %%)" % (0.05 + 0.15 * int(m.group(1)) / 100.0, m.group(1))
    return None


def _open_prepare_log():
    try:
        os.makedirs(core.HERE, exist_ok=True)
        path = os.path.join(core.HERE, "pbr-prepare.log")
        for k in (2, 1):
            older = os.path.join(core.HERE, "pbr-prepare.%d.log" % k)
            newer = path if k == 1 else os.path.join(core.HERE, "pbr-prepare.%d.log" % (k - 1))
            try:
                if os.path.isfile(newer):
                    os.replace(newer, older)
            except OSError:
                pass
        return open(path, "w", encoding="utf-8", errors="replace", buffering=1)
    except OSError:
        return None


def game_arg(argv):
    for i, a in enumerate(argv):
        if a.startswith("--game="):
            return a[len("--game="):]
        if a == "--game" and i + 1 < len(argv):
            return argv[i + 1]
    i = argv.index("--prepare") if "--prepare" in argv else -1
    if 0 <= i < len(argv) - 1 and not argv[i + 1].startswith("--"):
        return argv[i + 1]
    return ""


def cli(argv):
    if any(a in argv for a in ("--status", "--prepare", "--print-cmd", "--play")):
        attach_console()
    cfg = core.load_config()
    if "--status" in argv:
        for n, ok, d in core.status(cfg):
            print(("OK  " if ok else "KO  ") + n + ((" — " + d) if d else ""))
        return 0
    if "--prepare" in argv:
        plog = _open_prepare_log()

        def out(m):
            if plog is not None:
                try:
                    plog.write(m + "\n")
                    plog.flush()
                except OSError:
                    pass
            o = sys.__stdout__ or sys.stdout
            if o is None:
                return
            pl = progress_line(m)
            if pl:
                print(pl, file=o, flush=True)
            print(m, file=o, flush=True)

        def out_err(m):
            out(m)
            e = sys.__stderr__ or sys.stderr
            if e is not None and e is not (sys.__stdout__ or sys.stdout):
                try:
                    print(m, file=e, flush=True)
                except OSError:
                    pass

        try:
            image = game_arg(argv)
            if image and os.environ.get("RECOMPLAUNCHER") == "1" and os.path.isdir(image):
                found = core._locate_game_dir(image)
                if found and os.path.abspath(found) != os.path.abspath(core.GAME_DIR) and not core.check_game_dir(core.GAME_DIR)[0]:
                    out("progress 0.05 Copying your extracted folder")
                    tmp = core.GAME_DIR + ".part"
                    shutil.rmtree(tmp, ignore_errors=True)
                    shutil.copytree(found, tmp)
                    shutil.rmtree(core.GAME_DIR, ignore_errors=True)
                    core._move_dir_retry(tmp, core.GAME_DIR)
                if found:
                    image = core.GAME_DIR
            if image:
                cfg["image"] = image
                core.save_config(cfg)
            core.prepare(cfg, out)
            return 0
        except core.PrepareError as e:
            out_err("ERREUR : " + str(e))
            return 1
        except Exception as e:   # noqa: BLE001
            import traceback
            tb = traceback.format_exc()
            out_err("ERREUR inattendue / Unexpected error : " + repr(e))
            if plog is not None:
                try:
                    plog.write(tb + "\n")
                    plog.flush()
                except OSError:
                    pass
            e_stream = sys.__stderr__ or sys.stderr or sys.__stdout__ or sys.stdout
            if e_stream is not None:
                try:
                    print(tb, file=e_stream, flush=True)
                except OSError:
                    pass
            return 1
        finally:
            if plog is not None:
                try:
                    plog.close()
                except OSError:
                    pass
    if "--print-cmd" in argv:
        cmd, env = core.build_command(cfg)
        print(" ".join(f'"{c}"' if " " in c else c for c in cmd), "| PBR_GXTHREAD=" + env["PBR_GXTHREAD"])
        return 0
    if "--play" in argv:
        try:
            proc, logf = core.launch(cfg)
        except core.PrepareError as e:
            print("ERREUR : " + str(e))
            return 1
        code = proc.wait()
        logf.close()
        return code
    return None


def main():
    rc = cli(sys.argv[1:])
    if rc is not None:
        sys.exit(rc)
    if tk is None:
        sys.exit("tkinter indisponible : installez Python depuis python.org (avec Tcl/Tk) pour l'interface graphique, ou utilisez --prepare / --play.")
    App().mainloop()


if __name__ == "__main__":
    main()
