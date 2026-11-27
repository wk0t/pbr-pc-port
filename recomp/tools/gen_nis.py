"""Génère recomp/runtime/nis_glsl.h depuis NIS_Config.h (NVIDIA Image Scaling SDK v1.0.3, licence MIT).
Usage : python gen_nis.py NIS_Config.h sortie.h
Seules les tables de coefficients (6 premiers coefficients sur 8, ceux que NVScaler lit) sont reprises ; le shader est écrit à la main
dans nis_shader.glsl (portage en fragment shader GLSL 3.30 de NVScaler, NIS_Scaler.h)."""
import re, sys, os

cfg = open(sys.argv[1], encoding="utf-8").read()
here = os.path.dirname(os.path.abspath(__file__))
shader = open(os.path.join(here, "nis_shader.glsl"), encoding="utf-8").read()

def table(name):
    m = re.search(r"constexpr float " + name + r"\[kPhaseCount\]\[kFilterSize\] = \{(.*?)\};", cfg, re.S)
    rows = re.findall(r"\{([^{}]*)\}", m.group(1))
    out = []
    for r in rows:
        vals = [v.strip() for v in r.split(",") if v.strip()]
        assert len(vals) == 8, (name, vals)
        out.append(vals[:6])
    assert len(out) == 64, name
    return out

sc, us = table("coef_scale"), table("coef_usm")
lic = open(sys.argv[1], encoding="utf-8").read().split("//---")[0]  # en-tête de licence MIT de NVIDIA
o = []
o.append("/* NVIDIA Image Scaling (NIS) v1.0.3, porté en fragment shader GLSL 3.30 pour le moteur de rendu du portage.")
o.append(" * Source : NVIDIAGameWorks/NVIDIAImageScaling (NIS/NIS_Scaler.h, NIS/NIS_Config.h), licence MIT ci-dessous, conservée.")
o.append(" * Fichier généré par recomp/tools/gen_nis.py : ne pas modifier à la main. */")
o.append("/*")
for line in lic.strip().splitlines():
    o.append(" * " + line.lstrip("/").strip())
o.append(" */")
o.append("#pragma once")
def emit(n, t):
    o.append("static const float %s[64][6] = {" % n)
    for r in t:
        o.append("    { " + ", ".join(v if v.endswith("f") else v + "f" for v in r) + " },")
    o.append("};")
emit("NIS_COEF_SCALE", sc)
emit("NIS_COEF_USM", us)
o.append("static const char* NIS_SCALER_FS =")
for line in shader.splitlines():
    o.append('"' + line.replace("\\", "\\\\").replace('"', '\\"') + '\\n"')
o.append(";")
open(sys.argv[2], "w", encoding="utf-8", newline="\n").write("\n".join(o) + "\n")
print("ok", sys.argv[2])
