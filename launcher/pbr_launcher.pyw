"""Lanceur du portage natif de Pokémon Battle Revolution (PC, Windows) — v1.4.0.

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
    ("Personnalisée…", None),
]
SCALES = [
    ("1x — Natif Wii (640×528)", 1),
    ("2x — HD (1280×1056)", 2),
    ("3x — 1440p (1920×1584)", 3),
    ("4x — QHD+ (2560×2112)", 4),
    ("5x — ~4K (3200×2640)", 5),
    ("6x — 4K+ (très lourd)", 6),
    ("8x — Extrême (5120×4224)", 8),
]
MSAAS = [("Désactivé", 0), ("2x MSAA matériel", 2), ("4x MSAA matériel", 4), ("8x MSAA matériel", 8)]
UPSCALE = [
    ("Bilinéaire (d'origine)", 0),
    ("AMD FSR 1 (EASU + RCAS)", 1),
    ("NVIDIA Image Scaling (NIS)", 2),
    ("AMD FidelityFX CAS", 3),
    ("Qualcomm Snapdragon GSR v1", 4),
    ("Temporal Super Resolution (TSR)", 5),
]
SHARP = [("Maximale", 0), ("Forte", 1), ("Moyenne", 2), ("Faible", 3), ("Minimale", 4)]
AAS = [("Désactivé", 0), ("FXAA standard", 1), ("FXAA fort", 2), ("SMAA (haute qualité)", 3)]
ANISO = [("Désactivé (d'origine)", 0), ("2x", 2), ("4x", 4), ("8x", 8), ("16x", 16)]
SSAOS = [("Désactivé", 0), ("Subtil (léger)", 1), ("Moyen (profondeur)", 2)]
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
HUDS = [("Masqué", 0), ("Compact (FPS + ms)", 1), ("Télémétrie complète (F3)", 2)]
TONEMAPS = [
    ("Désactivé (couleurs d'origine)", 0),
    ("ACES Filmic (cinéma)", 1),
    ("Reinhard HDR (équilibré)", 2),
    ("Pokétopia vif (contraste chaud)", 3),
]
CRTS = [("Désactivé", 0), ("Scanlines fines", 1), ("Écran CRT (grille + vignette)", 2)]
ASPECTS = [
    ("Format conservé (4:3 ou 16:9)", 0),
    ("Étiré à la fenêtre", 1),
    ("Pixels entiers (bordures noires possibles)", 2),
]
LANGS = [("Anglais", 1), ("Allemand", 2), ("Français", 3), ("Espagnol", 4), ("Italien", 5), ("Néerlandais", 6)]
SOUNDS = [("Mono", 0), ("Stéréo", 1), ("Surround", 2)]

THEMES = {
    "sombre": dict(
        BG="#0c0f16", SIDEBAR="#111622", SIDEBAR_HOV="#1a2236", SIDEBAR_ACT="#1e2d4f",
        CARD="#151b28", CARD2="#1c2436", BORDER="#253048", HERO="#13244a",
        FG="#eef2fa", MUTED="#8e9ab2", ACCENT="#ffcb05", ACCENT_HOV="#ffd842",
        ACCENT2="#3b6de8", ACCENT2_HOV="#5280f5", OK="#4ade80", WARN="#fbbf24", ERR="#f87171",
    ),
    "clair": dict(
        BG="#f0f4fa", SIDEBAR="#e3eaf6", SIDEBAR_HOV="#d4dff2", SIDEBAR_ACT="#c3d4f2",
        CARD="#ffffff", CARD2="#edf1f8", BORDER="#cbd5e8", HERO="#1d3a7a",
        FG="#141b2d", MUTED="#515f78", ACCENT="#e5ae00", ACCENT_HOV="#f5bf10",
        ACCENT2="#2b55c4", ACCENT2_HOV="#3c67da", OK="#15803d", WARN="#b45309", ERR="#dc2626",
    ),
}

STRINGS = {
    "fr": {
        "nav_home": "Accueil", "nav_graphics": "Graphismes & FPS", "nav_image": "Image & Couleurs",
        "nav_audio": "Son & Wii", "nav_pads": "Manettes", "nav_mods": "Mods & Textures",
        "nav_saves": "Sauvegardes & DS", "nav_network": "Wi-Fi LAN", "nav_tools": "Outils & Journaux",
        "play": "JOUER", "prepare": "Préparer le jeu", "cancel": "Annuler",
        "ready": "Prêt à jouer", "not_ready": "À préparer", "preparing": "Préparation…", "running": "Jeu en cours",
        "open_dir": "Dossier", "open_shots": "Captures", "open_log": "Journal",
        "hero_sub": "Recompilation statique native OpenGL 3.3 — sans émulateur. Utilise votre propre disque européen (RPBP01).",
        "presets_title": "Préréglages rapides (appliqués immédiatement)",
        "p_low_t": "Performance APU", "p_low_d": "1x · MSAA Off · 60 FPS\nPour iGPU / petites configs",
        "p_bal_t": "Équilibré 1080p", "p_bal_d": "2x · MSAA 2x · CAS · 120 FPS\nFlux optique activé",
        "p_qual_t": "Qualité 1440p", "p_qual_d": "3x · MSAA 4x · FSR 1 · SMAA\nSSAO · ACES · 144 FPS",
        "p_ult_t": "Ultra 4K", "p_ult_d": "5x · MSAA 4x · TSR · SMAA\nSSAO Moyen · Flux optique HQ",
        "disc_title": "Votre image de disque (tous formats Wii pris en charge)",
        "disc_hint": "Formats reconnus : .iso, .rvz, .wia, .gcz, .wbfs, .ciso ou dossier extrait (sys + files). "
                     "L'extracteur (nodtool) et le compilateur (MinGW-w64) sont téléchargés automatiquement si absents.",
    },
    "en": {
        "nav_home": "Home", "nav_graphics": "Graphics & FPS", "nav_image": "Image & Color",
        "nav_audio": "Audio & Wii", "nav_pads": "Controllers", "nav_mods": "Mods & Textures",
        "nav_saves": "Saves & DS", "nav_network": "Wi-Fi LAN", "nav_tools": "Tools & Logs",
        "play": "PLAY", "prepare": "Prepare Game", "cancel": "Cancel",
        "ready": "Ready to Play", "not_ready": "Setup Needed", "preparing": "Preparing…", "running": "Game Running",
        "open_dir": "Folder", "open_shots": "Screenshots", "open_log": "Log",
        "hero_sub": "Native OpenGL 3.3 static recompilation — no emulator. Uses your own European disc (RPBP01).",
        "presets_title": "Quick Graphics Presets (one-click)",
        "p_low_t": "APU Performance", "p_low_d": "1x · MSAA Off · 60 FPS\nLow-spec / iGPU friendly",
        "p_bal_t": "Balanced 1080p", "p_bal_d": "2x · MSAA 2x · CAS · 120 FPS\nOptical-Flow smooth FPS",
        "p_qual_t": "Quality 1440p", "p_qual_d": "3x · MSAA 4x · FSR 1 · SMAA\nSSAO · ACES · 144 FPS",
        "p_ult_t": "Ultra 4K", "p_ult_d": "5x · MSAA 4x · TSR · SMAA\nMedium SSAO · HQ Optical Flow",
        "disc_title": "Your Disc Image (all Wii formats supported)",
        "disc_hint": "Supported formats: .iso, .rvz, .wia, .gcz, .wbfs, .ciso or extracted folder (sys + files). "
                     "Disc extractor (nodtool) and compiler (MinGW-w64) are downloaded automatically if needed.",
    },
}

NAV_ITEMS = [
    ("home", "nav_home", "Tableau de bord, préréglages rapides et préparation du disque"),
    ("graphics", "nav_graphics", "Résolution interne, MSAA matériel, FSR / NIS / CAS / SGSR / TSR, > 60 FPS"),
    ("image", "nav_image", "Luminosité, contraste, vibrance, Tone Mapping HDR et filtre rétro CRT"),
    ("audio", "nav_audio", "Volume, réverbération, langue Wii, horloge et vibrations manette"),
    ("pads", "nav_pads", "Mapping personnalisé pour les manettes 1 à 4 (XInput et DirectInput)"),
    ("mods", "nav_mods", "Gestionnaire de packs de textures (.otr, .o2r, .zip, dossiers) et extraction PNG"),
    ("saves", "nav_saves", "Sauvegarde Wii, import Dolphin et inspecteur de sauvegarde DS Génération 4"),
    ("network", "nav_network", "Multijoueur PC-à-PC en UDP (LAN, Internet ou VPN, 2 fenêtres locales)"),
    ("tools", "nav_tools", "Performances, benchmark 15 s, journaux intégrés, outils et informations"),
]

CONTROLS_TEXT = (
    "Souris : pointeur Wiimote (curseur Poké Ball) · Clic gauche = A · Clic droit / molette = B · Molette = Haut/Bas.\n"
    "Clavier : Entrée / Espace = A · Retour / X = B · Flèches / ZQSD = Croix · 1 / 2 · + / - (P / M) · Échap / Tab = HOME.\n"
    "Manettes 1 à 4 : XInput (Xbox) et DirectInput (PlayStation, Switch Pro…), vibrations supportées, stick droit = pointeur.\n"
    "Raccourcis en jeu : F1 (ou Back+Start) = Menu réglages · F2 = Avance rapide 2× · F3 = HUD télémétrie · "
    "F11 / Alt+Entrée = Plein écran · F12 = Capture PNG (dossier screenshots/)."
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
        self.proc = None
        self.logf = None
        self.busy = False
        self.cancel = False
        self.current_page = "home"
        self._session_lines = []
        self._nav_widgets = {}
        self._pages = {}
        self._page_canvases = {}

        self.title("Pokémon Battle Revolution — Portage PC v" + core.VERSION)
        self.configure(bg=self.pal["BG"])
        if _asset("pbr.ico"):
            try:
                self.iconbitmap(default=_asset("pbr.ico"))
            except tk.TclError:
                pass

        wx, wy, ww, wh = 0, 0, self.winfo_screenwidth(), self.winfo_screenheight() - 48
        try:
            import ctypes
            from ctypes import wintypes
            r = wintypes.RECT()
            if ctypes.windll.user32.SystemParametersInfoW(0x30, 0, ctypes.byref(r), 0):
                wx, wy, ww, wh = r.left, r.top, r.right - r.left, r.bottom - r.top
        except Exception:
            pass
        win_w = min(1080, max(920, ww - 80))
        win_h = min(780, max(620, wh - 70))
        self.geometry("%dx%d+%d+%d" % (win_w, win_h, wx + max(0, (ww - win_w) // 2), wy + max(0, (wh - win_h) // 2)))
        self.minsize(900, 600)

        self._style()
        self._build()
        self._refresh()
        self._select_initial_page()
        self.after(20, self._apply_win_titlebar)

    def _apply_win_titlebar(self):
        """Barre de titre sombre native Windows 10/11 (DWMWA_USE_IMMERSIVE_DARK_MODE)."""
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
            "graphismes": "graphics", "graphics": "graphics",
            "image": "image",
            "son": "audio", "audio": "audio", "console wii": "audio", "wii": "audio",
            "manettes": "pads", "pads": "pads", "controllers": "pads",
            "mods": "mods",
            "sauvegardes": "saves", "saves": "saves", "ds": "saves",
            "wifi": "network", "wi-fi": "network", "network": "network", "réseau": "network",
            "avancé": "tools", "outils": "tools", "tools": "tools", "logs": "tools",
        }
        target = aliases.get(env_tab, self.current_page)
        self._show_page(target)

    # ------------------------------------------------------------------ styles
    def _style(self):
        p = self.pal
        st = ttk.Style(self)
        st.theme_use("clam")
        st.configure(".", background=p["BG"], foreground=p["FG"], fieldbackground=p["CARD2"],
                     bordercolor=p["BORDER"], lightcolor=p["CARD"], darkcolor=p["CARD"], font=("Segoe UI", 10))
        st.configure("TFrame", background=p["BG"])
        st.configure("Card.TFrame", background=p["CARD"])
        st.configure("Card2.TFrame", background=p["CARD2"])
        st.configure("Hero.TFrame", background=p["HERO"])
        st.configure("Bar.TFrame", background=p["SIDEBAR"])
        st.configure("TLabel", background=p["BG"], foreground=p["FG"], font=("Segoe UI", 10))
        st.configure("Card.TLabel", background=p["CARD"], foreground=p["FG"], font=("Segoe UI", 10))
        st.configure("CardBold.TLabel", background=p["CARD"], foreground=p["FG"], font=("Segoe UI Semibold", 10))
        st.configure("Muted.TLabel", background=p["CARD"], foreground=p["MUTED"], font=("Segoe UI", 9))
        st.configure("BgMuted.TLabel", background=p["BG"], foreground=p["MUTED"], font=("Segoe UI", 9))
        st.configure("BarMuted.TLabel", background=p["SIDEBAR"], foreground=p["MUTED"], font=("Segoe UI", 9))
        st.configure("H.TLabel", background=p["CARD"], foreground=p["ACCENT"], font=("Segoe UI Semibold", 11))
        st.configure("PageTitle.TLabel", background=p["BG"], foreground=p["FG"], font=("Segoe UI Semibold", 15))
        st.configure("HeroTitle.TLabel", background=p["HERO"], foreground="#ffffff", font=("Segoe UI Semibold", 19))
        st.configure("HeroSub.TLabel", background=p["HERO"], foreground="#cbd7f5", font=("Segoe UI", 9))
        st.configure("TCheckbutton", background=p["CARD"], foreground=p["FG"], font=("Segoe UI", 10))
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
        st.configure("TButton", background=p["ACCENT2"], foreground="#ffffff", font=("Segoe UI Semibold", 9),
                     padding=(12, 6), borderwidth=0)
        st.map("TButton", background=[("active", p["ACCENT2_HOV"]), ("disabled", p["CARD2"])],
               foreground=[("disabled", p["MUTED"])])
        st.configure("Sub.TButton", background=p["CARD2"], foreground=p["FG"], font=("Segoe UI", 9),
                     padding=(10, 6), borderwidth=1)
        st.map("Sub.TButton", background=[("active", p["SIDEBAR_HOV"]), ("disabled", p["CARD2"])],
               foreground=[("disabled", p["MUTED"])])
        st.configure("Play.TButton", background=p["ACCENT"], foreground="#12151f",
                     font=("Segoe UI Semibold", 13), padding=(30, 10), borderwidth=0)
        st.map("Play.TButton", background=[("active", p["ACCENT_HOV"]), ("disabled", p["CARD2"])],
               foreground=[("disabled", p["MUTED"])])
        st.configure("TEntry", fieldbackground=p["CARD2"], foreground=p["FG"], insertcolor=p["FG"],
                     bordercolor=p["BORDER"], padding=5)
        st.configure("Horizontal.TScale", background=p["CARD"], troughcolor=p["CARD2"])
        st.configure("TProgressbar", background=p["ACCENT"], troughcolor=p["CARD2"], thickness=6)
        st.configure("Treeview", background=p["CARD2"], fieldbackground=p["CARD2"], foreground=p["FG"],
                     rowheight=26, borderwidth=0, font=("Segoe UI", 9))
        st.configure("Treeview.Heading", background=p["SIDEBAR"], foreground=p["ACCENT"],
                     font=("Segoe UI Semibold", 9), relief="flat")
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
            ttk.Label(inner, text=title, style="H.TLabel").grid(row=0, column=0, columnspan=6, sticky="w", pady=(0, 8))
        inner.columnconfigure(1, weight=1)
        return inner

    def _combo(self, parent, row, col, label, choices, current, width=32, fallback=None):
        ttk.Label(parent, text=label, style="Card.TLabel").grid(row=row, column=col, sticky="w", pady=4, padx=(0, 10))
        var = tk.StringVar(value=_combo_label(choices, current, fallback))
        cb = ttk.Combobox(parent, textvariable=var, values=[n for n, _ in choices], state="readonly", width=width)
        cb.grid(row=row, column=col + 1, sticky="w", pady=4, padx=(0, 16))
        return var

    def _check(self, parent, row, text, value, col=0, span=6):
        var = tk.BooleanVar(value=bool(value))
        ttk.Checkbutton(parent, text=text, variable=var).grid(row=row, column=col, columnspan=span, sticky="w", pady=2)
        return var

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
        if isinstance(w, (tk.Text, ttk.Treeview)):
            return
        c.yview_scroll(int(-event.delta / 120), "units")

    # ------------------------------------------------------------------ construction principale
    def _build(self):
        p = self.pal
        self._nav_widgets = {}
        self._pages = {}
        self._page_canvases = {}

        # Conteneur principal : barre latérale + contenu droit
        root_row = tk.Frame(self, bg=p["BG"])
        root_row.pack(fill="both", expand=True)

        # --- Barre latérale gauche
        sidebar = tk.Frame(root_row, bg=p["SIDEBAR"], width=216)
        sidebar.pack(side="left", fill="y")
        sidebar.pack_propagate(False)
        tk.Frame(root_row, bg=p["BORDER"], width=1).pack(side="left", fill="y")

        # Marque en haut de la barre latérale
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
        tk.Label(btxt, text="PBR PC Port", bg=p["SIDEBAR"], fg=p["FG"], font=("Segoe UI Semibold", 12)).pack(anchor="w")
        tk.Label(btxt, text="v" + core.VERSION + " · OpenGL 3.3", bg=p["SIDEBAR"], fg=p["ACCENT"], font=("Segoe UI Semibold", 8)).pack(anchor="w")
        tk.Frame(sidebar, bg=p["BORDER"], height=1).pack(fill="x", padx=12, pady=(0, 8))

        # Boutons de navigation
        nav_box = tk.Frame(sidebar, bg=p["SIDEBAR"])
        nav_box.pack(fill="both", expand=True, padx=8)
        for key, tr_key, _sub in NAV_ITEMS:
            row = tk.Frame(nav_box, bg=p["SIDEBAR"], cursor="hand2")
            row.pack(fill="x", pady=2)
            bar = tk.Frame(row, bg=p["SIDEBAR"], width=4)
            bar.pack(side="left", fill="y")
            lbl = tk.Label(row, text="  " + self._tr(tr_key), bg=p["SIDEBAR"], fg=p["FG"],
                           font=("Segoe UI", 10), anchor="w", padx=6, pady=8)
            lbl.pack(side="left", fill="x", expand=True)
            for w in (row, bar, lbl):
                w.bind("<Button-1>", lambda e, k=key: self._show_page(k))
                w.bind("<Enter>", lambda e, k=key: self._nav_hover(k, True))
                w.bind("<Leave>", lambda e, k=key: self._nav_hover(k, False))
            self._nav_widgets[key] = (row, bar, lbl)

        # Bas de la barre latérale : thème + langue
        tk.Frame(sidebar, bg=p["BORDER"], height=1).pack(fill="x", padx=12, pady=6)
        sfoot = tk.Frame(sidebar, bg=p["SIDEBAR"], padx=10, pady=10)
        sfoot.pack(fill="x", side="bottom")
        ttk.Button(sfoot, text="Clair" if self.theme_name == "sombre" else "Sombre",
                   style="Sub.TButton", command=self._toggle_theme, width=8).pack(side="left", padx=(0, 6))
        ttk.Button(sfoot, text="EN" if self.ui_lang == "fr" else "FR",
                   style="Sub.TButton", command=self._toggle_lang, width=6).pack(side="left")

        # --- Colonne principale droite
        right = tk.Frame(root_row, bg=p["BG"])
        right.pack(side="left", fill="both", expand=True)

        # En-tête de section
        hdr = tk.Frame(right, bg=p["BG"], padx=20, pady=12)
        hdr.pack(fill="x")
        hl = tk.Frame(hdr, bg=p["BG"])
        hl.pack(side="left", fill="x", expand=True)
        self.lbl_page_title = ttk.Label(hl, text="", style="PageTitle.TLabel")
        self.lbl_page_title.pack(anchor="w")
        self.lbl_page_sub = ttk.Label(hl, text="", style="BgMuted.TLabel")
        self.lbl_page_sub.pack(anchor="w")
        hr = tk.Frame(hdr, bg=p["BG"])
        hr.pack(side="right")
        self.lbl_pill = tk.Label(hr, text="…", bg=p["CARD2"], fg=p["ACCENT"],
                                 font=("Segoe UI Semibold", 9), padx=12, pady=5)
        self.lbl_pill.pack(side="right")

        tk.Frame(right, bg=p["BORDER"], height=1).pack(fill="x")

        # Barre d'action inférieure persistante
        tk.Frame(right, bg=p["BORDER"], height=1).pack(side="bottom", fill="x")
        bottom = tk.Frame(right, bg=p["SIDEBAR"], padx=18, pady=10)
        bottom.pack(side="bottom", fill="x")
        self.btn = ttk.Button(bottom, text=self._tr("play"), style="Play.TButton", command=self._play)
        self.btn.pack(side="right")
        ttk.Button(bottom, text=self._tr("open_log"), style="Sub.TButton", command=self._open_log).pack(side="left")
        ttk.Button(bottom, text=self._tr("open_dir"), style="Sub.TButton", command=lambda: os.startfile(core.ROOT)).pack(side="left", padx=6)
        ttk.Button(bottom, text=self._tr("open_shots"), style="Sub.TButton", command=self._open_shots).pack(side="left")
        self.lbl_run = ttk.Label(bottom, text="", style="BarMuted.TLabel")
        self.lbl_run.pack(side="left", padx=12)
        self.prog = ttk.Progressbar(bottom, mode="indeterminate", length=130)

        # Zone des pages empilées
        self.page_stack = ttk.Frame(right, style="TFrame", padding=(18, 12, 10, 6))
        self.page_stack.pack(fill="both", expand=True)
        self.bind_all("<MouseWheel>", self._on_mousewheel)

        # Construire toutes les pages
        self._build_home()
        self._build_graphics()
        self._build_image()
        self._build_audio()
        self._build_pads()
        self._build_mods()
        self._build_saves()
        self._build_network()
        self._build_tools()

    # ------------------------------------------------------------------ 1. Accueil
    def _build_home(self):
        t = self._make_scroll_page("home")
        p = self.pal

        # Bannière Hero
        hero_wrap = tk.Frame(t, bg=p["HERO"], highlightbackground=p["ACCENT2"], highlightthickness=1)
        hero_wrap.pack(fill="x", pady=(0, 12))
        hero = ttk.Frame(hero_wrap, style="Hero.TFrame", padding=(18, 14))
        hero.pack(fill="x")
        if self._icon_hero:
            tk.Label(hero, image=self._icon_hero, bg=p["HERO"], bd=0).pack(side="left", padx=(0, 16))
        ht = ttk.Frame(hero, style="Hero.TFrame")
        ht.pack(side="left", fill="x", expand=True)
        ttk.Label(ht, text="Pokémon Battle Revolution", style="HeroTitle.TLabel").pack(anchor="w")
        ttk.Label(ht, text=self._tr("hero_sub"), style="HeroSub.TLabel", wraplength=560, justify="left").pack(anchor="w", pady=(2, 8))
        # Pilules d'état rapide
        pills = tk.Frame(ht, bg=p["HERO"])
        pills.pack(anchor="w")
        self.hero_badges = {}
        for k in ("disc", "exe", "mods", "save"):
            lbl = tk.Label(pills, text="…", bg="#0d1936", fg="#cbd7f5", font=("Segoe UI Semibold", 8), padx=8, pady=3)
            lbl.pack(side="left", padx=(0, 6))
            self.hero_badges[k] = lbl

        # Préréglages rapides (4 cartes cliquables)
        pc = self._card(t, self._tr("presets_title"))
        prow = tk.Frame(pc, bg=p["CARD"])
        prow.grid(row=1, column=0, columnspan=6, sticky="ew")
        for idx, (pkey, tk_t, tk_d) in enumerate((
            ("low", "p_low_t", "p_low_d"),
            ("balanced", "p_bal_t", "p_bal_d"),
            ("quality", "p_qual_t", "p_qual_d"),
            ("ultra", "p_ult_t", "p_ult_d"),
        )):
            prow.columnconfigure(idx, weight=1, uniform="pre")
            box = tk.Frame(prow, bg=p["CARD2"], highlightbackground=p["BORDER"], highlightthickness=1,
                           padx=10, pady=8, cursor="hand2")
            box.grid(row=0, column=idx, sticky="nsew", padx=(0 if idx == 0 else 6, 0))
            l1 = tk.Label(box, text=self._tr(tk_t), bg=p["CARD2"], fg=p["ACCENT"], font=("Segoe UI Semibold", 10), anchor="w")
            l1.pack(fill="x")
            l2 = tk.Label(box, text=self._tr(tk_d), bg=p["CARD2"], fg=p["MUTED"], font=("Segoe UI", 8), anchor="w", justify="left")
            l2.pack(fill="x", pady=(3, 0))
            for w in (box, l1, l2):
                w.bind("<Button-1>", lambda e, k=pkey: self._apply_preset(k))
                w.bind("<Enter>", lambda e, b=box: b.configure(highlightbackground=p["ACCENT"]))
                w.bind("<Leave>", lambda e, b=box: b.configure(highlightbackground=p["BORDER"]))

        # Carte Disque & Préparation
        g = self._card(t, self._tr("disc_title"))
        ttk.Label(g, text="Image / Dossier", style="Card.TLabel").grid(row=1, column=0, sticky="w", padx=(0, 8))
        self.var_img = tk.StringVar(value=self.cfg.get("image", ""))
        ttk.Entry(g, textvariable=self.var_img).grid(row=1, column=1, sticky="ew", padx=(0, 8))
        ttk.Button(g, text="Image…", command=self._pick_image).grid(row=1, column=2, padx=(0, 4))
        ttk.Button(g, text="Dossier…", style="Sub.TButton", command=self._pick_folder).grid(row=1, column=3)
        ttk.Label(g, text=self._tr("disc_hint"), style="Muted.TLabel", wraplength=740, justify="left").grid(
            row=2, column=0, columnspan=4, sticky="w", pady=(6, 8))

        self.lbl_status = {}
        for i, n in enumerate(["Disque extrait", "symbols.txt", "Code C généré", "Exécutable"]):
            lbl = ttk.Label(g, text=n, style="Card.TLabel", wraplength=720, justify="left")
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

        # Journal de session intégré
        lc = self._card(t, "Journal de préparation et d'activité")
        self.txt = tk.Text(lc, height=7, bg=p["CARD2"], fg=p["FG"], insertbackground=p["FG"],
                           relief="flat", font=("Consolas", 9), wrap="word", bd=0, padx=10, pady=8)
        self.txt.grid(row=1, column=0, columnspan=4, sticky="ew")
        if self._session_lines:
            self.txt.insert("end", "\n".join(self._session_lines) + "\n")
        self.txt.configure(state="disabled")

    # ------------------------------------------------------------------ 2. Graphismes & FPS
    def _build_graphics(self):
        t = self._make_scroll_page("graphics")

        a = self._card(t, "Rendu 3D, MSAA matériel & Upscaling")
        self.var_scale = self._combo(a, 1, 0, "Résolution interne", SCALES, self.st.get("scale", 1))
        self.var_msaa = self._combo(a, 2, 0, "Antialiasage matériel (MSAA)", MSAAS, self.st.get("msaa", 0))
        self.var_up = self._combo(a, 3, 0, "Upscaler GPU", UPSCALE, self.st.get("upscale", 0))
        self.var_sharp = self._combo(a, 4, 0, "Netteté (FSR / NIS / CAS / TSR)", SHARP, self.st.get("sharp", 2))
        self.var_aa = self._combo(a, 5, 0, "Post-antialiasage", AAS, self.st.get("aa", 0))
        self.var_aniso = self._combo(a, 6, 0, "Filtrage anisotrope", ANISO, self.st.get("aniso", 0))
        self.var_ssao = self._combo(a, 7, 0, "Occlusion ambiante (SSAO)", SSAOS, self.st.get("ssao", 0))
        ttk.Label(a, text="FSR 1, NIS, CAS, Snapdragon GSR v1, TSR (temporel), SMAA, SSAO et MSAA matériel fonctionnent sur tous les GPU "
                          "OpenGL 3.3 (NVIDIA, AMD, Intel). NVIDIA DLSS nécessite D3D11/D3D12/Vulkan et n'est pas disponible sous OpenGL.",
                  style="Muted.TLabel", wraplength=740, justify="left").grid(row=8, column=0, columnspan=4, sticky="w", pady=(6, 0))

        f = self._card(t, "Cadence > 60 FPS & Fluidité (Flux optique GPU)")
        self.var_fpscap = self._combo(f, 1, 0, "Cadence d'affichage cible", FPSCAPS, self.st.get("fpscap", 60))
        self.var_framegen = self._combo(f, 2, 0, "Génération d'images > 60 FPS", FRAMEGENS, self.st.get("framegen", 0))
        self.var_fps = self._combo(f, 3, 0, "Affichage performances (F3)", HUDS, self.st.get("fps", 0))
        self.var_vsync = self._check(f, 4, "Synchronisation verticale V-Sync (supprime le déchirement d'écran)", self.st.get("vsync", 0))
        self.var_lim = self._check(f, 5, "Cadencer la logique Wii à 60 Hz exacts (recommandé : garde la vitesse du jeu et du son intacte)", self.st.get("limit60", 1))
        ttk.Label(f, text="Avec une cible > 60 FPS et le Flux optique GPU activé, des images intermédiaires fluides sont générées entre les "
                          "images Wii 60 Hz sans accélérer le combat ni l'audio. En jeu : F2 = avance rapide 2×, F3 = HUD télémétrie, F12 = capture PNG.",
                  style="Muted.TLabel", wraplength=740, justify="left").grid(row=6, column=0, columnspan=4, sticky="w", pady=(6, 0))

        d = self._card(t, "Fenêtre & Format d'écran")
        self.var_win = self._combo(d, 1, 0, "Taille de la fenêtre", WINDOWS, tuple(self.cfg["window"]), width=26, fallback=WINDOWS[-1][0])
        cbox = ttk.Frame(d, style="Card.TFrame")
        cbox.grid(row=1, column=2, columnspan=3, sticky="w")
        ttk.Label(cbox, text="Perso :", style="Muted.TLabel").pack(side="left", padx=(0, 4))
        self.var_ww = tk.StringVar(value=str(self.cfg["window"][0]))
        self.var_wh = tk.StringVar(value=str(self.cfg["window"][1]))
        ttk.Entry(cbox, textvariable=self.var_ww, width=6).pack(side="left")
        ttk.Label(cbox, text="×", style="Card.TLabel").pack(side="left", padx=3)
        ttk.Entry(cbox, textvariable=self.var_wh, width=6).pack(side="left")
        self.var_aspect = self._combo(d, 2, 0, "Format d'affichage", ASPECTS, self.st.get("aspect", 0), width=36)
        self.var_full = self._check(d, 3, "Plein écran au lancement (F11 ou Alt+Entrée en jeu)", self.st.get("fullscreen", 0))
        self.var_wide = self._check(d, 4, "Écran large 16:9 natif Wii (pris en compte au lancement)", self.st.get("widescreen", 0))

    # ------------------------------------------------------------------ 3. Image & Couleurs
    def _build_image(self):
        t = self._make_scroll_page("image")
        c = self._card(t, "Étalonnage couleur (100 % = image d'origine)")
        self.img_vars, self.img_lbls = {}, {}
        sliders = (
            ("bright", "Luminosité", 50, 150),
            ("contrast", "Contraste", 50, 150),
            ("satur", "Saturation", 0, 200),
            ("vibrance", "Vibrance intelligente", 0, 200),
            ("gamma", "Gamma", 50, 200),
        )
        for row, (key, label, lo, hi) in enumerate(sliders, start=1):
            ttk.Label(c, text=label, style="Card.TLabel").grid(row=row, column=0, sticky="w", pady=5, padx=(0, 12))
            var = tk.IntVar(value=int(self.st.get(key, 100)))
            lbl = ttk.Label(c, text="%d %%" % var.get(), style="CardBold.TLabel", width=6)
            ttk.Scale(c, from_=lo, to=hi, variable=var, orient="horizontal", length=340,
                      command=lambda v, l=lbl, x=var: (x.set(int(float(v))), l.configure(text="%d %%" % int(float(v))))).grid(row=row, column=1, sticky="w", padx=8)
            lbl.grid(row=row, column=2, sticky="w")
            self.img_vars[key] = var
            self.img_lbls[key] = lbl

        e = self._card(t, "Tone Mapping HDR & Filtres d'image")
        self.var_tonemap = self._combo(e, 1, 0, "Tone Mapping", TONEMAPS, self.st.get("tonemap", 0), width=34)
        self.var_crt = self._combo(e, 2, 0, "Filtre rétro CRT", CRTS, self.st.get("crt", 0), width=34)
        self.var_pixf = self._check(e, 3, "Mise à l'échelle nette (pixels du rendu visibles, sans lissage)", self.st.get("pixfilter", 0))
        ttk.Button(e, text="Rétablir l'image d'origine", style="Sub.TButton", command=self._reset_image).grid(row=4, column=0, sticky="w", pady=(10, 0))

    def _reset_image(self):
        for k, v in self.img_vars.items():
            v.set(100)
            self.img_lbls[k].configure(text="100 %")
        self.var_tonemap.set(TONEMAPS[0][0])
        self.var_crt.set(CRTS[0][0])
        self.var_pixf.set(False)

    # ------------------------------------------------------------------ 4. Son & Console Wii
    def _build_audio(self):
        t = self._make_scroll_page("audio")
        s = self._card(t, "Audio")
        ttk.Label(s, text="Volume principal", style="Card.TLabel").grid(row=1, column=0, sticky="w", padx=(0, 12))
        self.var_vol = tk.IntVar(value=int(self.st.get("volume", 100)))
        self.lbl_vol = ttk.Label(s, text="%d %%" % self.var_vol.get(), style="CardBold.TLabel", width=6)
        ttk.Scale(s, from_=0, to=100, variable=self.var_vol, orient="horizontal", length=340,
                  command=lambda v: (self.var_vol.set(int(float(v))), self.lbl_vol.configure(text="%d %%" % int(float(v))))).grid(row=1, column=1, sticky="w", padx=8)
        self.lbl_vol.grid(row=1, column=2, sticky="w")
        self.var_mute = self._check(s, 2, "Couper le son (muet)", self.st.get("mute", 0))
        self.var_rev = self._check(s, 3, "Réverbération audio Wii (désactiver pour économiser du CPU)", self.st.get("reverb", 1))
        self.var_snd = self._combo(s, 4, 0, "Sortie audio de la console", SOUNDS, self.st.get("soundmode", 1), width=22)

        w = self._card(t, "Console Wii & Retour haptique")
        self.var_lang = self._combo(w, 1, 0, "Langue de la console", LANGS, self.st.get("language", 3), width=24)
        ttk.Label(w, text="Date et heure", style="Card.TLabel").grid(row=2, column=0, sticky="w", pady=4)
        cbox = ttk.Frame(w, style="Card.TFrame")
        cbox.grid(row=2, column=1, columnspan=3, sticky="w", pady=4)
        self.var_clock = tk.StringVar(value=format_clock(self.st.get("clock", 0)))
        ttk.Entry(cbox, textvariable=self.var_clock, width=22).pack(side="left", padx=(0, 8))
        ttk.Button(cbox, text="Horloge du PC", style="Sub.TButton", command=lambda: self.var_clock.set("")).pack(side="left")
        self.var_rumble = self._check(w, 3, "Vibrations de la manette (XInput Rumble / WPADControlMotor)", self.st.get("rumble", 1))
        self.var_oscur = self._check(w, 4, "Afficher le curseur Windows au-dessus du jeu", self.st.get("oscursor", 0))
        ttk.Label(w, text="Format date : JJ/MM/AAAA HH:MM (vide = horloge du PC). Une sauvegarde n'est acceptée que dans sa langue de création.",
                  style="Muted.TLabel", wraplength=740, justify="left").grid(row=5, column=0, columnspan=4, sticky="w", pady=(6, 0))

        ctrl = self._card(t, "Commandes & Raccourcis en jeu")
        ttk.Label(ctrl, text=CONTROLS_TEXT, style="Card.TLabel", wraplength=740, justify="left").grid(row=1, column=0, columnspan=4, sticky="w")

    # ------------------------------------------------------------------ 5. Manettes
    def _build_pads(self):
        t = self._make_scroll_page("pads")
        m = self._card(t, "Configuration des manettes 1 à 4 (pbr-padmap.cfg)")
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

        ttk.Label(m, text="Chaque action peut être associée à un bouton, une croix POV, un axe de stick ou une gâchette. "
                          "Le stick droit reste le pointeur de la Wiimote. Les vibrations utilisent XInput (réglable dans Son & Wii).",
                  style="Muted.TLabel", wraplength=740, justify="left").grid(row=3, column=0, columnspan=4, sticky="w", pady=(10, 0))
        self._pad_show()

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
        self.mod_tree.column("name", width=360)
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
        self.lbl_save = ttk.Label(v, text="", style="Card.TLabel", wraplength=740, justify="left")
        self.lbl_save.grid(row=1, column=0, columnspan=4, sticky="w")
        bar = ttk.Frame(v, style="Card.TFrame")
        bar.grid(row=2, column=0, columnspan=4, sticky="w", pady=(10, 4))
        ttk.Button(bar, text="Copier ma sauvegarde", command=self._save_backup).pack(side="left")
        ttk.Button(bar, text="Restaurer une copie…", style="Sub.TButton", command=self._save_restore).pack(side="left", padx=6)
        ttk.Button(bar, text="Importer depuis Dolphin…", style="Sub.TButton", command=self._save_import).pack(side="left", padx=6)
        ttk.Button(bar, text="Ouvrir NAND", style="Sub.TButton", command=self._open_saves).pack(side="left")
        ttk.Label(v, text="Une sauvegarde automatique datée est créée avant chaque restauration ou importation (build/recomp/save-backups).",
                  style="Muted.TLabel", wraplength=740, justify="left").grid(row=3, column=0, columnspan=4, sticky="w", pady=(6, 0))

        ds = self._card(t, "Importation Nintendo DS Génération 4 (Diamant / Perle / Platine / HeartGold / SoulSilver)")
        ttk.Label(ds, text="Fichier .sav / .dsv", style="Card.TLabel").grid(row=1, column=0, sticky="w", padx=(0, 8))
        self.var_dssave = tk.StringVar(value=self.cfg.get("ds_save", ""))
        ttk.Entry(ds, textvariable=self.var_dssave).grid(row=1, column=1, sticky="ew", padx=(0, 6))
        ttk.Button(ds, text="Parcourir…", command=self._pick_ds_save).grid(row=1, column=2, padx=(0, 4))
        ttk.Button(ds, text="Retirer", style="Sub.TButton", command=self._clear_ds_save).grid(row=1, column=3)

        self.lbl_ds_inspect = tk.Label(ds, text="", bg=self.pal["CARD2"], fg=self.pal["FG"],
                                       font=("Segoe UI Semibold", 9), anchor="w", justify="left", padx=12, pady=8, wraplength=720)
        self.lbl_ds_inspect.grid(row=2, column=0, columnspan=4, sticky="ew", pady=(10, 6))

        ttk.Label(ds, text="Choisissez votre sauvegarde DS 512 Ko, lancez le jeu puis ouvrez Stockage → Copier les Pokémon : "
                           "le jeu importe directement votre dresseur, votre équipe (jusqu'à 6) et vos 18 boîtes PC avec ses propres convertisseurs.",
                  style="Muted.TLabel", wraplength=740, justify="left").grid(row=3, column=0, columnspan=4, sticky="w")

    # ------------------------------------------------------------------ 8. Wi-Fi LAN
    def _build_network(self):
        t = self._make_scroll_page("network")
        nw = self._card(t, "Multijoueur PC-à-PC en UDP (remplace Nintendo WFC fermé)")
        self.var_net = self._check(nw, 1, "Activer le Wi-Fi PC-à-PC (UDP)", self.cfg.get("net_enable", False))

        ip = core.local_lan_ip()
        ipbar = tk.Frame(nw, bg=self.pal["CARD2"], padx=12, pady=8)
        ipbar.grid(row=2, column=0, columnspan=4, sticky="ew", pady=(8, 8))
        tk.Label(ipbar, text="Votre adresse IP locale (LAN) :  " + ip, bg=self.pal["CARD2"],
                 fg=self.pal["ACCENT"], font=("Segoe UI Semibold", 10)).pack(side="left")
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
        ttk.Button(pbar, text="2e fenêtre locale (27901 → 127.0.0.1:27900)", style="Sub.TButton",
                   command=lambda: self._net_preset(True, 27901, "127.0.0.1:27900")).pack(side="left", padx=6)
        ttk.Button(pbar, text="Désactiver", style="Sub.TButton", command=lambda: self._net_preset(False, 27900, "")).pack(side="left")

        ttk.Label(nw, text="Laissez « Pair distant » vide pour la découverte automatique sur le réseau local (LAN). "
                           "Pour jouer par Internet ou VPN (Tailscale, ZeroTier, Hamachi), indiquez l'adresse IP:PORT de votre ami "
                           "(keepalive 1,5 s et déconnexion propre après 12 s).",
                  style="Muted.TLabel", wraplength=740, justify="left").grid(row=6, column=0, columnspan=4, sticky="w", pady=(8, 0))

    # ------------------------------------------------------------------ 9. Outils & Journaux
    def _build_tools(self):
        t = self._make_scroll_page("tools")
        p = self._card(t, "Système, Performances & Apparence")
        self.var_thr = self._check(p, 1, "Fil de rendu GX dédié (recommandé sur processeur multicœur)", self.cfg.get("gx_thread", True))
        self.var_prio = self._check(p, 2, "Priorité haute pour le jeu (moins de micro-saccades)", self.st.get("priority", 0))
        self.var_bgp = self._check(p, 3, "Mettre en pause quand la fenêtre du jeu est en arrière-plan", self.st.get("bgpause", 0))
        self.var_min = self._check(p, 4, "Réduire le lanceur pendant la partie", self.cfg.get("minimize", True))
        bar = ttk.Frame(p, style="Card.TFrame")
        bar.grid(row=5, column=0, columnspan=4, sticky="w", pady=(10, 0))
        ttk.Button(bar, text="Mesurer les i/s (15 s)", command=self._benchmark).pack(side="left")
        ttk.Button(bar, text="Vider le cache shaders", style="Sub.TButton", command=self._clear_shaders).pack(side="left", padx=6)
        ttk.Button(bar, text="Réglages par défaut", style="Sub.TButton", command=self._defaults).pack(side="left", padx=6)
        ttk.Button(bar, text="Voir la commande", style="Sub.TButton", command=self._show_cmd).pack(side="left")

        o = self._card(t, "Outils avancés & Arguments CLI (facultatif)")
        ttk.Label(o, text="DolphinTool.exe", style="Card.TLabel").grid(row=1, column=0, sticky="w", pady=3, padx=(0, 8))
        self.var_dol = tk.StringVar(value=self.cfg.get("dolphin_tool", ""))
        ttk.Entry(o, textvariable=self.var_dol).grid(row=1, column=1, sticky="ew", padx=(0, 6))
        ttk.Button(o, text="Parcourir…", style="Sub.TButton",
                   command=lambda: self._pick_file(self.var_dol, "DolphinTool.exe", [("DolphinTool", "DolphinTool.exe")])).grid(row=1, column=2)

        ttk.Label(o, text="gcc.exe (MinGW)", style="Card.TLabel").grid(row=2, column=0, sticky="w", pady=3, padx=(0, 8))
        self.var_gcc = tk.StringVar(value=self.cfg.get("gcc", ""))
        ttk.Entry(o, textvariable=self.var_gcc).grid(row=2, column=1, sticky="ew", padx=(0, 6))
        ttk.Button(o, text="Parcourir…", style="Sub.TButton",
                   command=lambda: self._pick_file(self.var_gcc, "gcc.exe", [("gcc", "gcc.exe")])).grid(row=2, column=2, padx=(0, 4))
        ttk.Button(o, text="Installer…", style="Sub.TButton", command=self._install_gcc).grid(row=2, column=3)

        ttk.Label(o, text="Arguments CLI", style="Card.TLabel").grid(row=3, column=0, sticky="w", pady=3, padx=(0, 8))
        self.var_extra = tk.StringVar(value=self.cfg.get("extra_args", ""))
        ttk.Entry(o, textvariable=self.var_extra).grid(row=3, column=1, columnspan=2, sticky="ew", padx=(0, 6))
        self.lbl_tools = ttk.Label(o, text="", style="Muted.TLabel", wraplength=740, justify="left")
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
        self.txt_logview = tk.Text(lv, height=9, bg=self.pal["CARD2"], fg=self.pal["FG"], relief="flat",
                                   font=("Consolas", 9), wrap="word", bd=0, padx=10, pady=8)
        self.txt_logview.grid(row=2, column=0, columnspan=4, sticky="ew")
        self.txt_logview.configure(state="disabled")

        ab = self._card(t, "À propos — Portage PC v" + core.VERSION)
        ttk.Label(ab, text=(
            "Recompilation statique de main.dol (Wii RPBP01) + runtime natif OpenGL 3.3, sans émulateur.\n"
            "Aucun contenu du jeu n'est distribué : tout est extrait et compilé localement à partir de VOTRE disque.\n"
            "Dépôt public : github.com/wk0t/pbr-pc-port · Runtime CPython embarqué (runtime\\PYTHON-LICENSE.txt)."
        ), style="Card.TLabel", wraplength=740, justify="left").grid(row=1, column=0, columnspan=4, sticky="w")

    # ------------------------------------------------------------------ navigation
    def _nav_hover(self, key, enter):
        if key == self.current_page:
            return
        row, bar, lbl = self._nav_widgets[key]
        bg = self.pal["SIDEBAR_HOV"] if enter else self.pal["SIDEBAR"]
        row.configure(bg=bg)
        bar.configure(bg=bg)
        lbl.configure(bg=bg)

    def _show_page(self, key):
        if key not in self._pages:
            key = "home"
        self.current_page = key
        p = self.pal
        for k, holder in self._pages.items():
            holder.pack_forget()
            row, bar, lbl = self._nav_widgets[k]
            if k == key:
                row.configure(bg=p["SIDEBAR_ACT"])
                bar.configure(bg=p["ACCENT"])
                lbl.configure(bg=p["SIDEBAR_ACT"], fg=p["ACCENT"], font=("Segoe UI Semibold", 10))
            else:
                row.configure(bg=p["SIDEBAR"])
                bar.configure(bg=p["SIDEBAR"])
                lbl.configure(bg=p["SIDEBAR"], fg=p["FG"], font=("Segoe UI", 10))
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
        elif key == "tools":
            self._load_log_view()

    # ------------------------------------------------------------------ préréglages & thème
    def _apply_preset(self, key):
        pre = core.GRAPHICS_PRESETS.get(key)
        if not pre:
            return
        self.var_scale.set(_combo_label(SCALES, pre["scale"]))
        self.var_msaa.set(_combo_label(MSAAS, pre["msaa"]))
        self.var_aniso.set(_combo_label(ANISO, pre["aniso"]))
        self.var_up.set(_combo_label(UPSCALE, pre["upscale"]))
        self.var_sharp.set(_combo_label(SHARP, pre["sharp"]))
        self.var_aa.set(_combo_label(AAS, pre["aa"]))
        self.var_ssao.set(_combo_label(SSAOS, pre["ssao"]))
        self.var_fpscap.set(_combo_label(FPSCAPS, pre["fpscap"]))
        self.var_framegen.set(_combo_label(FRAMEGENS, pre["framegen"]))
        self.var_tonemap.set(_combo_label(TONEMAPS, pre["tonemap"]))
        self.var_crt.set(_combo_label(CRTS, pre["crt"]))
        self.var_rev.set(bool(pre["reverb"]))
        self.var_vsync.set(bool(pre["vsync"]))
        self._collect()
        core.save_settings(self.st)
        self._logline("Préréglage graphique « %s » appliqué et enregistré." % key)

    def _rebuild_ui(self):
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
        os.startfile(d)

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
        os.startfile(core.PADMAP)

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
                self.var_ww.set("1280")
                self.var_wh.set("960")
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
            upscale=dict(UPSCALE)[self.var_up.get()],
            sharp=dict(SHARP)[self.var_sharp.get()],
            aa=dict(AAS)[self.var_aa.get()],
            ssao=dict(SSAOS)[self.var_ssao.get()],
            fpscap=dict(FPSCAPS)[self.var_fpscap.get()],
            framegen=dict(FRAMEGENS)[self.var_framegen.get()],
            fps=dict(HUDS)[self.var_fps.get()],
            tonemap=dict(TONEMAPS)[self.var_tonemap.get()],
            crt=dict(CRTS)[self.var_crt.get()],
            fullscreen=int(self.var_full.get()),
            limit60=int(self.var_lim.get()),
            volume=int(self.var_vol.get()),
            mute=int(self.var_mute.get()),
            reverb=int(self.var_rev.get()),
            widescreen=int(self.var_wide.get()),
            language=dict(LANGS)[self.var_lang.get()],
            soundmode=dict(SOUNDS)[self.var_snd.get()],
            vsync=int(self.var_vsync.get()),
            aspect=dict(ASPECTS)[self.var_aspect.get()],
            oscursor=int(self.var_oscur.get()),
            priority=int(self.var_prio.get()),
            bgpause=int(self.var_bgp.get()),
            pixfilter=int(self.var_pixf.get()),
            rumble=int(self.var_rumble.get()),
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
            self.lbl_run.configure(text="Prêt — F1 menu · F2 2× · F3 HUD · F12 capture." if ready else "Choisissez votre disque puis cliquez sur « Préparer le jeu ».")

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
            os.startfile(d)
        else:
            messagebox.showinfo("Disque", "Le dossier extrait n'existe pas encore : lancez d'abord « Préparer le jeu ».")

    def _open_shots(self):
        d = os.path.join(core.ROOT, "screenshots")
        os.makedirs(d, exist_ok=True)
        os.startfile(d)

    def _open_saves(self):
        d = os.path.join(core.ROOT, "build", "recomp", "nand")
        os.makedirs(d, exist_ok=True)
        os.startfile(d)

    def _open_log(self):
        log = os.path.join(core.HERE, "pbr-recomp.log")
        if os.path.isfile(log):
            os.startfile(log)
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
        p = os.path.join(core.ROOT, "build", "recomp", "shader-cache.bin")
        try:
            os.remove(p)
            messagebox.showinfo("Cache shaders", "Cache supprimé : il sera reconstruit en jouant.")
        except OSError:
            messagebox.showinfo("Cache shaders", "Aucun cache à supprimer (ou jeu en cours).")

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
    ("Compilation de pbr_recomp.exe", 0.42, "Compiling the game (about 10 minutes)"),
    ("Compilation de pbr_recomp_v3.exe", 0.7, "Compiling the AVX2 version"),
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
