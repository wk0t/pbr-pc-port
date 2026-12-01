# Guide du joueur

Ce guide couvre tout ce qu'il faut pour jouer : installation, premier lancement, chaque option du lanceur, menu en jeu, commandes, sauvegardes, mods et dépannage. Version anglaise : [`GUIDE.md`](GUIDE.md).

## 1. Ce qu'il faut

| Élément | Remarques |
| --- | --- |
| Windows 10 ou 11, 64 bits | Linux et macOS ne sont pas encore pris en charge. |
| Une carte graphique OpenGL 3.3 | N'importe quelle carte des dix dernières années. Mettez le pilote à jour ; la « Carte vidéo de base Microsoft » ne suffit pas. |
| MinGW-w64 GCC 13 ou plus récent | Compile le code du jeu sur votre PC. Le lanceur peut l'installer (WinLibs via `winget`) ou le trouver dans `C:\mingw64`, `C:\msys64\ucrt64`, `C:\w64devkit` ou le `PATH`. |
| Votre propre image du disque | *Pokémon Battle Revolution*, version européenne **RPBP01**, révision 0. ISO, RVZ, WIA, GCZ, WBFS ou dossier déjà extrait (`sys\` + `files\`). |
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

### Graphismes
| Option | Effet |
| --- | --- |
| Résolution interne | Rendu 3D de 1× à 8× la résolution de la Wii (de 480p à la 4K et au-delà). Plus haut = plus net, demande une carte plus puissante. |
| Filtrage anisotrope | Textures plus nettes vues de biais (2× à 16×). |
| Antialiasage (FXAA) | Lisse les contours du rendu 3D par filtre FXAA 3.11 sur luminance en sous-pixels (désactivé / activé / fort). |
| Mise à l'échelle | Agrandissement de l'image vers la fenêtre : bilinéaire, AMD FSR 1 ou NVIDIA Image Scaling (NIS). FSR/NIS n'agissent que si la fenêtre est plus grande que la résolution interne. DLSS est impossible (API propriétaire, pas d'OpenGL). |
| Netteté (FSR / NIS) | Force de la passe d'affinage. |
| Taille de la fenêtre | Taille de la fenêtre en mode fenêtré : préréglages ou largeur × hauteur personnalisée. |
| Format d'affichage | Format conservé (bandes noires), étiré, ou pixels entiers (640 ou 854 × 480·k, image nette). |
| Plein écran | Plein écran sans bordure ; F11 ou Alt+Entrée en jeu. |
| Écran large 16:9 | Mode large natif du jeu, comme une Wii réglée en 16:9 (pris en compte au lancement). |
| Synchronisation verticale | Supprime les déchirures et cale directement la cadence 60 Hz sur le VSync sur écran 60 Hz (repli automatique si désactivé par le pilote). |
| Limiter à 60 images/s | La logique du jeu tourne à 60 Hz ; décocher accélère tout le jeu (plus rapide, pas plus fluide). |
| Afficher le compteur d'images | Images par seconde dans un coin. |

### Image
Luminosité, contraste, saturation et gamma (100 % = image d'origine), appliqués en passe finale. **Mise à l'échelle nette** montre les pixels du rendu interne sans lissage (idéal avec « pixels entiers »). **Image d'origine** remet les quatre curseurs à 100 %.

### Son
Volume, coupure du son et réverbération du jeu.

### Console Wii
Ce que le jeu lit dans les paramètres système de la Wii au démarrage : **langue** (anglais, allemand, français, espagnol, italien, néerlandais), **son** (mono, stéréo, surround) et **date et heure** (horloge du PC, ou date fixe `JJ/MM/AAAA HH:MM`, années 2000 à 2035, pour les événements datés). Choisissez la langue dans laquelle votre sauvegarde a été créée.

### Commandes
Résumé des commandes clavier, souris et manette (section 7).

### Sauvegardes
Copie datée de votre sauvegarde en zip, restauration d'une copie, ou importation d'un dossier de sauvegarde Dolphin. Une copie datée est toujours faite avant un remplacement (`build\recomp\save-backups\`).

- **Importation Nintendo DS** (`--ds-save`) : sélectionnez une sauvegarde Gen 4 de 512 Ko `.sav` ou `.dsv` DeSmuME (Diamant, Perle, Platine, Or HeartGold, Argent SoulSilver), puis lancez le jeu et ouvrez **Stock → Copier des Pokémon** pour importer nativement votre équipe et vos 18 boîtes PC.

### Avancé
| Option | Effet |
| --- | --- |
| Fil de rendu dédié | Rendu sur un second fil (recommandé sur processeur multicœur). |
| Priorité haute | Moins de saccades quand d'autres programmes tournent. |
| Pause hors de la fenêtre | Le jeu se met en pause (avec un message) quand vous passez à une autre fenêtre. |
| Réduire le lanceur | Cache le lanceur pendant la partie. |
| Dossier des sauvegardes / Vider le cache de shaders / Réglages par défaut | Boutons d'entretien. |
| Réseau PC-à-PC (Wi-Fi LAN / UDP) | Active l'émulation CWF Nintendo en UDP (`--net`, `--net-port`, `--net-peer IP[:PORT]`) : découverte automatique sur le réseau local ou en multi-instances (`27900–27907`), ou connexion directe vers une adresse IP/VPN distante. |
| Mods | Remplacement et extraction de textures (section 9) ; un dossier de packs personnalisé peut être réglé (vide = `mods\textures`). |
| Outils | Chemins de DolphinTool (seulement pour extraire les images RVZ/WIA/GCZ) et de gcc, et installation de gcc. |
| Lancement | Arguments supplémentaires pour le jeu (ex. `--uncapped`) ; **Voir la ligne de commande** l'affiche. |
| À propos | Version, licence et dépôt. |

## 6. Menu en jeu (F1)

F1 (ou Back + Start à la manette) ouvre un menu sur le jeu en pause, organisé en sections (Rendu / Affichage / Image / Son / Console Wii / Système / Actions) avec défilement : résolution, filtrage, mise à l'échelle, netteté, mise à l'échelle nette, antialiasage FXAA, plein écran, format d'affichage, synchronisation verticale, écran large, curseur Windows, limite à 60 images/s, compteur d'images, **luminosité, contraste, saturation, gamma**, volume, son coupé, réverbération, son de la console, langue et horloge de la console, priorité, pause hors de la fenêtre, puis capture d'écran, aide, réglages par défaut, reprendre et quitter. Tout s'applique immédiatement et est enregistré dans `pbr-settings.cfg`, partagé avec le lanceur.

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

Jeu en ligne (la Connexion Wi-Fi Nintendo est fermée), liaison avec une Nintendo DS, et portraits de Lucas et Aurore sur les cartes de combat (ces modèles ne peuvent être mis sur une carte que par triche ; le jeu original n'a pas de pose de portrait pour eux). Voir [`STATUS.md`](STATUS.md).
