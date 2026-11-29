@echo off
rem Construit PBR-Launcher.exe (lanceur natif Win32 qui embarque CPython, voir launcher\launcher_main.c)
rem et le dossier runtime\ a cote (python313.dll a la racine, DLLs/Lib/Tcl-Tk dans runtime\).
rem PAS de PyInstaller : ses executables (meme chargeur recompile, meme en mode dossier) sont signales
rem par des antivirus heuristiques (faux positifs Bkav Pro / Panda). Un exe MinGW natif est propre.
rem Il faut un Python avec Tcl/Tk et les en-tetes (python.org ou Store) : definir PYTHON=chemin\python.exe
rem si "py" n'en a pas. MinGW-w64 (gcc + windres) est requis (PBR_GCC ou C:\mingw64).
if "%PYTHON%"=="" set PYTHON=py
cd /d "%~dp0\.."
"%PYTHON%" launcher\package.py
