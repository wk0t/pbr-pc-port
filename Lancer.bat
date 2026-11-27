@echo off
rem Ouvre le lanceur : PBR-Launcher.exe s'il existe, sinon Python 3 avec Tcl/Tk (python.org).
cd /d "%~dp0"
if exist PBR-Launcher.exe (
    start "" PBR-Launcher.exe
    exit /b
)
where pythonw >nul 2>nul && (
    start "" pythonw launcher\pbr_launcher.pyw
    exit /b
)
where py >nul 2>nul && (
    start "" py -3w launcher\pbr_launcher.pyw
    exit /b
)
echo Python 3 avec Tcl/Tk est requis : https://www.python.org/downloads/
pause
