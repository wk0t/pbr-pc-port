"""Exécute le jeu en mode déterministe avec un scénario (appuis et trajectoire du pointeur) et produit une planche-contact des captures.

Usage : python recomp/tools/scn.py SCENARIO.txt FRAMES [PAS_CAPTURE] [PREMIERE_CAPTURE]
  SCENARIO.txt : lignes "PRESS=..." et "PATH=..." (format de --press et --path), # = commentaire.
  Les captures et la planche sont écrites dans build/recomp/scn/ (non versionné)."""
import glob
import os
import subprocess
import sys

from PIL import Image

root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def read_scn(path):
    press = pathw = ""
    for line in open(path, encoding="utf8"):
        line = line.strip()
        if line.startswith("PRESS="):
            press = line[6:]
        elif line.startswith("PATH="):
            pathw = line[5:]
    return press, pathw


def main():
    scn = sys.argv[1]
    frames = int(sys.argv[2])
    step = int(sys.argv[3]) if len(sys.argv) > 3 else 200
    first = int(sys.argv[4]) if len(sys.argv) > 4 else 0
    out = os.path.join(root, "build", "recomp", "scn")
    os.makedirs(out, exist_ok=True)
    for f in glob.glob(os.path.join(out, "s*.bmp")):
        os.remove(f)
    exe = os.environ.get("PBR_EXE") or os.path.join(root, "build", "recomp", "pbr_recomp.exe")
    if os.path.basename(scn).startswith("auto"):      # scénario réactif (--auto)
        inp = ["--auto", scn]
    else:
        press, pathw = read_scn(scn)
        inp = ["--press", press, "--path", pathw]
    extra = os.environ.get("PBR_SCN_ARGS", "").split()   # options supplémentaires du jeu (ex. --wide)
    cmd = [exe, "--det", "--hidden", "--mute"] + extra + inp + ["--shot-every", str(step), out,
           "--shot", str(frames), os.path.join(out, "final.bmp"), "--exit-after-shot"]
    with open(os.path.join(out, "run.log"), "w", encoding="utf8") as lg:
        subprocess.run(cmd, cwd=root, stdout=lg, stderr=subprocess.STDOUT)
    files = sorted(f for f in glob.glob(os.path.join(out, "s*.bmp")) if int(os.path.basename(f)[1:-4]) >= first)
    cols, w, h = 5, 256, 192
    rows = max(1, (len(files) + cols - 1) // cols)
    sheet = Image.new("RGB", (w * cols, h * rows))
    for i, f in enumerate(files):
        sheet.paste(Image.open(f).convert("RGB").resize((w, h)), ((i % cols) * w, (i // cols) * h))
    sheet.save(os.path.join(out, "sheet.png"))
    print(len(files), "captures :", [os.path.basename(f)[1:-4] for f in files][:3], "...", [os.path.basename(f)[1:-4] for f in files][-1:])


main()
