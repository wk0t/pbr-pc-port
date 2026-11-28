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

WINDOWS = [("1024 x 768", (1024, 768)), ("1280 x 960", (1280, 960)), ("1600 x 1200", (1600, 1200)), ("1920 x 1440", (1920, 1440))]
SCALES = [("1x — natif (640x528)", 1), ("2x — HD", 2), ("3x — 1440p", 3), ("4x — 1920p (QHD+)", 4), ("5x — ~4K", 5), ("6x — 4K+ (très lourd)", 6), ("8x — extrême", 8)]
UPSCALE = [("Bilinéaire (d'origine)", 0), ("AMD FSR 1 (EASU + RCAS)", 1), ("NVIDIA Image Scaling (NIS)", 2)]
SHARP = [("Maximale", 0), ("Forte", 1), ("Moyenne", 2), ("Faible", 3), ("Minimale", 4)]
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

BG, PANEL, PANEL2, FG, MUTED, ACCENT, ACCENT2 = "#0f1117", "#191c25", "#222634", "#e8eaf0", "#8b90a0", "#ffcb05", "#3b5ba7"
ASPECTS = [("Format conservé (4:3 ou 16:9, bandes noires)", 0), ("Étiré à la fenêtre", 1), ("Pixels entiers (net, multiples exacts)", 2)]
CONTROLS = (
    "Souris : pointeur de la Wiimote (curseur Poké Ball) ; clic gauche = A ; clic droit ou clic molette = B ; molette = haut / bas.\n"
    "Clavier : Entrée ou Espace = A ; Retour arrière ou X = B ; flèches ou ZQSD = croix ; 1 / 2 ; + / - (ou P / M) ; Échap ou Tab = HOME.\n"
    "Manettes XInput 1 à 4 = joueurs 1 à 4 (stick gauche = croix, stick droit = pointeur, A / B / X / Y, Start = +, Back = -).\n"
    "F1 (ou Back + Start) : menu des réglages en jeu, appliqués immédiatement. F11 ou Alt+Entrée : plein écran.\n"
    "Les captures du menu (« Capture d'écran ») sont enregistrées dans le dossier du jeu (capture-0001.bmp...).")


def _asset(name):
    p = os.path.join(core.HERE, "assets", name)
    return p if os.path.isfile(p) else ""


class App(tk.Tk if tk else object):
    def __init__(self):
        super().__init__()
        self.cfg = core.load_config()
        self.st = core.load_settings()
        self.proc = None
        self.busy = False
        self.cancel = False
        self.title("Pokémon Battle Revolution — Portage PC")
        self.configure(bg=BG)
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
        st.configure(".", background=BG, foreground=FG, fieldbackground=PANEL2, bordercolor=PANEL, lightcolor=PANEL, darkcolor=PANEL, font=("Segoe UI", 10))
        st.configure("TFrame", background=BG)
        st.configure("Card.TFrame", background=PANEL)
        st.configure("Head.TFrame", background=PANEL)
        st.configure("TLabel", background=BG, foreground=FG, font=("Segoe UI", 10))
        st.configure("Card.TLabel", background=PANEL, foreground=FG, font=("Segoe UI", 10))
        st.configure("Muted.TLabel", background=PANEL, foreground=MUTED, font=("Segoe UI", 9))
        st.configure("Title.TLabel", background=PANEL, foreground=ACCENT, font=("Segoe UI Semibold", 22))
        st.configure("Sub.TLabel", background=PANEL, foreground=MUTED, font=("Segoe UI", 10))
        st.configure("Run.TLabel", background=BG, foreground=MUTED, font=("Segoe UI", 10))
        st.configure("H.TLabel", background=PANEL, foreground=ACCENT, font=("Segoe UI Semibold", 11))
        st.configure("TCheckbutton", background=PANEL, foreground=FG, font=("Segoe UI", 10))
        st.map("TCheckbutton", background=[("active", PANEL)], indicatorcolor=[("selected", ACCENT), ("!selected", PANEL2)])
        st.configure("TCombobox", fieldbackground=PANEL2, background=PANEL2, foreground=FG, arrowcolor=ACCENT, padding=4)
        st.map("TCombobox", fieldbackground=[("readonly", PANEL2)], foreground=[("readonly", FG)], selectbackground=[("readonly", PANEL2)], selectforeground=[("readonly", FG)])
        self.option_add("*TCombobox*Listbox.background", PANEL2)
        self.option_add("*TCombobox*Listbox.foreground", FG)
        self.option_add("*TCombobox*Listbox.selectBackground", ACCENT2)
        st.configure("TButton", background=ACCENT2, foreground="white", font=("Segoe UI", 10), padding=(10, 6), borderwidth=0)
        st.map("TButton", background=[("active", "#4a6cc4"), ("disabled", "#2a3250")], foreground=[("disabled", "#8a90a8")])
        st.configure("Play.TButton", background=ACCENT, foreground="#14161c", font=("Segoe UI Semibold", 16), padding=(34, 12))
        st.map("Play.TButton", background=[("active", "#ffd83a"), ("disabled", "#5b5330")], foreground=[("disabled", "#8a8466")])
        st.configure("TEntry", fieldbackground=PANEL2, foreground=FG, insertcolor=FG, padding=4)
        st.configure("Horizontal.TScale", background=PANEL, troughcolor=PANEL2)
        st.configure("TNotebook", background=BG, borderwidth=0, tabmargins=(0, 6, 0, 0))
        st.configure("TNotebook.Tab", background=PANEL2, foreground=MUTED, padding=(16, 8), font=("Segoe UI Semibold", 10), borderwidth=0)
        st.map("TNotebook.Tab", background=[("selected", PANEL)], foreground=[("selected", ACCENT)])

    def _card(self, parent, title):
        f = ttk.Frame(parent, style="Card.TFrame", padding=14)
        f.pack(fill="x", pady=(0, 10))
        ttk.Label(f, text=title, style="H.TLabel").grid(row=0, column=0, columnspan=4, sticky="w", pady=(0, 8))
        f.columnconfigure(1, weight=1)
        f.columnconfigure(3, weight=1)
        return f

    def _combo(self, parent, row, col, label, choices, current, width=30):
        ttk.Label(parent, text=label, style="Card.TLabel").grid(row=row, column=col, sticky="w", pady=3, padx=(0, 8))
        var = tk.StringVar(value=next((n for n, v in choices if v == current), choices[0][0]))
        ttk.Combobox(parent, textvariable=var, values=[n for n, _ in choices], state="readonly", width=width).grid(row=row, column=col + 1, sticky="w", padx=(0, 16))
        return var

    def _check(self, parent, row, text, value, col=0, span=4):
        var = tk.BooleanVar(value=bool(value))
        ttk.Checkbutton(parent, text=text, variable=var).grid(row=row, column=col, columnspan=span, sticky="w", pady=1)
        return var

    def _tab(self, nb, title):
        outer = ttk.Frame(nb, style="TFrame", padding=(0, 10, 0, 0))
        nb.add(outer, text=title)
        return outer

    def _build(self):
        # En-tête : icône du jeu (fournie par le joueur, hors dépôt) et titre
        head = ttk.Frame(self, style="Head.TFrame", padding=(18, 12))
        head.pack(fill="x")
        self._icon_img = None
        if _asset("icon96.png"):
            try:
                self._icon_img = tk.PhotoImage(file=_asset("icon96.png"))
                tk.Label(head, image=self._icon_img, bg=PANEL, bd=0).pack(side="left", padx=(0, 16))
            except tk.TclError:
                self._icon_img = None
        tbox = ttk.Frame(head, style="Head.TFrame")
        tbox.pack(side="left", fill="x", expand=True)
        ttk.Label(tbox, text="Pokémon Battle Revolution", style="Title.TLabel").pack(anchor="w")
        ttk.Label(tbox, text="Portage PC natif — recompilation statique, sans émulateur. Aucun contenu du jeu n'est fourni : utilisez votre propre disque.",
                  style="Sub.TLabel", wraplength=640, justify="left").pack(anchor="w")
        tk.Frame(self, bg=ACCENT, height=3).pack(fill="x")

        # Barre du bas (toujours visible)
        self.bottom = ttk.Frame(self, padding=(18, 10, 18, 14))
        self.bottom.pack(side="bottom", fill="x")
        self.btn = ttk.Button(self.bottom, text="JOUER", style="Play.TButton", command=self._play)
        self.btn.pack(side="right")
        ttk.Button(self.bottom, text="Journal", command=self._open_log).pack(side="left")
        ttk.Button(self.bottom, text="Dossier du jeu", command=lambda: os.startfile(core.ROOT)).pack(side="left", padx=6)
        self.lbl_run = ttk.Label(self.bottom, text="", style="Run.TLabel")
        self.lbl_run.pack(side="left", padx=12)

        nb = ttk.Notebook(self)
        nb.pack(fill="both", expand=True, padx=18, pady=(8, 0))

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
        self.var_pgo = self._check(g, 9, "Optimisation guidée par profil (facultative : ~35 min de préparation en plus, ~6 % de calcul en moins)", self.cfg.get("pgo", False))
        self.txt = tk.Text(t, height=9, bg=PANEL, fg=FG, insertbackground=FG, relief="flat", font=("Consolas", 9), wrap="word", bd=0, padx=10, pady=8)
        self.txt.pack(fill="both", expand=True)
        self.txt.configure(state="disabled")

        # --- Graphismes
        t = self._tab(nb, "Graphismes")
        a = self._card(t, "Rendu")
        self.var_scale = self._combo(a, 1, 0, "Résolution interne", SCALES, self.st["scale"])
        self.var_aniso = self._combo(a, 2, 0, "Filtrage anisotrope", ANISO, self.st["aniso"])
        self.var_up = self._combo(a, 3, 0, "Mise à l'échelle", UPSCALE, self.st.get("upscale", 0))
        self.var_sharp = self._combo(a, 4, 0, "Netteté (FSR / NIS)", SHARP, self.st.get("sharp", 2))
        ttk.Label(a, text="La résolution interne agrandit le rendu 3D ; FSR (AMD) et NIS (NVIDIA) affinent l'image quand la fenêtre est plus grande que le rendu. DLSS n'est pas possible (API propriétaire, pas d'OpenGL).",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=5, column=0, columnspan=4, sticky="w", pady=(6, 0))
        d = self._card(t, "Affichage")
        self.var_win = self._combo(d, 1, 0, "Taille de la fenêtre", WINDOWS, tuple(self.cfg["window"]))
        self.var_aspect = self._combo(d, 2, 0, "Format d'affichage", ASPECTS, self.st.get("aspect", 0), width=40)
        self.var_full = self._check(d, 3, "Plein écran (F11 ou Alt+Entrée en jeu)", self.st["fullscreen"])
        self.var_wide = self._check(d, 4, "Écran large 16:9 (mode natif du jeu, comme une Wii réglée en 16:9 ; pris en compte au lancement)", self.st["widescreen"])
        self.var_vsync = self._check(d, 5, "Synchronisation verticale (supprime les déchirures d'image)", self.st.get("vsync", 0))
        self.var_lim = self._check(d, 6, "Limiter à 60 images/s (le jeu est calé sur 60 Hz)", self.st["limit60"])
        self.var_fps = self._check(d, 7, "Afficher le compteur d'images", self.st["fps"])

        # --- Son
        t = self._tab(nb, "Son")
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
        t = self._tab(nb, "Console Wii")
        w = self._card(t, "Paramètres de la console (lus par le jeu au lancement, comme sur la Wii)")
        self.var_lang = self._combo(w, 1, 0, "Langue de la console", LANGS, self.st.get("language", 3), width=24)
        ttk.Label(w, text="Date et heure", style="Card.TLabel").grid(row=2, column=0, sticky="w", pady=3)
        self.var_clock = tk.StringVar(value=format_clock(self.st.get("clock", 0)))
        ttk.Entry(w, textvariable=self.var_clock, width=26).grid(row=2, column=1, sticky="w")
        ttk.Button(w, text="Horloge du PC", command=lambda: self.var_clock.set("")).grid(row=2, column=2, sticky="w")
        ttk.Label(w, text="Format JJ/MM/AAAA HH:MM ; vide = horloge du PC. Une sauvegarde n'est acceptée que dans la langue où elle a été créée.",
                  style="Muted.TLabel", wraplength=780, justify="left").grid(row=3, column=0, columnspan=4, sticky="w", pady=(6, 0))

        # --- Commandes
        t = self._tab(nb, "Commandes")
        c = self._card(t, "Commandes")
        ttk.Label(c, text=CONTROLS, style="Card.TLabel", wraplength=800, justify="left").grid(row=1, column=0, columnspan=4, sticky="w")
        self.var_oscur = self._check(c, 2, "Afficher aussi le curseur Windows au-dessus du jeu", self.st.get("oscursor", 0))

        # --- Sauvegardes
        t = self._tab(nb, "Sauvegardes")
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

        # --- Avancé
        t = self._tab(nb, "Avancé")
        p = self._card(t, "Performances et système")
        self.var_thr = self._check(p, 1, "Fil de rendu dédié (recommandé sur processeur multicœur)", self.cfg.get("gx_thread", True))
        self.var_prio = self._check(p, 2, "Priorité haute pour le jeu (moins de saccades quand d'autres programmes tournent)", self.st.get("priority", 0))
        self.var_bgp = self._check(p, 3, "Mettre en pause quand la fenêtre du jeu n'est pas active", self.st.get("bgpause", 0))
        self.var_min = self._check(p, 5, "Réduire le lanceur pendant la partie", self.cfg.get("minimize", True))
        bar = ttk.Frame(p, style="Card.TFrame")
        bar.grid(row=4, column=0, columnspan=4, sticky="w", pady=(10, 0))
        ttk.Button(bar, text="Dossier des sauvegardes", command=self._open_saves).pack(side="left")
        ttk.Button(bar, text="Vider le cache de shaders", command=self._clear_shaders).pack(side="left", padx=8)
        ttk.Button(bar, text="Réglages par défaut", command=self._defaults).pack(side="left")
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
        self.cfg["window"] = list(dict(WINDOWS)[self.var_win.get()])
        self.cfg["gx_thread"] = self.var_thr.get()
        self.cfg["pgo"] = bool(self.var_pgo.get())
        self.cfg["minimize"] = bool(self.var_min.get())
        self.st.update(scale=dict(SCALES)[self.var_scale.get()], aniso=dict(ANISO)[self.var_aniso.get()], fullscreen=int(self.var_full.get()),
                       upscale=dict(UPSCALE)[self.var_up.get()], sharp=dict(SHARP)[self.var_sharp.get()],
                       limit60=int(self.var_lim.get()), volume=int(self.var_vol.get()), mute=int(self.var_mute.get()), fps=int(self.var_fps.get()),
                       reverb=int(self.var_rev.get()), widescreen=int(self.var_wide.get()), language=dict(LANGS)[self.var_lang.get()],
                       soundmode=dict(SOUNDS)[self.var_snd.get()], vsync=int(self.var_vsync.get()), aspect=dict(ASPECTS)[self.var_aspect.get()],
                       oscursor=int(self.var_oscur.get()), priority=int(self.var_prio.get()), bgpause=int(self.var_bgp.get()))
        try:
            self.st["clock"] = parse_clock(self.var_clock.get())
        except ValueError:
            self.st["clock"] = 0
            self.var_clock.set("")
            messagebox.showwarning("Date de la console", "Date invalide (format JJ/MM/AAAA HH:MM, années 2000 à 2035) : l'horloge du PC est utilisée.")

    def _refresh(self):
        st = {n: (ok, d) for n, ok, d in core.status(self.cfg)}
        for n, lbl in self.lbl_status.items():
            ok, d = st[n]
            lbl.configure(text=("✔ " if ok else "✖ ") + n + (" — " + d if d else ""), foreground=("#7bd88f" if ok else "#ff7b72"))
        tools = []
        tools.append(("DolphinTool détecté : " + st["DolphinTool"][1]) if st["DolphinTool"][0] else "DolphinTool : non détecté (inutile si vous choisissez un dossier déjà extrait).")
        tools.append(("Compilateur détecté : " + st["Compilateur gcc"][1]) if st["Compilateur gcc"][0] else "Compilateur gcc : non détecté (requis pour compiler le jeu une fois).")
        self.lbl_tools.configure(text="\n".join(tools))
        ready = bool(core.find_exe()) and st["Disque extrait"][0]
        self.btn.state(["!disabled"] if ready and not self.proc else ["disabled"])
        self.btn_prep.state(["disabled"] if self.busy else ["!disabled"])
        self.lbl_save.configure(text=("Sauvegarde présente : " + os.path.join(core.NAND_DIR, "GeniusPbr", "PbrSaveData")) if core.save_present()
                                else "Aucune sauvegarde pour l'instant : le jeu en crée une à la première partie, ou importez la vôtre.")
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
            r = subprocess.run(["winget", "install", "-e", "--id", "BrechtSanders.WinLibs.POSIX.UCRT", "--accept-package-agreements", "--accept-source-agreements"], capture_output=True, text=True)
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
                self.after(0, lambda: (self.btn_cancel.state(["disabled"]), self._refresh()))
        threading.Thread(target=work, daemon=True).start()

    def _play(self):
        self._collect()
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


def cli(argv):
    cfg = core.load_config()
    if "--status" in argv:
        for n, ok, d in core.status(cfg):
            print(("OK  " if ok else "KO  ") + n + ((" — " + d) if d else ""))
        return 0
    if "--prepare" in argv:
        i = argv.index("--prepare")
        if i + 1 < len(argv):
            cfg["image"] = argv[i + 1]
            core.save_config(cfg)
        try:
            core.prepare(cfg, lambda m: print(m, file=sys.__stdout__, flush=True))   # sys.__stdout__ : la sortie de gen/build est redirigee vers ce journal pendant les etapes
        except core.PrepareError as e:
            print("ERREUR : " + str(e))
            return 1
        return 0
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
