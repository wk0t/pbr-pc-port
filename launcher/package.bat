@echo off
rem Construit PBR-Launcher.exe (lanceur graphique autonome, sans Python) avec PyInstaller : pip install pyinstaller
rem Il faut un Python avec Tcl/Tk (python.org) : definir PYTHON=chemin\vers\python.exe si "python" n'en a pas.
rem L'executable ne contient AUCUN contenu du jeu. Il doit rester a la racine du projet, a cote des dossiers recomp\ et launcher\
rem (le code C du jeu est genere et compile sur la machine de l'utilisateur, a partir de son image de disque).
if "%PYTHON%"=="" set PYTHON=python
cd /d "%~dp0\.."
"%PYTHON%" -m PyInstaller --noconfirm --onefile --windowed --name PBR-Launcher --icon "%CD%\launcher\assets\pbr.ico" --paths . --paths launcher --collect-submodules recomp --hidden-import wiidisc --distpath dist --workpath build\pyi --specpath build\pyi launcher\pbr_launcher.pyw
if errorlevel 1 exit /b 1
move /y dist\PBR-Launcher.exe PBR-Launcher.exe
rmdir dist 2>nul
echo PBR-Launcher.exe pret a la racine du projet.
