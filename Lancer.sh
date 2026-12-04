#!/usr/bin/env bash
# Lanceur Linux / macOS pour Pokemon Battle Revolution (recompilation statique v1.5.0)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"

PY="${PYTHON:-python3}"
if ! command -v "$PY" >/dev/null 2>&1; then
    echo "Erreur : python3 est introuvable. Installez Python 3.10+ (avec tkinter et SDL2)." >&2
    exit 1
fi

# Verification rapide de SDL2 (necessaire pour compiler/lancer sur Linux et macOS)
if ! command -v sdl2-config >/dev/null 2>&1 && ! pkg-config --exists sdl2 2>/dev/null; then
    echo "Note : bibliotheque de developpement SDL2 non detectee (sdl2-config / pkg-config)." >&2
    if [ "$(uname -s)" = "Darwin" ]; then
        echo "  macOS : brew install sdl2 python-tk" >&2
    else
        echo "  Ubuntu/Debian : sudo apt install libsdl2-dev libgl1-mesa-dev python3-tk gcc" >&2
        echo "  Arch Linux    : sudo pacman -S sdl2 tk gcc" >&2
        echo "  Fedora        : sudo dnf install SDL2-devel mesa-libGL-devel python3-tkinter gcc" >&2
    fi
fi

exec "$PY" "$ROOT/launcher/pbr_launcher.pyw" "$@"
