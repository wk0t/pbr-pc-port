# Guide du joueur

Ce guide couvre tout ce qu'il faut pour jouer : installation, premier lancement, chaque option du lanceur, menu en jeu, commandes, sauvegardes, mods et dépannage. Version anglaise : [`GUIDE.md`](GUIDE.md).

## 1. Ce qu'il faut

| Élément | Remarques |
| --- | --- |
| Windows 10 ou 11, 64 bits | Linux et macOS ne sont pas encore pris en charge. |
| Une carte graphique OpenGL 3.3 | N'importe quelle carte des dix dernières années. Mettez le pilote à jour ; la « Carte vidéo de base Microsoft » ne suffit pas. |
| MinGW-w64 GCC 13 ou plus récent | Téléchargé automatiquement par le lanceur si absent, ou détecté dans `C:\mingw64`, `C:\msys64\ucrt64`, `C:\w64devkit` ou le `PATH`. |
| Votre propre image du disque | *Pokémon Battle Revolution*, version européenne **RPBP01**, révision 0. `.iso`, `.rvz`, `.wia`, `.gcz`, `.wbfs`, `.ciso` ou dossier extrait (`sys\` + `files\`). Extracteur (`nodtool`) téléchargé automatiquement si nécessaire. |
| Environ 3 Go libres | Code C généré, objets et exécutable. |

Rien du jeu n'est distribué : le lanceur lit *votre* `main.dol`, le traduit en C et le compile sur votre machine.

## 2. Installation

1. Téléchargez `pbr-pc-port-<version>-Windows-x64.zip` sur la page [Releases](https://github.com/wk0t/pbr-pc-port/releases).
2. Décompressez-le dans un dossier au chemin court, par exemple `C:\Jeux\pbr-pc-port`.
3. Double-cliquez sur **`PBR-Launcher.exe`** (ou `Lancer.bat`). Laissez l'exe dans ce dossier, à côté de `python313.dll`, `runtime\` (Python embarqué : `DLLs\`, `Lib\`, données Tcl/Tk), `recomp\` et `launcher\`.

Depuis les sources : installez Python 3.10+ depuis python.org et lancez `python launcher\pbr_launcher.pyw`.

## 3. Premier lancement : préparer le jeu

Onglet **Jeu** :

1. Cliquez sur **Image…** (fichier du disque) ou **Dossier…** (dossier extrait) et choisissez votre disque.
2. Cliquez sur **Préparer le jeu**. Le lanceur :
   - extrait le disque si besoin (un dossier extrait est utilisé sur place) ;
   - télécharge `symbols.txt` du projet de décompilation (noms de fonctions seulement, empreinte vérifiée) ;
   - génère le code C à partir de votre `main.dol` ;
   - compile deux variantes : une de base et une AVX2 (utilisée automatiquement si votre processeur la prend en charge).
3. Les lignes d'état passent au vert (l'en-tête affiche une pastille d'état). La première préparation prend environ 10 minutes ; les étapes terminées sont sautées ensuite. **Vérifier le disque** revérifie le disque extrait (`sys\main.dol`, révision), **Ouvrir le dossier extrait** l'ouvre.

Facultatif : **Optimisation guidée par profil**, environ 35 minutes une seule fois, environ 6 % de calcul en moins.

## 4. Jouer

Cliquez sur **JOUER**. Le lanceur se réduit pendant la partie (désactivable dans **Avancé**). Fermez la fenêtre du jeu ou faites Alt+F4 pour quitter ; vos réglages sont enregistrés.

## 5. Options du lanceur

### Graphismes & FPS
| Option | Effet |
| --- | --- |
| Préréglages rapides (Accueil) | 4 profils en un clic : **Performance APU**, **Équilibré 1080p**, **Qualité 1440p** et **Ultra 4K**. |
| Résolution interne | Rendu 3D de 1× à 8× la résolution Wii (480p jusqu'à 4K+). |
| Antialiasage matériel (MSAA) | MSAA matériel OpenGL (`2x`, `4x`, `8x`) sur la scène 3D (EFB). |
| Upscaler GPU | 6 algorithmes sur tous les GPU OpenGL 3.3 : Bilinéaire, **AMD FSR 1**, **NVIDIA NIS**, **AMD FidelityFX CAS**, **Qualcomm Snapdragon GSR v1**, **Temporal Super Resolution (TSR)**. NVIDIA DLSS n'est pas disponible sous OpenGL (API D3D11/D3D12/Vulkan uniquement). |
| Post-antialiasage | **FXAA 3.11** (standard / fort) ou **SMAA** (haute qualité). |
| Filtrage anisotrope | Textures plus nettes vues de biais (`2x` à `16x`). |
| Occlusion ambiante (SSAO) | Ombres de contact depuis le tampon de profondeur (`Subtil` / `Moyen`). |
| Cadence d'affichage cible & Flux optique > 60 FPS | Déverrouille l'affichage à **90 / 120 / 144 / 165 / 240 / Auto écran / Illimité** par **génération d'images par flux optique GPU** tout en gardant la logique Wii et l'audio à 60 Hz exacts. |
| Affichage performances (F3) | Masqué, Compact ou **HUD Télémétrie complète** (FPS présentés, logique Wii, MSAA, Upscaler, temps GPU). |
| Fenêtre / Format / Plein écran / 16:9 / V-Sync | Taille personnalisable, format conservé / étiré / pixels entiers, plein écran sans bordure (`F11`), 16:9 natif Wii. |

### Image & Couleurs
Luminosité, contraste, saturation, **vibrance intelligente** et gamma (100 % = d'origine), **Tone Mapping** (ACES Filmic, Reinhard HDR, Pokétopia vif), **filtre rétro CRT / Scanlines** et mise à l'échelle nette.

### Son & Console Wii
Volume, muet, réverbération, sortie Mono/Stéréo/Surround, langue Wii, date/horloge, **vibrations manette (XInput Rumble)** et curseur Windows.

### Mods & Textures
Gestionnaire complet : packs de textures Dolphin (`mods\textures\`) **et archives `.otr` / `.o2r` / `.zip`** (`mods\`), installation en un clic, activation/désactivation par pack et extraction PNG (`mods\dump\`).

### Sauvegardes & DS
Copie datée, restauration, import Dolphin, plus **Importation Nintendo DS Gen 4** (`.sav` / `.dsv` 512 Ko Diamant / Perle / Platine / HeartGold / SoulSilver) avec **inspecteur en direct** (jeu, slot A/B, ID dresseur, équipe et boîtes).

### Wi-Fi LAN & Outils
Multijoueur PC-à-PC en UDP (`--net`, IP LAN affichée, modes Hôte / 2e fenêtre locale / VPN), benchmark 15 s, visionneuse de journaux intégrée, thème Sombre/Clair et langue FR/EN.

## 6. Raccourcis en jeu

- **F1** (ou Back + Start) : menu réglages complet en direct (`pbr-settings.cfg`)
- **F2** : avance rapide **2×**
- **F3** : basculer le **HUD Télémétrie** (Masqué → Compact → Complet)
- **F11 / Alt+Entrée** : plein écran sans bordure
- **F12** : capture d'écran PNG instantanée dans `screenshots/`

## 7. Commandes

| Action | Souris / clavier | Manette (toute manette Windows ; mapping dans `pbr-padmap.cfg`, onglet Manettes du lanceur) |
| --- | --- | --- |
| Pointeur (Wiimote) | souris | stick droit |
| A | clic gauche, Entrée, Espace | A, gâchette droite |
| B | clic droit ou molette cliquée, Retour arrière, X, C | B, gâchette gauche |
| Croix | flèches, ZQSD / WASD, molette (haut/bas) | croix |
| + / − | + / − (ou P / M) | Start / Back |
| 1 / 2 | 1 / 2 | X / Y |
| HOME | Échap, Tab | Guide |
| Menu des réglages | F1 | Back + Start |
| Plein écran | F11, Alt+Entrée | — |
| Quitter | Alt+F4 | — |

Le jeu dessine son propre pointeur Poké Ball ; le curseur Windows est caché au-dessus du jeu (option « Curseur Windows » du menu F1 pour l'afficher).

## 8. Sauvegardes

La sauvegarde se trouve dans `build\recomp\nand\GeniusPbr\PbrSaveData` avec `build\recomp\nand\banner.bin`, les mêmes fichiers qu'une sauvegarde Wii ou Dolphin de la version européenne (Dolphin : `Wii\title\00010000\52504250\data\`). Utilisez l'onglet **Sauvegardes** du lanceur pour importer ou copier. Réglez la langue de la console sur celle de la sauvegarde, sinon le jeu peut la refuser.

## 9. Mods : packs de textures

Le portage charge des textures de remplacement nommées comme les **packs de textures Dolphin** : les packs HD existants pour Pokémon Battle Revolution (version européenne) s'utilisent tels quels.

- Placez les fichiers PNG dans `mods\textures\` (sous-dossiers acceptés). **Avancé → Dossier des mods** l'ouvre.
- Noms : `tex1_<largeur>x<hauteur>[_m]_<empreinte>[_<empreinte palette>|_$]_<format>.png`. Le remplacement peut être plus grand que l'original (HD).
- Pour créer votre pack, cochez **Extraire les textures du jeu** (Avancé) : chaque texture distincte est enregistrée dans `mods\dump\` avec le bon nom pendant la partie. Modifiez une copie et placez-la dans `mods\textures\`.
- Décochez **Activer les mods** pour jouer avec les textures d'origine.

Pas encore pris en charge : fichiers de mipmaps séparés (`_mip1`… ; les mipmaps sont générés), fichiers DDS, shaders personnalisés, correctifs de code. Le projet ne fournit aucune texture.

## 10. Dépannage

| Symptôme | Que faire |
| --- | --- |
| « OpenGL 3.3 indisponible » | Installez le pilote de la carte graphique ; branchez l'écran sur la carte dédiée ; évitez le Bureau à distance. |
| DLL introuvable (0xC0000135) | Supprimez `build\recomp\pbr_recomp*.exe` puis relancez **Préparer le jeu**. |
| Instruction non prise en charge (0xC000001D) | Supprimez `build\recomp\pbr_recomp_v3.exe` ; la variante de base est utilisée. |
| Le jeu affiche « Pause » | L'option « Pause hors de la fenêtre » est active : cliquez dans la fenêtre du jeu. |
| Sauvegarde non proposée à l'écran titre | Réglez la langue de la console sur celle de la sauvegarde. |
| Saccade à la première apparition d'un effet | Les shaders sont compilés une fois puis gardés en cache ; les parties suivantes sont fluides. **Vider le cache de shaders** seulement après un changement de pilote. |
| L'antivirus signale `PBR-Launcher.exe` | `PBR-Launcher.exe` est un exécutable Win32 natif ordinaire (MinGW, `launcher/launcher_main.c`) qui embarque CPython (`python313.dll` à côté de l'exe, bibliothèque standard et extensions dans `runtime\`) ; ce n'est pas un packeur auto-extractible, ce que les moteurs heuristiques signalent d'habitude. L'empreinte SHA-256 du zip est donnée sur la page de la release pour vérifier le téléchargement. Si l'antivirus insiste, lancez `Lancer.bat` (Python 3.10+ python.org requis) : même lanceur, depuis les sources. |
| Autre problème | Ouvrez le **Journal** (`launcher\pbr-recomp.log` ; parties précédentes : `.1.log`, `.2.log`) et joignez-le à un ticket GitHub. Un chien de garde écrit l'état de tous les fils du jeu dans le journal si le jeu s'arrête 5 secondes. |

## 11. Ce qui n'est pas disponible

Serveurs officiels Nintendo Wi-Fi Connection (fermés ; remplacés par le multijoueur PC-à-PC UDP), liaison radio directe avec une console Nintendo DS physique (remplacée par l'importation de sauvegardes `.sav`/`.dsv` Gen 4), NVIDIA DLSS (API D3D11/D3D12/Vulkan incompatible OpenGL 3.3 ; remplacé par FSR 1, NIS, CAS, SGSR v1 et Temporal TSR), et portraits de Lucas et Aurore sur les cartes de combat. Voir [`STATUS.md`](STATUS.md).
