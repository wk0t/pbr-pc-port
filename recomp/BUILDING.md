# Compiler et lancer le portage natif (Windows x64)

Ce dépôt ne contient **aucun** contenu du jeu. Le code C recompilé et l'exécutable sont dérivés de votre propre disque : ils sont produits sur votre machine dans `build/` (ignoré par Git) et ne doivent jamais être distribués. Le disque extrait va dans `game/` (également ignoré).

## Méthode simple : le lanceur

```powershell
python launcher\pbr_launcher.pyw          # ou Lancer.bat, ou PBR-Launcher.exe (voir launcher\package.py)
```

1. Choisissez l'image de VOTRE disque (ISO, RVZ, WIA, GCZ, WBFS, ou un dossier déjà extrait contenant `sys` et `files`). Version européenne RPBP01.
2. Cliquez sur « Préparer le jeu » : extraction, téléchargement de `symbols.txt` (empreinte vérifiée), génération du C, compilation (~10 minutes la première fois). Chaque étape déjà faite est sautée.
3. Réglez l'affichage et cliquez sur JOUER. Les réglages sont enregistrés dans `pbr-settings.cfg` ; le menu en jeu (F1) les modifie en direct.

Extraction de l'image :
- **DolphinTool** (livré avec Dolphin) : détecté automatiquement, ou à indiquer dans le lanceur ; il gère tous les formats.
- **ISO sans Dolphin** : l'extracteur interne (`launcher/wiidisc.py`) déchiffre le disque avec la clé commune Wii **que vous fournissez** (fichier `launcher/common-key.txt`, 32 caractères hexadécimaux, ou variable `PBR_WII_COMMON_KEY`). La clé n'est pas dans ce dépôt ; elle est validée sur les hachages H0 du disque avant toute extraction.
- Ou extrayez le disque vous-même (Dolphin : clic droit > Propriétés > Système de fichiers > Extraire la partition de données) et choisissez le dossier.

Le lanceur existe aussi en ligne de commande : `--status`, `--prepare IMAGE`, `--play`, `--print-cmd`.

## Prérequis

- Windows 10/11 x64, GPU compatible OpenGL 3.3 (un GPU dédié est recommandé).
- Python 3.10+ avec Tcl/Tk (python.org) pour le lanceur graphique ; inutile avec `PBR-Launcher.exe`.
- MinGW-w64 (GCC 13+, x86-64), détecté dans `C:\mingw64`, `C:\msys64\ucrt64`, `C:\w64devkit`, le `PATH`, ou installé depuis le lanceur (`winget install BrechtSanders.WinLibs.POSIX.UCRT`) ; variable `PBR_GCC` pour forcer un chemin.
- Une image personnelle de *Pokémon Battle Revolution* (RPBP01, révision 0).
- `symbols.txt` du projet de décompilation amont (`pbr-ret/pbr-decomp`, `config/RPBP01/symbols.txt`, commit de référence dans `README.md`) : téléchargé par le lanceur dans `build/symbols.txt`, ou déjà présent dans `research/pbr-decomp/config/RPBP01/`. Seuls les noms et adresses de fonctions sont utilisés.

## Méthode manuelle

```powershell
# 1. Génération du C depuis votre main.dol (~1 min)
python -m recomp.gen --dol <disque>\sys\main.dol --symbols <symbols.txt>

# 2. Compilation (~10 min la première fois ; relancer la commande si la première édition de liens échoue)
python -m recomp.build --opt=-O2
python -m recomp.build --opt=-O2 --arch v3     # variante AVX2/FMA, ~5 % plus rapide (processeurs 2013+)

# 3. Lancement
build\recomp\pbr_recomp_v3.exe --dol <disque>\sys\main.dol --files <disque>\files
```

Optimisation guidée par profil (facultative, ~35 min) : case du lanceur « Optimisation guidée par profil », ou à la main : `python -m recomp.build --opt=-O2 --arch v3 --pgo gen`, puis `build
ecomp\pbr_pgogen.exe --dol <disque>\sys\main.dol --files <disque>iles --det --hidden --mute --auto recomp/tools/auto_battle_timed.txt --shot 31000 fin.bmp --exit-after-shot` depuis la racine, puis `python -m recomp.build --opt=-O2 --arch v3 --pgo use`. Le scénario chronométré `auto_battle_timed.txt` (`gen_auto_battle.py --timed`) n'a besoin d'aucune image de référence : il reproduit le parcours réactif à l'identique en `--det` et se termine par un témoin textuel du menu de combat ; le lanceur n'applique le profil que si ce témoin s'est déclenché. Mesuré le 26 novembre 2026 : temps CPU -5,8 % en `--det`, captures identiques.

Un seul `recomp.build` à la fois, et aucun `pbr_*.exe` en cours d'exécution (sinon l'édition de liens échoue).
Dossier synchronisé (OneDrive, Proton Drive...) : exclure `build/` de la synchronisation. `build.py` supprime les copies de conflit, recompile les objets vidés et retente l'édition de liens une fois, mais le service peut encore gêner la compilation.

## Options de l'exécutable

| Option | Effet |
| --- | --- |
| `--scale N` | résolution interne : N fois la taille native (1 à 8) |
| `--aniso N` | mipmaps + filtre anisotrope (2, 4, 8, 16) |
| `--window L H` / `--fullscreen` | taille de la fenêtre / plein écran (F11 ou Alt+Entrée en jeu) |
| `--wide` / `--no-wide` | écran large 16:9 natif du jeu (lu au démarrage ; réglage `widescreen` du menu F1 et du lanceur) |
| `--uncapped` | supprime le limiteur 60 Hz (le jeu avance plus vite que le temps réel) |
| `--mute` | coupe le son |
| `--lang N` / `--soundmode N` / `--clock AAAAMMJJHHMM` | console Wii : langue (1 anglais, 2 allemand, 3 français, 4 espagnol, 5 italien, 6 néerlandais), son (0 mono, 1 stéréo, 2 surround), date de départ (0 = horloge du PC) ; une sauvegarde n'est acceptée que dans la langue où elle a été créée |
| `--upscale N` / `--sharp N` | mise à l'échelle finale : 0 bilinéaire, 1 AMD FSR 1, 2 NVIDIA Image Scaling ; netteté 0 (maximale) à 4 (minimale) |
| `PBR_GXTHREAD=0` | rendu sur le fil du CPU émulé (déterminisme, diagnostic) |
| `PBR_TEVFLOAT=1` | ancien combineur TEV en flottants (le défaut calcule en entiers comme le matériel ; comparaison) |

Les valeurs par défaut viennent de `pbr-settings.cfg` (répertoire courant) ; les options ci-dessus les surchargent pour l'essai en cours.

## Menu en jeu

`F1` (ou Retour + Démarrer sur la manette 1) ouvre le menu, organisé en sections (Rendu / Affichage / Image / Son / Console Wii / Système / Actions) avec défilement : résolution interne, filtrage anisotrope, mise à l'échelle (FSR/NIS) et netteté, mise à l'échelle nette, plein écran, format d'affichage, synchro verticale, écran large, curseur Windows, limiteur 60 i/s, compteur d'images, luminosité/contraste/saturation/gamma, volume, son coupé, réverbération audio (à désactiver pour économiser du CPU), son/mon/langue/horloge de la console, priorité haute, pause hors de la fenêtre, capture d'écran, aide des commandes, réglages par défaut, reprendre, quitter. Le jeu est en pause tant que le menu est ouvert ; les changements sont appliqués immédiatement et enregistrés.

## Commandes

Souris : pointeur = viseur de la Wiimote, clic gauche = A, clic droit ou molette = B. Clavier : Entrée / Espace = A, Retour arrière / X = B, flèches ou ZQSD = croix, 1 / 2, + / - (ou P / M), Échap ou Tab = HOME. Manettes XInput 1 à 4 = joueurs 1 à 4 (stick droit = pointeur).

## Outils de diagnostic

Voir `docs/progress-static-recomp.md` : `--det` + `--auto` (scénarios reproductibles, `recomp/tools/regress.py`), `--hostprof`, build `--trace` (compteurs d'appels, crochets sur fonctions), `PBR_DUMPMEM`, `PBR_CFLAGS=-DPBR_VERTCHECK` (comparaison bit à bit du décodeur de sommets, hors mode emboss), `PBR_GXAUDIT=1` (fonctionnalités GX utilisées par le jeu), `PBR_ZLOG=1`, `PBR_FOGLOG=1`, `PBR_MENUSCRIPT=...` (essais automatiques du menu).

## Publication du dépôt

À publier : le code (`recomp/`, `launcher/`, `docs/`, `README.md`, `Lancer.bat`). À ne jamais publier : `build/` (code C et exécutables dérivés du disque), `game/` et `research/` (disque extrait, projet amont), `launcher/common-key.txt`, `pbr-settings.cfg`, les captures. Les miniatures 128x96 de `recomp/tools/refs/` sont des extraits d'écrans du jeu servant aux scénarios de test (`IMG` de `--auto`) : elles ne sont pas nécessaires aux utilisateurs ; les retirer du dépôt public (ou les régénérer avec `recomp/tools/mkref.py` depuis sa propre image) est préférable. `PBR-Launcher.exe` (exécutable Win32 natif MinGW embarquant CPython, construit par `launcher/package.py` : `python313.dll` à côté de l'exe, bibliothèques dans `runtime\`) ne contient rien du jeu et peut être joint à une publication ; construit ainsi, il n'est pas signalé par les antivirus heuristiques (faux positifs des packeurs auto-extractibles).
