# Portage Android (NDK + SDL2 + OpenGL ES 3.2) — Experimental

> **Statut de verification** : ce projet Android a ete ecrit et verifie statiquement dans la base de code v1.5.0, mais **n'a pas ete compile ni execute sur un appareil Android physique** depuis la machine de developpement Windows (sans NDK/SDK local).

## Pre-requis

- Android Studio (ou Android SDK + NDK `26.3+` + CMake `3.22.1+`)
- Sources officielles de **SDL2 2.30+** (a decompresser dans un dossier local, ex. `SDL2_DIR=/chemin/vers/SDL2-2.30.8`)
- Les fichiers C recompiles (`build/recomp/gen/part_*.c` et `table.c`) generes sur PC a partir de **votre propre disque** europeen `RPBP01` (`python3 -m recomp.gen`).

## Compilation de l'APK

1. Generez le C sur PC depuis votre disque :
   ```bash
   python3 -m recomp.gen --dol path/to/RPBP01/sys/main.dol --symbols symbols/RPBP01.txt
   ```
2. Copiez les sources Java de SDL2 (`$SDL2_DIR/android-project/app/src/main/java/org/libsdl`) dans `android/app/src/main/java/`.
3. Compilez l'APK :
   ```bash
   cd android
   SDL2_DIR=/chemin/vers/SDL2-2.30.8 ./gradlew assembleRelease
   ```

## Installation des fichiers de votre disque sur le telephone

Aucun fichier du jeu n'est inclus dans l'APK. Copiez votre dossier extrait `RPBP01/` (contenant `sys/main.dol` et `files/`) dans :

```text
/Android/data/com.wk0t.pbr/files/RPBP01/
```

## Controles Android

- **Ecran tactile** : glisser pour deplacer le pointeur Wiimote IR ; boutons tactiles semi-transparents (Croix, A, B, 1, 2, -, HOME, +, menu F1).
- **Manettes Bluetooth / USB-C** : prise en charge native SDL2 GameController (Xbox, DualSense, Switch Pro, Backbone, Gamesir).
