"""Test de régression déterministe : rejoue le scénario réactif (--det --auto) jusqu'à l'image 31 000 et compare le SHA-256 des captures
(images 28 000 à 30 500, pas de 500) à recomp/tools/golden.json. Le jeu étant déterministe en --det, toute différence signale un changement de
comportement du rendu, du planificateur ou du code recompilé.

Usage : python recomp/tools/regress.py            (compare ; code de sortie 1 si différence)
        python recomp/tools/regress.py --update   (réécrit golden.json avec l'état actuel)
        --wide : même essai en écran large 16:9 (auto_battle_wide.txt, références refs/wide/, golden_wide.json)
Durée : ~15 minutes. Prérequis : build/recomp/pbr_recomp.exe (variante de base) et le disque extrait de l'utilisateur."""
import glob
import hashlib
import json
import os
import subprocess
import sys

root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WIDE = "--wide" in sys.argv
golden_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "golden_wide.json" if WIDE else "golden.json")
out = os.path.join(root, "build", "recomp", "scn")


def main():
    env = dict(os.environ, PBR_SHOTFROM="28000", PBR_SCN_ARGS="--wide" if WIDE else "")
    scen = "auto_battle_wide.txt" if WIDE else "auto_battle.txt"
    r = subprocess.run([sys.executable, os.path.join(root, "recomp", "tools", "scn.py"), os.path.join(root, "recomp", "tools", scen), "31000", "500", "28000"], cwd=root, env=env)
    if r.returncode:
        print("échec de l'exécution du scénario")
        return 2
    now = {}
    for f in sorted(glob.glob(os.path.join(out, "s*.bmp"))):
        n = int(os.path.basename(f)[1:-4])
        if n >= 28000:
            now[str(n)] = hashlib.sha256(open(f, "rb").read()).hexdigest()
    if "--update" in sys.argv:
        json.dump(now, open(golden_path, "w"), indent=1)
        print(os.path.basename(golden_path), "mis à jour :", len(now), "captures")
        return 0
    gold = json.load(open(golden_path))
    bad = [k for k in gold if now.get(k) != gold[k]]
    print("captures comparées :", len(gold), "| différences :", bad if bad else "aucune")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
