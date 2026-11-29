@echo off
rem Construit PBR-Launcher.exe (lanceur graphique autonome, sans Python) avec PyInstaller : pip install pyinstaller
rem Il faut un Python avec Tcl/Tk (python.org) : definir PYTHON=chemin\vers\python.exe si "python" n'en a pas.
rem L'executable ne contient AUCUN contenu du jeu. Il doit rester a la racine du projet, a cote des dossiers recomp\ et launcher\
rem (le code C du jeu est genere et compile sur la machine de l'utilisateur, a partir de son image de disque).
rem Faux positifs antivirus : le chargeur precompile de PyInstaller et le mode --onefile (auto-extraction dans %%TEMP%%)
rem sont signales par des moteurs heuristiques. Pour une release : PyInstaller dont le chargeur a ete recompile depuis
rem les sources (bootloader : python waf all --gcc --target-arch=64bit, puis pip install du dossier source), mode
rem --onedir (dossier runtime\ a cote de l'exe), sans UPX, avec informations de version.
if "%PYTHON%"=="" set PYTHON=python
cd /d "%~dp0\.."
"%PYTHON%" -m PyInstaller --noconfirm --onedir --windowed --noupx --name PBR-Launcher --contents-directory runtime --icon "%CD%\launcher\assets\pbr.ico" --version-file "%CD%\launcher\version_info.txt" --paths . --paths launcher --collect-submodules recomp --hidden-import wiidisc --distpath build\pyi\dist --workpath build\pyi --specpath build\pyi launcher\pbr_launcher.pyw
if errorlevel 1 exit /b 1
if exist runtime rmdir /s /q runtime
move /y build\pyi\dist\PBR-Launcher\PBR-Launcher.exe PBR-Launcher.exe
move build\pyi\dist\PBR-Launcher\runtime runtime
rmdir /s /q build\pyi\dist
echo PBR-Launcher.exe et runtime\ prets a la racine du projet.
