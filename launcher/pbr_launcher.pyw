"""Lanceur du portage natif de Pokémon Battle Revolution (PC, Windows).

Aucun contenu du jeu n'est fourni ni téléchargé : le lanceur prend VOTRE image de disque (ISO, RVZ, WBFS... ou dossier déjà extrait),
l'extrait, génère puis compile le jeu sur votre machine, et le lance. Les réglages (résolution, filtrage, son...) sont enregistrés dans
pbr-settings.cfg, partagé avec le menu en jeu (F1).

  python launcher/pbr_launcher.pyw                     interface graphique
  python launcher/pbr_launcher.pyw --status            état des prérequis
  python launcher/pbr_launcher.pyw --prepare IMAGE     extraction + génération + compilation (sans interface)
  python launcher/pbr_launcher.pyw --play              lance le jeu
  python launcher/pbr_launcher.pyw --print-cmd         affiche la ligne de commande de lancement
"""
import os
import re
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

WINDOWS = [("1024 x 768", (1024, 768)), ("1280 x 960", (1280, 960)), ("1600 x 1200", (1600, 1200)), ("1920 x 1440", (1920, 1440)), ("Personnalisée…", None)]
SCALES = [("1x — natif (640x528)", 1), ("2x — HD", 2), ("3x — 1440p", 3), ("4x — 1920p (QHD+)", 4), ("5x — ~4K", 5), ("6x — 4K+ (très lourd)", 6), ("8x — extrême", 8)]
UPSCALE = [("Bilinéaire (d'origine)", 0), ("AMD FSR 1 (EASU + RCAS)", 1), ("NVIDIA Image Scaling (NIS)", 2)]
SHARP = [("Maximale", 0), ("Forte", 1), ("Moyenne", 2), ("Faible", 3), ("Minimale", 4)]
AAS = [("Désactivé", 0), ("FXAA activé", 1), ("FXAA fort", 2)]
ANISO = [("Désactivé (rendu d'origine)", 0), ("2x", 2), ("4x", 4), ("8x", 8), ("16x", 16)]
LANGS = [("Anglais", 1), ("Allemand", 2), ("Français", 3), ("Espagnol", 4), ("Italien", 5), ("Néerlandais", 6)]
SOUNDS = [("Mono", 0), ("Stéréo", 1), ("Surround", 2)]


def parse_clock(txt):
    """« JJ/MM/AAAA HH:MM » (ou vide = horloge du PC) -> AAAAMMJJHHMM ; ValueError si invalide."""
    txt = txt.strip()
    if not txt:
        return 0
    import datetime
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

THEMES = {
    "sombre": dict(BG="#0f1117", PANEL="#191c25", PANEL2="#222634", FG="#e8eaf0", MUTED="#8b90a0", ACCENT="#ffcb05", ACCENT2="#3b5ba7"),
    "clair":  dict(BG="#eef1f7", PANEL="#ffffff", PANEL2="#dfe6f2", FG="#1c2333", MUTED="#5a6478", ACCENT="#f0b400", ACCENT2="#3b5ba7"),
}
ASPECTS = [("Format conservé (4:3 ou 16:9, bandes noires)", 0), ("Étiré à la fenêtre", 1), ("Pixels entiers (net, multiples exacts)", 2)]
CONTROLS = (
    "Souris : pointeur de la Wiimote (curseur Poké Ball) ; clic gauche = A ; clic droit ou clic molette = B ; molette = haut / bas.\n"
    "Clavier : Entrée ou Espace = A ; Retour arrière ou X = B ; flèches ou ZQSD = croix ; 1 / 2 ; + / - (ou P / M) ; Échap ou Tab = HOME.\n"
    "Manettes 1 à 4 = joueurs 1 à 4 : toute manette reconnue par Windows (XInput Xbox, ou DirectInput : PS, Switch Pro, etc.).\n"
    "Stick droit = pointeur de la Wiimote. Mapping des boutons personnalisable : onglet Manettes (pbr-padmap.cfg).\n"
    "F1 (ou Back + Start) : menu des réglages en jeu, appliqués immédiatement. F11 ou Alt+Entrée : plein écran.\n"
    "Les captures du menu (« Capture d'écran ») sont enregistrées dans le dossier du jeu (capture-0001.bmp...).")


def _asset(name):
    p = os.path.join(core.HERE, "assets", name)
    return p if os.path.isfile(p) else ""


class App(tk.Tk if tk else object):
    def __init__(self):
        super().__init__()
        self.cfg = core.load_config()
        self.pal = dict(THEMES.get(self.cfg.get("theme", "sombre"), THEMES["sombre"]))
        self.st = core.load_settings()
        self.proc = None
        self.busy = False
        self.cancel = False
        self.title("Pokémon Battle Revolution — Portage PC")
        self.configure(bg=self.pal["BG"])
        if _asset("pbr.ico"):
            try:
                self.iconbitmap(default=_asset("pbr.ico"))
            except tk.TclError:
                pass
        # Fenêtre entière dans la zone de travail (hors barre des tâches), centrée : le bouton JOUER était à moitié caché en 1080p.
        wx, wy, ww, wh = 0, 0, self.winfo_screenwidth(), self.winfo_screenheight() - 48
        try:
            import ctypes
            from ctypes import wintypes
            r = wintypes.RECT()
            if ctypes.windll.user32.SystemParametersInfoW(0x30, 0, ctypes.byref(r), 0):   # SPI_GETWORKAREA
                wx, wy, ww, wh = r.left, r.top, r.right - r.left, r.bottom - r.top
        except Exception:
            pass
        h = min(860, max(600, wh - 90))   # 90 : barre de titre et bordures, même à 150 % d'échelle
        self.geometry("900x%d+%d+%d" % (h, wx + max(0, (ww - 900) // 2), wy + max(0, min(40, wh - h - 90))))
        self.minsize(820, 620)
        self._style()
        self._build()
        self._refresh()

    # ------------------------------------------------------------------ interface
    def _style(self):
        st = ttk.Style(self)
        st.theme_use("clam")
        st.configure(".", background=self.pal["BG"], foreground=self.pal["FG"], fieldbackground=self.pal["PANEL2"], bordercolor=self.pal["PANEL"], lightcolor=self.pal["PANEL"], darkcolor=self.pal["PANEL"], font=("Segoe UI", 10))
        st.configure("TFrame", background=self.pal["BG"])
        st.configure("Card.TFrame", background=self.pal["PANEL"])
        st.configure("Head.TFrame", background=self.pal["ACCENT2"])   # bandeau bleu façon menus du jeu
        st.configure("TLabel", background=self.pal["BG"], foreground=self.pal["FG"], font=("Segoe UI", 10))
        st.configure("Card.TLabel", background=self.pal["PANEL"], foreground=self.pal["FG"], font=("Segoe UI", 10))
        st.configure("Muted.TLabel", background=self.pal["PANEL"], foreground=self.pal["MUTED"], font=("Segoe UI", 9))
        st.configure("Title.TLabel", background=self.pal["ACCENT2"], foreground="#ffffff", font=("Segoe UI Semibold", 22))
        st.configure("Sub.TLabel", background=self.pal["ACCENT2"], foreground="#c9d6ff", font=("Segoe UI", 10))
        st.configure("Run.TLabel", background=self.pal["BG"], foreground=self.pal["MUTED"], font=("Segoe UI", 10))
        st.configure("H.TLabel", background=self.pal["PANEL"], foreground=self.pal["ACCENT"], font=("Segoe UI Semibold", 11))
        st.configure("TCheckbutton", background=self.pal["PANEL"], foreground=self.pal["FG"], font=("Segoe UI", 10))
        st.map("TCheckbutton", background=[("active", self.pal["PANEL"])], indicatorcolor=[("selected", self.pal["ACCENT"]), ("!selected", self.pal["PANEL2"])])
        st.configure("TCombobox", fieldbackground=self.pal["PANEL2"], background=self.pal["PANEL2"], foreground=self.pal["FG"], arrowcolor=self.pal["ACCENT"], padding=4)
        st.map("TCombobox", fieldbackground=[("readonly", self.pal["PANEL2"])], foreground=[("readonly", self.pal["FG"])], selectbackground=[("readonly", self.pal["PANEL2"])], selectforeground=[("readonly", self.pal["FG"])])
        self.option_add("*TCombobox*Listbox.background", self.pal["PANEL2"])
        self.option_add("*TCombobox*Listbox.foreground", self.pal["FG"])
        self.option_add("*TCombobox*Listbox.selectBackground", self.pal["ACCENT2"])
        st.configure("TButton", background=self.pal["ACCENT2"], foreground="white", font=("Segoe UI", 10), padding=(10, 6), borderwidth=0)
        st.map("TButton", background=[("active", "#4a6cc4"), ("disabled", self.pal["PANEL2"])], foreground=[("disabled", self.pal["MUTED"])])
        st.configure("Play.TButton", background=self.pal["ACCENT"], foreground="#14161c", font=("Segoe UI Semibold", 16), padding=(34, 12))
        st.map("Play.TButton", background=[("active", "#ffd83a"), ("disabled", self.pal["PANEL2"])], foreground=[("disabled", self.pal["MUTED"])])
        st.configure("TEntry", fieldbackground=self.pal["PANEL2"], foreground=self.pal["FG"], insertcolor=self.pal["FG"], padding=4)
        st.configure("Horizontal.TScale", background=self.pal["PANEL"], troughcolor=self.pal["PANEL2"])
        st.configure("TNotebook", background=self.pal["BG"], borderwidth=0, tabmargins=(0, 6, 0, 0))
        st.configure("TNotebook.Tab", background=self.pal["PANEL2"], foreground=self.pal["MUTED"], padding=(16, 8), font=("Segoe UI Semibold", 10), borderwidth=0)
        st.map("TNotebook.Tab", background=[("selected", self.pal["PANEL"])], foreground=[("selected", self.pal["ACCENT"])])
        st.configure("TProgressbar", background=self.pal["ACCENT"], troughcolor=self.pal["PANEL2"])
        st.configure("Pill.TLabel", background=self.pal["PANEL"], foreground="#7bd88f", font=("Segoe UI Semibold", 10), padding=(10, 4))
        st.configure("Ver.TLabel", background=self.pal["ACCENT2"], foreground="#c9d6ff", font=("Segoe UI", 9))
        st.configure("HeadPill.TLabel", background="#1d3566", foreground="#ffcb05", font=("Segoe UI Semibold", 10), padding=(10, 4))

    def _card(self, parent, title):
        f = ttk.Frame(parent, style="Card.TFrame", padding=14)
        f.pack(fill="x", pady=(0, 10))
        ttk.Label(f, text=title, style="H.TLabel").grid(row=0, column=0, columnspan=4, sticky="w", pady=(0, 8))
        f.columnconfigure(1, weight=1)
        f.columnconfigure(3, weight=1)
        return f

    def _combo(self, parent, row, col, label, choices, current, width=30, fallback=None):
        ttk.Label(parent, text=label, style="Card.TLabel").grid(row=row, column=col, sticky="w", pady=3, padx=(0, 8))
        var = tk.StringVar(value=next((n for n, v in choices if v == current), fallback or choices[0][0]))
        ttk.Combobox(parent, textvariable=var, values=[n for n, _ in choices], state="readonly", width=width).grid(row=row, column=col + 1, sticky="w", padx=(0, 16))
        return var

    def _check(self, parent, row, text, value, col=0, span=4):
        var = tk.BooleanVar(value=bool(value))
        ttk.Checkbutton(parent, text=text, variable=var).grid(row=row, column=col, columnspan=span, sticky="w", pady=1)
        return var

    def _tab(self, nb, title, scroll=False):
        outer = ttk.Frame(nb, style="TFrame", padding=(0, 10, 0, 0))
        nb.add(outer, text=title)
        if not scroll:
            return outer
        canvas = tk.Canvas(outer, bg=self.pal["BG"], highlightthickness=0)
        sb = ttk.Scrollbar(outer, orient="vertical", command=canvas.yview)
        inner = ttk.Frame(canvas, style="TFrame")
        win_id = canvas.create_window((0, 0), window=inner, anchor="nw")
        inner.bind("<Configure>", lambda e: canvas.configure(scrollregion=canvas.bbox("all")))
        canvas.bind("<Configure>", lambda e: canvas.itemconfigure(win_id, width=e.width))
        canvas.configure(yscrollcommand=sb.set)
        sb.pack(side="right", fill="y")
        canvas.pack(side="left", fill="both", expand=True)

        def wheel(e):
            canvas.yview_scroll(int(-e.delta / 120), "units")
        canvas.bind("<Enter>", lambda e: canvas.bind_all("<MouseWheel>", wheel))
        canvas.bind("<Leave>", lambda e: canvas.unbind_all("<MouseWheel>"))
        return inner

    def _build(self):
        # En-tête : icône du jeu (fournie par le joueur, hors dépôt) et titre
        head = ttk.Frame(self, style="Head.TFrame", padding=(18, 12))
        head.pack(fill="x")
        self._icon_img = None
        if _asset("icon96.png"):
            try:
                self._icon_img = tk.PhotoImage(file=_asset("icon96.png"))
                tk.Label(head, image=self._icon_img, bg=self.pal["ACCENT2"], bd=0).pack(side="left", padx=(0, 16))
            except tk.TclError:
                self._icon_img = None
        tbox = ttk.Frame(head, style="Head.TFrame")
        tbox.pack(side="left", fill="x", expand=True)
        ttk.Label(tbox, text="Pokémon Battle Revolution", style="Title.TLabel").pack(anchor="w")
        ttk.Label(tbox, text="Portage PC natif — recompilation statique, sans émulateur. Aucun contenu du jeu n'est fourni : utilisez votre propre disque.",
                  style="Sub.TLabel", wraplength=560, justify="left").pack(anchor="w")
        side = ttk.Frame(head, style="Head.TFrame")
        side.pack(side="right")
        ttk.Label(side, text="Portage PC v" + core.VERSION, style="Ver.TLabel").pack(anchor="e")
        self.lbl_pill = ttk.Label(side, text="…", style="HeadPill.TLabel")
        self.lbl_pill.pack(anchor="e", pady=(4, 0))
        tk.Frame(self, bg=self.pal["ACCENT"], height=4).pack(fill="x")
        tk.Frame(self, bg=self.pal["ACCENT2"], height=2).pack(fill="x")

        # Barre du bas (toujours visible)
        self.bottom = ttk.Frame(self, padding=(18, 10, 18, 14))
        self.bottom.pack(side="bottom", fill="x")
        self.btn = ttk.Button(self.bottom, text="JOUER", style="Play.TButton", command=self._play)
        self.btn.pack(side="right")
        ttk.Button(self.bottom, text="Journal", command=self._open_log).pack(side="left")
        ttk.Button(self.bottom, text="Dossier du jeu", command=lambda: os.startfile(core.ROOT)).pack(side="left", padx=6)
        ttk.Button(self.bottom, text="Captures", command=lambda: os.startfile(core.ROOT)).pack(side="left", padx=6)   # capture-*.bmp écrits par le menu F1 du jeu
        self.lbl_run = ttk.Label(self.bottom, text="", style="Run.TLabel")
        self.lbl_run.pack(side="left", padx=12)
        self.prog = ttk.Progressbar(self.bottom, mode="indeterminate", length=140)
        # affichée seulement pendant une préparation

        nb = ttk.Notebook(self)
        nb.pack(fill="both", expand=True, padx=18, pady=(8, 0))
        _tab0 = os.environ.get("PBR_TAB")   # présélection d'un onglet (tests d'interface)
        if _tab0:
            for _w in nb.winfo_children():
                pass
            self.after(200, lambda: [nb.select(_t) for _t in nb.tabs() if nb.tab(_t, "text") == _tab0])

        # --- Jeu
        t = self._tab(nb, "Jeu")
        g = self._card(t, "Votre disque")
        ttk.Label(g, text="Image du disque", style="Card.TLabel").grid(row=1, column=0, sticky="w")
        self.var_img = tk.StringVar(value=self.cfg.get("image", ""))
        ttk.Entry(g, textvariable=self.var_img).grid(row=1, column=1, columnspan=1, sticky="ew", padx=8)
        ttk.Button(g, text="Image…", command=self._pick_image).grid(row=1, column=2)
        ttk.Button(g, text="Dossier…", command=self._pick_folder).grid(row=1, column=3, padx=(4, 0), sticky="w")
        ttk.Label(g, text="ISO, RVZ, WIA, GCZ, WBFS ou dossier déjà extrait (sys + files), utilisé sur place. Version européenne RPBP01.", style="Muted.TLabel").grid(row=2, column=0, columnspan=4, sticky="w", pady=(4, 6))
        self.lbl_status = {}
        for i, n in enumerate(["Disque extrait", "symbols.txt", "Code C généré", "Exécutable"]):
            lbl = ttk.Label(g, text=n, style="Card.TLabel")
            lbl.grid(row=3 + i, column=0, columnspan=4, sticky="w")
            self.lbl_status[n] = lbl
        bar = ttk.Frame(g, style="Card.TFrame")
        bar.grid(row=8, column=0, columnspan=4, sticky="w", pady=(10, 0))
        self.btn_prep = ttk.Button(bar, text="Préparer le jeu", command=self._prepare)
        self.btn_prep.pack(side="left")
        self.btn_cancel = ttk.Button(bar, text="Annuler", command=self._cancel)
        self.btn_cancel.pack(side="left", padx=8)
        self.btn_cancel.state(["disabled"])
        ttk.Button(bar, text="Vérifier le disque", command=self._check_disc).pack(side="left", padx=8)
        ttk.Button(bar, text="Ouvrir le dossier extrait", command=self._open_game_dir).pack(side="left", padx=8)
        self.var_pgo = self._check(g, 9, "Optimisation guidée par profil (facultative : ~35 min de préparation en plus, ~6 % de calcul en moins)", self.cfg.get("pgo", False))
        self.txt = tk.Text(t, height=9, bg=self.pal["PANEL"], fg=self.pal["FG"], insertbackground=self.pal["FG"], relief="flat", font=("Consolas", 9), wrap="word", bd=0, padx=10, pady=8)
        self.txt.pack(fill="both", expand=True)
        self.txt.configure(state="disabled")

        # --- Graphismes
        t = self._tab(nb, "Graphismes", scroll=True)
        a = self._card(t, "Rendu")
        self.var_scale = self._combo(a, 1, 0, "Résolution interne", SCALES, self.st["scale"])
        self.var_aniso = self._combo(a, 2, 0, "Filtrage anisotrope", ANISO, self.st["aniso"])
        self.var_up = self._combo(a, 3, 0, "Mise à l'échelle", UPSCALE, self.st.get("upscale", 0))
        self.var_sharp = self._combo(a, 4, 0, "Netteté (FSR / NIS)", SHARP, self.st.get("sharp", 2))
        self.var_aa = self._combo(a, 5, 0, "Antialiasage (FXAA, post-traitement)", AAS, self.st.get("aa", 0))
        ttk.Label(a, text="La résolution interne agrandit le rendu 3D ; FSR (AMD) et NIS (NVIDIA) affinent l'image quand la fenêtre est plus grande que le rendu. DLSS n'est pas possible (API propriétaire, pas d'OpenGL). Le FXAA lisse les contours après le rendu, comme l'anti-crénelage d'un jeu PC.",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=6, column=0, columnspan=4, sticky="w", pady=(6, 0))
        d = self._card(t, "Affichage")
        self.var_win = self._combo(d, 1, 0, "Taille de la fenêtre", WINDOWS, tuple(self.cfg["window"]), fallback=WINDOWS[-1][0])
        ttk.Label(d, text="largeur × hauteur si « Personnalisée… »", style="Muted.TLabel").grid(row=1, column=2, sticky="w", padx=(0, 4))
        self.var_ww = tk.StringVar(value=str(self.cfg["window"][0]))
        self.var_wh = tk.StringVar(value=str(self.cfg["window"][1]))
        ttk.Entry(d, textvariable=self.var_ww, width=6).grid(row=1, column=3, sticky="w")
        ttk.Label(d, text="×", style="Card.TLabel").grid(row=1, column=4, sticky="w", padx=2)
        ttk.Entry(d, textvariable=self.var_wh, width=6).grid(row=1, column=5, sticky="w")
        self.var_aspect = self._combo(d, 2, 0, "Format d'affichage", ASPECTS, self.st.get("aspect", 0), width=40)
        self.var_full = self._check(d, 3, "Plein écran (F11 ou Alt+Entrée en jeu)", self.st["fullscreen"])
        self.var_wide = self._check(d, 4, "Écran large 16:9 (mode natif du jeu, comme une Wii réglée en 16:9 ; pris en compte au lancement)", self.st["widescreen"])
        self.var_vsync = self._check(d, 5, "Synchronisation verticale (supprime les déchirures d'image)", self.st.get("vsync", 0))
        self.var_lim = self._check(d, 6, "Limiter à 60 images/s (le jeu est calé sur 60 Hz)", self.st["limit60"])
        self.var_fps = self._check(d, 7, "Afficher le compteur d'images", self.st["fps"])
        pb = ttk.Frame(d, style="Card.TFrame")
        pb.grid(row=8, column=0, columnspan=4, sticky="w", pady=(10, 0))
        ttk.Label(pb, text="Préréglages :", style="Card.TLabel").pack(side="left", padx=(0, 8))
        ttk.Button(pb, text="Performance (petites configs)", command=lambda: self._preset("perf")).pack(side="left", padx=4)
        ttk.Button(pb, text="Équilibré", command=lambda: self._preset("equil")).pack(side="left", padx=4)
        ttk.Button(pb, text="Qualité max", command=lambda: self._preset("max")).pack(side="left", padx=4)
        ttk.Label(d, text="« Performance » : rendu natif 1x, sans FSR/NIS ni anisotropie ni FXAA, réverbération off — pour les plus petites configurations.",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=9, column=0, columnspan=4, sticky="w", pady=(6, 0))

        # --- Image
        t = self._tab(nb, "Image", scroll=True)
        c = self._card(t, "Image (réglages du joueur, 100 % = image d'origine)")
        self.img_vars, self.img_lbls = {}, {}
        for row, (key, label, lo, hi) in enumerate((("bright", "Luminosité", 50, 150), ("contrast", "Contraste", 50, 150),
                                                     ("satur", "Saturation", 0, 200), ("gamma", "Gamma", 50, 200)), start=1):
            ttk.Label(c, text=label, style="Card.TLabel").grid(row=row, column=0, sticky="w")
            var = tk.IntVar(value=int(self.st.get(key, 100)))
            lbl = ttk.Label(c, text="%d %%" % var.get(), style="Card.TLabel", width=6)
            ttk.Scale(c, from_=lo, to=hi, variable=var, orient="horizontal", length=320,
                      command=lambda v, l=lbl, x=var: (x.set(int(float(v))), l.configure(text="%d %%" % int(float(v))))).grid(row=row, column=1, sticky="w", padx=8)
            lbl.grid(row=row, column=2, sticky="w")
            self.img_vars[key] = var
            self.img_lbls[key] = lbl
        self.var_pixf = self._check(c, 5, "Mise à l'échelle nette (pixels du rendu visibles, sans lissage ; idéal avec « pixels entiers »)", self.st.get("pixfilter", 0))
        ttk.Button(c, text="Image d'origine", command=lambda: ([(v.set(100), self.img_lbls[k].configure(text="100 %")) for k, v in self.img_vars.items()], self.var_pixf.set(False))).grid(row=6, column=0, sticky="w", pady=(8, 0))

        # --- Son
        t = self._tab(nb, "Son", scroll=True)
        s = self._card(t, "Son")
        ttk.Label(s, text="Volume", style="Card.TLabel").grid(row=1, column=0, sticky="w")
        self.var_vol = tk.IntVar(value=int(self.st["volume"]))
        self.lbl_vol = ttk.Label(s, text="%d %%" % self.var_vol.get(), style="Card.TLabel", width=6)
        ttk.Scale(s, from_=0, to=100, variable=self.var_vol, orient="horizontal", length=320,
                  command=lambda v: self.lbl_vol.configure(text="%d %%" % float(v))).grid(row=1, column=1, sticky="w", padx=8)
        self.lbl_vol.grid(row=1, column=2, sticky="w")
        self.var_mute = self._check(s, 2, "Couper le son", self.st["mute"])
        self.var_rev = self._check(s, 3, "Réverbération audio du jeu (désactiver pour économiser du CPU)", self.st["reverb"])
        self.var_snd = self._combo(s, 4, 0, "Son de la console", SOUNDS, self.st.get("soundmode", 1), width=20)

        # --- Console Wii
        t = self._tab(nb, "Console Wii", scroll=True)
        w = self._card(t, "Paramètres de la console (lus par le jeu au lancement, comme sur la Wii)")
        self.var_lang = self._combo(w, 1, 0, "Langue de la console", LANGS, self.st.get("language", 3), width=24)
        ttk.Label(w, text="Date et heure", style="Card.TLabel").grid(row=2, column=0, sticky="w", pady=3)
        self.var_clock = tk.StringVar(value=format_clock(self.st.get("clock", 0)))
        ttk.Entry(w, textvariable=self.var_clock, width=26).grid(row=2, column=1, sticky="w")
        ttk.Button(w, text="Horloge du PC", command=lambda: self.var_clock.set("")).grid(row=2, column=2, sticky="w")
        ttk.Label(w, text="Format JJ/MM/AAAA HH:MM ; vide = horloge du PC. Une sauvegarde n'est acceptée que dans la langue où elle a été créée.",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=3, column=0, columnspan=4, sticky="w", pady=(6, 0))

        # --- Commandes
        t = self._tab(nb, "Commandes", scroll=True)
        c = self._card(t, "Commandes")
        ttk.Label(c, text=CONTROLS, style="Card.TLabel", wraplength=800, justify="left").grid(row=1, column=0, columnspan=4, sticky="w")
        self.var_oscur = self._check(c, 2, "Afficher aussi le curseur Windows au-dessus du jeu", self.st.get("oscursor", 0))

        # --- Manettes
        t = self._tab(nb, "Manettes", scroll=True)
        m = self._card(t, "Manettes et mapping des boutons")
        ttk.Label(m, text="Manette à régler", style="Card.TLabel").grid(row=1, column=0, sticky="w", pady=3)
        self.var_pad = tk.StringVar(value="Manette 1 (joueur 1)")
        ttk.Combobox(m, textvariable=self.var_pad, state="readonly", width=22,
                     values=["Manette %d (joueur %d)" % (i + 1, i + 1) for i in range(4)]).grid(row=1, column=1, sticky="w", padx=8)
        self.var_pad.trace_add("write", lambda *a: self._pad_show())
        bar = ttk.Frame(m, style="Card.TFrame")
        bar.grid(row=2, column=0, columnspan=4, sticky="w", pady=(8, 4))
        ttk.Button(bar, text="Détecter les manettes branchées", command=self._pad_detect).pack(side="left")
        ttk.Button(bar, text="Enregistrer le mapping", command=self._pad_save).pack(side="left", padx=8)
        ttk.Button(bar, text="Mapping par défaut (XInput)", command=self._pad_default).pack(side="left", padx=8)
        ttk.Button(bar, text="Ouvrir pbr-padmap.cfg", command=self._pad_open).pack(side="left", padx=8)
        self.pad_vars = {}
        for row, act in enumerate(core.PAD_ACTIONS, start=3):
            ttk.Label(m, text=core.PAD_ACTION_LABELS[act], style="Card.TLabel").grid(row=row, column=0, sticky="w", pady=1)
            var = tk.StringVar()
            cb = ttk.Combobox(m, textvariable=var, state="readonly", width=34)
            cb.grid(row=row, column=1, columnspan=2, sticky="w", padx=8, pady=1)
            self.pad_vars[act] = (var, cb)
        ttk.Label(m, text="Chaque action de la manette (A, B, 1, 2, +, -, HOME, croix) peut venir d'un bouton, d'une direction de croix (POV),\n"
                          "d'un axe de stick (ex. croix haut = Axe Y -) ou d'une gâchette. Plusieurs sources possibles dans le fichier (« , »).\n"
                          "Le stick droit reste le pointeur de la Wiimote. Le mapping est rechargé par le jeu si le fichier change.",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=14, column=0, columnspan=4, sticky="w", pady=(8, 0))
        self._pad_show()

        # --- Sauvegardes
        t = self._tab(nb, "Sauvegardes", scroll=True)
        v = self._card(t, "Votre partie")
        self.lbl_save = ttk.Label(v, text="", style="Card.TLabel", wraplength=780, justify="left")
        self.lbl_save.grid(row=1, column=0, columnspan=4, sticky="w")
        bar = ttk.Frame(v, style="Card.TFrame")
        bar.grid(row=2, column=0, columnspan=4, sticky="w", pady=(10, 0))
        ttk.Button(bar, text="Copier ma sauvegarde", command=self._save_backup).pack(side="left")
        ttk.Button(bar, text="Restaurer une copie…", command=self._save_restore).pack(side="left", padx=8)
        ttk.Button(bar, text="Importer une sauvegarde Dolphin…", command=self._save_import).pack(side="left")
        ttk.Button(bar, text="Ouvrir le dossier", command=self._open_saves).pack(side="left", padx=8)
        ttk.Label(v, text="Une copie datée est faite automatiquement avant toute restauration ou importation (build/recomp/save-backups). "
                  "Une sauvegarde n'est acceptée par le jeu que si la langue de la console est celle où elle a été créée.",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=3, column=0, columnspan=4, sticky="w", pady=(8, 0))
        ds = self._card(t, "Importation Nintendo DS (Diamant / Perle / Platine / HeartGold / SoulSilver)")
        ttk.Label(ds, text="Sauvegarde DS (.sav / .dsv)", style="Card.TLabel").grid(row=1, column=0, sticky="w")
        self.var_dssave = tk.StringVar(value=self.cfg.get("ds_save", ""))
        ttk.Entry(ds, textvariable=self.var_dssave).grid(row=1, column=1, columnspan=1, sticky="ew", padx=8)
        ttk.Button(ds, text="Parcourir…", command=lambda: self._pick_file(self.var_dssave, "Sauvegarde Nintendo DS (512 Ko)", [("Sauvegarde DS", "*.sav *.dsv"), ("Tous les fichiers", "*.*")])).grid(row=1, column=2)
        ttk.Button(ds, text="Retirer", command=lambda: (self.var_dssave.set(""), self._collect(), core.save_config(self.cfg))).grid(row=1, column=3, padx=(4, 0), sticky="w")
        ttk.Label(ds, text="Choisissez votre sauvegarde DS Génération 4 (512 Ko), lancez le jeu puis ouvrez Stockage → Copier les Pokémon : "
                  "le jeu importe directement votre dresseur, votre équipe et vos 18 boîtes avec ses propres convertisseurs.",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=2, column=0, columnspan=4, sticky="w", pady=(6, 0))

        # --- Avancé
        t = self._tab(nb, "Avancé", scroll=True)
        p = self._card(t, "Performances et système")
        self.var_thr = self._check(p, 1, "Fil de rendu dédié (recommandé sur processeur multicœur)", self.cfg.get("gx_thread", True))
        self.var_prio = self._check(p, 2, "Priorité haute pour le jeu (moins de saccades quand d'autres programmes tournent)", self.st.get("priority", 0))
        self.var_bgp = self._check(p, 3, "Mettre en pause quand la fenêtre du jeu n'est pas active", self.st.get("bgpause", 0))
        self.var_min = self._check(p, 4, "Réduire le lanceur pendant la partie", self.cfg.get("minimize", True))
        bar = ttk.Frame(p, style="Card.TFrame")
        bar.grid(row=5, column=0, columnspan=4, sticky="w", pady=(10, 0))
        ttk.Button(bar, text="Dossier des sauvegardes", command=self._open_saves).pack(side="left")
        ttk.Button(bar, text="Vider le cache de shaders", command=self._clear_shaders).pack(side="left", padx=8)
        ttk.Button(bar, text="Mesurer les i/s (15 s)", command=self._benchmark).pack(side="left", padx=8)
        ttk.Button(bar, text="Réglages par défaut", command=self._defaults).pack(side="left", padx=8)
        tbar = ttk.Frame(p, style="Card.TFrame")
        tbar.grid(row=6, column=0, columnspan=4, sticky="w", pady=(8, 0))
        ttk.Label(tbar, text="Thème du lanceur", style="Card.TLabel").pack(side="left", padx=(0, 8))
        self.var_theme = tk.StringVar(value="Clair (menus du jeu)" if self.cfg.get("theme") == "clair" else "Sombre")
        ttk.Combobox(tbar, textvariable=self.var_theme, state="readonly", width=24,
                     values=["Sombre", "Clair (menus du jeu)"]).pack(side="left")
        ttk.Button(tbar, text="Appliquer le thème", command=self._apply_theme).pack(side="left", padx=8)
        m = self._card(t, "Mods (textures de remplacement, format des packs Dolphin)")
        self.var_mods = self._check(m, 1, "Activer les mods (images tex1_*.png, sous-dossiers compris)", self.cfg.get("mods", True))
        self.var_dump = self._check(m, 2, "Extraire les textures du jeu pendant la partie (mods/dump, pour créer un pack)", self.cfg.get("texdump", False))
        ttk.Label(m, text="Dossier des packs personnalisé (vide = mods\\textures)", style="Card.TLabel").grid(row=3, column=0, sticky="w", pady=(6, 3))
        self.var_modsdir = tk.StringVar(value=self.cfg.get("mods_dir", ""))
        ttk.Entry(m, textvariable=self.var_modsdir).grid(row=3, column=1, columnspan=2, sticky="ew", padx=8, pady=(6, 3))
        ttk.Button(m, text="Parcourir…", command=lambda: self._pick_dir(self.var_modsdir, "Dossier des packs de textures")).grid(row=3, column=3, sticky="w", pady=(6, 3))
        mb = ttk.Frame(m, style="Card.TFrame")
        mb.grid(row=4, column=0, columnspan=4, sticky="w", pady=(10, 0))
        ttk.Button(mb, text="Dossier des mods", command=self._open_mods).pack(side="left")
        nw = self._card(t, "Réseau PC-à-PC (Wi-Fi LAN / UDP)")
        self.var_net = self._check(nw, 1, "Activer le Wi-Fi PC-à-PC en UDP (remplace les serveurs Nintendo WFC fermés)", self.cfg.get("net_enable", False))
        ttk.Label(nw, text="Port UDP local", style="Card.TLabel").grid(row=2, column=0, sticky="w", pady=(6, 0))
        self.var_netport = tk.StringVar(value=str(self.cfg.get("net_port", 27900)))
        ttk.Entry(nw, textvariable=self.var_netport, width=10).grid(row=2, column=1, sticky="w", padx=8, pady=(6, 0))
        ttk.Label(nw, text="Pair distant IP[:PORT] (facultatif)", style="Card.TLabel").grid(row=3, column=0, sticky="w", pady=(4, 0))
        self.var_netpeer = tk.StringVar(value=self.cfg.get("net_peer", ""))
        ttk.Entry(nw, textvariable=self.var_netpeer).grid(row=3, column=1, columnspan=2, sticky="ew", padx=8, pady=(4, 0))
        ttk.Label(nw, text="Vide = découverte automatique sur le réseau local (LAN) et entre deux fenêtres sur le même PC. "
                  "Indiquez IP:PORT pour jouer par Internet ou VPN (Tailscale, ZeroTier, Hamachi).",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=4, column=0, columnspan=4, sticky="w", pady=(6, 0))
        o = self._card(t, "Outils (seulement si besoin)")
        ttk.Label(o, text="DolphinTool.exe", style="Card.TLabel").grid(row=1, column=0, sticky="w")
        self.var_dol = tk.StringVar(value=self.cfg.get("dolphin_tool", ""))
        ttk.Entry(o, textvariable=self.var_dol).grid(row=1, column=1, columnspan=1, sticky="ew", padx=8)
        ttk.Button(o, text="Parcourir…", command=lambda: self._pick_file(self.var_dol, "DolphinTool.exe", [("DolphinTool", "DolphinTool.exe")])).grid(row=1, column=2)
        ttk.Label(o, text="gcc.exe (MinGW-w64)", style="Card.TLabel").grid(row=2, column=0, sticky="w", pady=(4, 0))
        self.var_gcc = tk.StringVar(value=self.cfg.get("gcc", ""))
        ttk.Entry(o, textvariable=self.var_gcc).grid(row=2, column=1, sticky="ew", padx=8, pady=(4, 0))
        ttk.Button(o, text="Parcourir…", command=lambda: self._pick_file(self.var_gcc, "gcc.exe", [("gcc", "gcc.exe")])).grid(row=2, column=2, pady=(4, 0))
        ttk.Button(o, text="Installer…", command=self._install_gcc).grid(row=2, column=3, padx=(4, 0), pady=(4, 0), sticky="w")
        self.lbl_tools = ttk.Label(o, text="", style="Muted.TLabel", wraplength=780, justify="left")
        self.lbl_tools.grid(row=3, column=0, columnspan=4, sticky="w", pady=(6, 0))
        l = self._card(t, "Lancement")
        ttk.Label(l, text="Arguments supplémentaires du jeu (séparés par des espaces)", style="Card.TLabel").grid(row=1, column=0, sticky="w", pady=3)
        self.var_extra = tk.StringVar(value=self.cfg.get("extra_args", ""))
        ttk.Entry(l, textvariable=self.var_extra).grid(row=1, column=1, columnspan=2, sticky="ew", padx=8)
        ttk.Label(l, text="Exemples : --uncapped (cadence libre), --hidden (sans fenêtre, essais). Laisser vide en usage normal.",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=2, column=0, columnspan=4, sticky="w", pady=(4, 0))
        lb = ttk.Frame(l, style="Card.TFrame")
        lb.grid(row=3, column=0, columnspan=4, sticky="w", pady=(10, 0))
        ttk.Button(lb, text="Voir la ligne de commande", command=self._show_cmd).pack(side="left")
        ab = self._card(t, "À propos")
        ttk.Label(ab, text=("Portage PC v" + core.VERSION + " — recompilation statique de main.dol (Wii RPBP01), runtime natif OpenGL 3.3, sans émulateur.\n"
                            "Aucun contenu du jeu n'est distribué : le code C est généré et compilé sur votre machine à partir de VOTRE image du disque.\n"
                            "Dépôt public : github.com/wk0t/pbr-pc-port (recompilateur, runtime, lanceur, documentation). Le lanceur embarque CPython (voir runtime\\PYTHON-LICENSE.txt)."),
                  style="Card.TLabel", wraplength=780, justify="left").grid(row=1, column=0, columnspan=4, sticky="w")

    def _pad_src_label(self, srcs):
        lab = {src: name for name, src in core.PAD_SOURCES}
        parts = [lab.get(x, x) for x in srcs]
        if parts == ["none"]:
            return "Aucun"
        return " + ".join(parts)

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
        for act, (var, cb) in self.pad_vars.items():
            pm[pad][act] = self._pad_label_src(var.get())
        core.save_padmap(pm)
        self._logline("Mapping manette %d enregistré dans pbr-padmap.cfg." % (pad + 1))

    def _pad_default(self):
        pad = int(self.var_pad.get().split()[1]) - 1
        pm = core.load_padmap()
        pm[pad] = {act: list(core.PAD_DEFAULTS[act]) for act in core.PAD_ACTIONS}
        core.save_padmap(pm)
        self._pad_show()
        self._logline("Mapping par défaut (XInput) enregistré pour la manette %d." % (pad + 1))

    def _pad_detect(self):
        self._logline("Détection des manettes (--padlist) ...")
        def work():
            out = core.list_pads()
            for line in out.strip().splitlines():
                self._logline("  " + line)
        threading.Thread(target=work, daemon=True).start()

    def _pad_open(self):
        if not os.path.isfile(core.PADMAP):
            core.save_padmap({0: {act: list(core.PAD_DEFAULTS[act]) for act in core.PAD_ACTIONS}})
        os.startfile(core.PADMAP)

    def _preset(self, which):
        if which == "perf":
            vals = dict(scale=1, aniso=0, up=0, sharp=2, aa=0, lim=1, vsync=0, rev=0, fps=1)
        elif which == "equil":
            vals = dict(scale=2, aniso=4, up=1, sharp=2, aa=1, lim=1, vsync=1, rev=1, fps=0)
        else:
            vals = dict(scale=4, aniso=16, up=1, sharp=1, aa=2, lim=1, vsync=1, rev=1, fps=0)
        self.var_scale.set(next(n for n, v in SCALES if v == vals["scale"]))
        self.var_aniso.set(next(n for n, v in ANISO if v == vals["aniso"]))
        self.var_up.set(next(n for n, v in UPSCALE if v == vals["up"]))
        self.var_sharp.set(next(n for n, v in SHARP if v == vals["sharp"]))
        self.var_aa.set(next(n for n, v in AAS if v == vals["aa"]))
        self.var_lim.set(bool(vals["lim"])); self.var_vsync.set(bool(vals["vsync"]))
        self.var_rev.set(bool(vals["rev"])); self.var_fps.set(bool(vals["fps"]))
        self._logline("Préréglage « %s » appliqué (enregistré au lancement)." % which)

    def _open_mods(self):
        d = os.path.join(core.ROOT, "mods", "textures")
        os.makedirs(d, exist_ok=True)
        os.startfile(d)

    def _pick_dir(self, var, title):
        d = filedialog.askdirectory(title=title)
        if d:
            var.set(os.path.normpath(d))
            self._collect()
            core.save_config(self.cfg)
            self._refresh()

    def _open_game_dir(self):
        d = core.game_dir(self.cfg)
        if os.path.isdir(d):
            os.startfile(d)
        else:
            messagebox.showinfo("Disque", "Le dossier extrait n'existe pas encore : lancez d'abord « Préparer le jeu ».")

    def _check_disc(self):
        self._collect()
        core.save_config(self.cfg)
        gdir = core.game_dir(self.cfg)
        if os.path.isdir(gdir):
            ok, msg = core.check_game_dir(gdir)
        else:
            ok, msg = False, "pas encore extrait (choisissez l'image du disque)"
        if ok:
            messagebox.showinfo("Disque", msg + "\n\nDossier : " + gdir)
        else:
            messagebox.showwarning("Disque", msg + "\n\nDossier examiné : " + gdir)
        self._refresh()

    def _show_cmd(self):
        self._collect()
        core.save_config(self.cfg)
        try:
            cmd, env = core.build_command(self.cfg)
            self._logline("Ligne de commande : " + " ".join(cmd))
            extra = {k: v for k, v in env.items() if k.startswith("PBR_")}
            if extra:
                self._logline("Variables : " + " ".join(k + "=" + v for k, v in sorted(extra.items())))
        except Exception as e:   # noqa: BLE001
            self._logline("Ligne de commande indisponible : " + repr(e))

    # ------------------------------------------------------------------ état
    def _logline(self, s):
        def put():
            self.txt.configure(state="normal")
            self.txt.insert("end", s + "\n")
            self.txt.see("end")
            self.txt.configure(state="disabled")
        self.after(0, put)

    def _collect(self):
        self.cfg["image"] = self.var_img.get().strip()
        self.cfg["dolphin_tool"] = self.var_dol.get().strip()
        self.cfg["gcc"] = self.var_gcc.get().strip()
        w = dict(WINDOWS)[self.var_win.get()]
        if w is None:
            try:
                w = (int(self.var_ww.get()), int(self.var_wh.get()))
                w = (min(max(w[0], 320), 7680), min(max(w[1], 240), 4320))
            except ValueError:
                w = (1024, 768)
                self.var_ww.set("1024"); self.var_wh.set("768")
        self.cfg["window"] = list(w)
        self.cfg["mods_dir"] = self.var_modsdir.get().strip()
        self.cfg["extra_args"] = self.var_extra.get().strip()
        self.cfg["gx_thread"] = self.var_thr.get()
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
        self.st.update(scale=dict(SCALES)[self.var_scale.get()], aniso=dict(ANISO)[self.var_aniso.get()], fullscreen=int(self.var_full.get()),
                       upscale=dict(UPSCALE)[self.var_up.get()], sharp=dict(SHARP)[self.var_sharp.get()],
                       limit60=int(self.var_lim.get()), volume=int(self.var_vol.get()), mute=int(self.var_mute.get()), fps=int(self.var_fps.get()),
                       reverb=int(self.var_rev.get()), widescreen=int(self.var_wide.get()), language=dict(LANGS)[self.var_lang.get()],
                       soundmode=dict(SOUNDS)[self.var_snd.get()], vsync=int(self.var_vsync.get()), aspect=dict(ASPECTS)[self.var_aspect.get()],
                       oscursor=int(self.var_oscur.get()), priority=int(self.var_prio.get()), bgpause=int(self.var_bgp.get()),
                       pixfilter=int(self.var_pixf.get()), aa=dict(AAS)[self.var_aa.get()], **{k: int(v.get()) for k, v in self.img_vars.items()})
        try:
            self.st["clock"] = parse_clock(self.var_clock.get())
        except ValueError:
            self.st["clock"] = 0
            self.var_clock.set("")
            messagebox.showwarning("Date de la console", "Date invalide (format JJ/MM/AAAA HH:MM, années 2000 à 2035) : l'horloge du PC est utilisée.")

    def _refresh(self):
        st = {n: (ok, d) for n, ok, d in core.status(self.cfg)}
        ok_col = "#1f7a38" if self.cfg.get("theme") == "clair" else "#7bd88f"
        ko_col = "#c62828" if self.cfg.get("theme") == "clair" else "#ff7b72"
        for n, lbl in self.lbl_status.items():
            ok, d = st[n]
            lbl.configure(text=("✔ " if ok else "✖ ") + n + (" — " + d if d else ""), foreground=(ok_col if ok else ko_col))
        tools = []
        tools.append(("DolphinTool détecté : " + st["DolphinTool"][1]) if st["DolphinTool"][0] else "DolphinTool : non détecté (inutile si vous choisissez un dossier déjà extrait).")
        tools.append(("Compilateur détecté : " + st["Compilateur gcc"][1]) if st["Compilateur gcc"][0] else "Compilateur gcc : non détecté (requis pour compiler le jeu une fois).")
        self.lbl_tools.configure(text="\n".join(tools))
        ready = bool(core.find_exe()) and st["Disque extrait"][0]
        self.btn.state(["!disabled"] if ready and not self.proc else ["disabled"])
        self.btn_prep.state(["disabled"] if self.busy else ["!disabled"])
        self.lbl_save.configure(text=("Sauvegarde présente : " + os.path.join(core.NAND_DIR, "GeniusPbr", "PbrSaveData")) if core.save_present()
                                else "Aucune sauvegarde pour l'instant : le jeu en crée une à la première partie, ou importez la vôtre.")
        if self.busy:
            pill, color = "Préparation en cours…", "#ffcb05"
        elif self.proc:
            pill, color = "Jeu en cours", "#86efac"
        elif ready:
            pill, color = "Prêt à jouer", "#86efac"
        else:
            pill, color = "À préparer", "#fca5a5"
        self.lbl_pill.configure(text=pill, foreground=color)
        if not self.proc and not self.lbl_run.cget("text"):
            self.lbl_run.configure(text="Prêt à jouer." if ready else "Préparez le jeu (onglet Jeu).")

    def _save_backup(self):
        z = core.backup_save()
        messagebox.showinfo("Sauvegarde", ("Copie créée : " + z) if z else "Aucune sauvegarde à copier.")

    def _save_restore(self):
        if self.proc:
            messagebox.showwarning("Sauvegarde", "Fermez le jeu avant de restaurer une sauvegarde."); return
        f = filedialog.askopenfilename(title="Copie de sauvegarde", initialdir=core.SAVE_BACKUPS, filetypes=[("Copies de sauvegarde", "*.zip")])
        if f:
            try:
                core.restore_save(f); messagebox.showinfo("Sauvegarde", "Sauvegarde restaurée (l'ancienne a été copiée).")
            except (core.PrepareError, OSError, ValueError) as e:
                messagebox.showerror("Sauvegarde", str(e))
            self._refresh()

    def _save_import(self):
        if self.proc:
            messagebox.showwarning("Sauvegarde", "Fermez le jeu avant d'importer une sauvegarde."); return
        d = filedialog.askdirectory(title="Dossier de sauvegarde Dolphin (Wii/title/00010000/52504250/data)")
        if d:
            try:
                core.import_dolphin_save(d); messagebox.showinfo("Sauvegarde", "Sauvegarde importée (l'ancienne a été copiée).")
            except (core.PrepareError, OSError) as e:
                messagebox.showerror("Sauvegarde", str(e))
            self._refresh()

    def _open_saves(self):
        d = os.path.join(core.ROOT, "build", "recomp", "nand")
        os.makedirs(d, exist_ok=True)
        os.startfile(d)

    def _apply_theme(self):
        name = "clair" if self.var_theme.get().startswith("Clair") else "sombre"
        if name == self.cfg.get("theme", "sombre"):
            return
        self.cfg["theme"] = name
        core.save_config(self.cfg)
        self.pal = dict(THEMES[name])
        self.configure(bg=self.pal["BG"])
        for w in self.winfo_children():
            w.destroy()
        self._style()
        self._build()
        self._refresh()
        self._logline("Thème « %s » appliqué." % name)

    def _benchmark(self):
        if self.proc:
            messagebox.showwarning("Mesure", "Le jeu tourne déjà.")
            return
        self._collect()
        core.save_config(self.cfg)
        core.save_settings(self.st)
        self._logline("Mesure des performances ...")
        def work():
            core.benchmark(self.cfg, self._logline, seconds=15)
            self.after(0, self._refresh)
        threading.Thread(target=work, daemon=True).start()

    def _clear_shaders(self):
        p = os.path.join(core.ROOT, "build", "recomp", "shader-cache.bin")
        try:
            os.remove(p)
            messagebox.showinfo("Cache de shaders", "Cache supprimé : il sera reconstruit en jouant.")
        except OSError:
            messagebox.showinfo("Cache de shaders", "Aucun cache à supprimer (ou jeu en cours).")

    def _defaults(self):
        if not messagebox.askyesno("Réglages par défaut", "Rétablir tous les réglages d'affichage, de son et de système ? (la langue et la date de la console sont conservées)"):
            return
        keep = {k: self.st.get(k) for k in ("language", "clock")}
        self.st = dict(core.DEFAULT_SETTINGS); self.st.update(keep)
        core.save_settings(self.st)
        for w in self.winfo_children():
            w.destroy()
        self._build()
        self._refresh()

    # ------------------------------------------------------------------ actions
    def _pick_image(self):
        f = filedialog.askopenfilename(title="Image du disque", filetypes=[("Images Wii", "*.iso *.rvz *.wia *.gcz *.wbfs *.ciso"), ("Tous les fichiers", "*.*")])
        if f:
            self.var_img.set(os.path.normpath(f))

    def _pick_folder(self):
        d = filedialog.askdirectory(title="Dossier du disque extrait (contient sys et files)")
        if d:
            self.var_img.set(os.path.normpath(d))

    def _pick_file(self, var, title, types):
        f = filedialog.askopenfilename(title=title, filetypes=types + [("Tous les fichiers", "*.*")])
        if f:
            var.set(os.path.normpath(f))
            self._collect()
            core.save_config(self.cfg)
            self._refresh()

    def _install_gcc(self):
        import shutil
        if not shutil.which("winget"):
            messagebox.showinfo("Compilateur", "winget est introuvable. Installez MinGW-w64 (WinLibs, w64devkit ou MSYS2 ucrt64) puis indiquez gcc.exe ci-dessus.")
            return
        if not messagebox.askyesno("Installer le compilateur", "Lancer :  winget install BrechtSanders.WinLibs.POSIX.UCRT\n\nIl est téléchargé depuis Internet (environ 300 Mo). Continuer ?"):
            return
        self._logline("Installation du compilateur par winget ...")

        def work():
            r = subprocess.run(["winget", "install", "-e", "--id", "BrechtSanders.WinLibs.POSIX.UCRT", "--accept-package-agreements", "--accept-source-agreements"],
                               capture_output=True, text=True, encoding="utf-8", errors="replace", creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            self._logline((r.stdout or "")[-600:] + (r.stderr or "")[-300:])
            self.after(0, self._refresh)
        threading.Thread(target=work, daemon=True).start()

    def _cancel(self):
        self.cancel = True
        self._logline("Annulation demandée ...")

    def _prepare(self):
        self._collect()
        core.save_config(self.cfg)
        self.busy, self.cancel = True, False
        self.btn_cancel.state(["!disabled"])
        self.prog.pack(side="left", padx=12)
        self.prog.start(80)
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
        self.logf.close()
        self.after(0, lambda: self._ended(code))

    def _ended(self, code):
        self.proc = None
        self.deiconify()
        self.st = core.load_settings()   # le menu en jeu a pu modifier les réglages
        self.lbl_run.configure(text="" if not code else f"Jeu terminé (code {code})")
        self._refresh()
        if code not in (0, None):
            messagebox.showwarning("Le jeu s'est arrêté", core.exit_message(code))

    def _open_log(self):
        log = os.path.join(core.HERE, "pbr-recomp.log")
        if os.path.isfile(log):
            os.startfile(log)
        else:
            messagebox.showinfo("Journal", "Aucun journal pour l'instant.")


def attach_console():
    """Force UTF-8 (errors='replace') sur stdout/stderr et rattache les tubes de RecompLauncher si sys.stdout vaut None.
    Évite tout UnicodeEncodeError sur Windows Single Language non-CP1252 lorsque les tubes sont redirigés."""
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


# Avancement de --prepare pour RecompLauncher (lignes « progress 0.4 Texte ») : repères selon les messages de pbr_core.
PROGRESS_MARKS = (("Téléchargement de nodtool", 0.03, "Downloading disc extractor (nodtool)"),
                  ("Extraction", 0.05, "Extracting your disc"), ("Dossier déjà extrait", 0.2, "Using your extracted folder"),
                  ("Disque déjà extrait", 0.2, "Disc already extracted"), ("Téléchargement de symbols", 0.22, "Downloading symbols.txt"),
                  ("Génération du code C", 0.25, "Generating C code from main.dol"), ("Code C déjà généré", 0.4, "C code already generated"),
                  ("Téléchargement du compilateur MinGW-w64", 0.405, "Downloading MinGW-w64 compiler (first time only)"),
                  ("Extraction du compilateur MinGW-w64", 0.412, "Extracting MinGW-w64 compiler"),
                  ("Installation du compilateur MinGW-w64", 0.415, "Installing MinGW-w64 compiler"),
                  ("Compilation de pbr_recomp.exe", 0.42, "Compiling the game (about 10 minutes)"),
                  ("Compilation de pbr_recomp_v3.exe", 0.7, "Compiling the AVX2 version"),
                  ("Exécutable déjà compilé", 0.98, "Already built"), ("Optimisation guidée", 0.9, "Profile-guided optimisation"),
                  ("Prêt.", 1.0, "Ready"))


def progress_line(msg):
    for key, frac, text in PROGRESS_MARKS:
        if msg.startswith(key):
            return "progress %g %s" % (frac, text)
    m = re.search(r"(\d+) ?%", msg)
    if m and msg.strip().endswith("%") and msg.strip()[:-1].strip().isdigit():   # avancement de l'extraction ISO (« 35 % »)
        return "progress %.3f Working (%s %%)" % (0.05 + 0.15 * int(m.group(1)) / 100.0, m.group(1))
    return None


def _open_prepare_log():
    """Ouvre launcher/pbr-prepare.log (avec rotation .1.log/.2.log) pour que RecompLauncher dispose toujours d'un journal."""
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
    """--game=CHEMIN ou --game CHEMIN (RecompLauncher), sinon l'argument suivant --prepare (forme historique)."""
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
            print(m, file=o, flush=True)   # sys.__stdout__ : la sortie de gen/build est redirigée vers ce journal pendant les étapes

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
                # RecompLauncher : le jeu doit rester jouable sans la copie du joueur (keeps_copy) ; un dossier extrait est donc copié dans game/
                found = core._locate_game_dir(image)
                if found and os.path.abspath(found) != os.path.abspath(core.GAME_DIR) and not core.check_game_dir(core.GAME_DIR)[0]:
                    out("progress 0.05 Copying your extracted folder")
                    import shutil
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
