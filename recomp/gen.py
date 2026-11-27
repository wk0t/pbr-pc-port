"""Génère le C recompilé de main.dol dans build/recomp/gen.

Usage : python -m recomp.gen [--out DIR] [--per-file N] [--only 0xADDR]
Les fichiers générés contiennent du code dérivé du programme du jeu de l'utilisateur :
ils restent dans build/ (ignoré par Git) et ne sont jamais distribués.
"""
import argparse
import json
import re
import sys
import time
from pathlib import Path

from . import dol as D
from .lift import Lifter, fn_name

ROOT = Path(__file__).resolve().parent.parent


def load_overrides(symbols):
    """addr -> ("impl", Nom) | ("stub", Nom), d'après recomp/hle.txt et les macros HLE(Nom)."""
    impl = set()
    for f in (ROOT / "recomp" / "runtime").glob("hle_*.c"):
        impl.update(re.findall(r"^HLE\((\w+)\)", f.read_text(encoding="utf-8"), re.M))
    stub_res, keep = [], set()
    for line in (ROOT / "recomp" / "hle.txt").read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line.startswith("stub-re:"):
            stub_res.append(re.compile(line.split(":", 1)[1].strip()))
        elif line.startswith("keep:"):
            keep.update(line.split(":", 1)[1].split())
    out = {}
    fn_addrs = {s.address for s in symbols if s.attrs.get("type") == "function"}
    for line in (ROOT / "recomp" / "hle.txt").read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line.startswith("addr:"):   # addr: 0xADRESSE NomHLE  (fonction sans nom dans symbols.txt)
            a, n = line.split(":", 1)[1].split()
            if int(a, 16) in fn_addrs:
                out[int(a, 16)] = ("impl", n)
    for s in symbols:
        if s.attrs.get("type") != "function" or "size" not in s.attrs:
            continue
        if s.name in impl:
            out[s.address] = ("impl", s.name)
        elif s.name not in keep and any(r.search(s.name) for r in stub_res):
            out[s.address] = ("stub", s.name)
    missing = {n for n in impl if not any(v[1] == n for v in out.values())}
    if missing:
        print("HLE sans fonction correspondante dans symbols.txt:", sorted(missing))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(ROOT / "build" / "recomp" / "gen"))
    ap.add_argument("--dol", default=str(D.DEFAULT_DOL), help="main.dol du disque extrait de l'utilisateur")
    ap.add_argument("--symbols", default=str(D.DEFAULT_SYMBOLS), help="symbols.txt du projet de decompilation amont (RPBP01)")
    ap.add_argument("--per-file", type=int, default=120)
    ap.add_argument("--watch", default="", help="adresses hex de fonctions dont on journalise entrees/sorties")
    ap.add_argument("--raw", action="store_true", help="avec --only : ignorer les remplacements HLE")
    ap.add_argument("--only", help="adresse hexadécimale d'une seule fonction (affichage)")
    args = ap.parse_args()

    d = D.Dol(args.dol)
    syms = D.load_symbols(args.symbols)
    overrides = load_overrides(syms)
    lifter = Lifter(d, syms, overrides)
    for line in (ROOT / "recomp" / "hle.txt").read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line.startswith("entry-hook:"):   # entry-hook: 0xADRESSE nom_du_crochet : int nom(ppc_ctx*) appele a l'entree de la fonction (non nul = corps saute)
            a, n = line.split(":", 1)[1].split()
            lifter.hooks[int(a, 16)] = n
    lifter.watch = {int(x, 16) for x in args.watch.split(",") if x}
    addrs = sorted(lifter.fns)

    if args.only:
        if args.raw:
            lifter.overrides = {}
        sys.stdout.write(lifter.lift(int(args.only, 16)))
        return 0

    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    t0 = time.time()

    def write_if_changed(path, text):
        if path.exists() and path.read_text(encoding="utf-8") == text:
            return
        path.write_text(text, encoding="utf-8")

    protos = []
    parts = []
    chunk, size, index = [], 0, 0

    def flush():
        nonlocal chunk, size, index
        if chunk:
            write_if_changed(out / f"part_{index:03d}.c", '#include "ppc.h"\n#include "fns.h"\n\n' + "\n".join(chunk))
            parts.append(f"part_{index:03d}.c")
            index += 1
            chunk, size = [], 0

    for addr in addrs:
        protos.append(f"void {fn_name(addr)}(ppc_ctx* c);")
        chunk.append(lifter.lift(addr))
        size += 1
        if size >= args.per_file:
            flush()
    flush()
    write_if_changed(out / "fns.h", '#include "ppc.h"\n' + "\n".join(protos) + "\n")
    rows = ",\n".join(f"  {{0x{a:08X}u, {fn_name(a)}}}" for a in addrs)
    write_if_changed(out / "table.c",
        '#include "ppc.h"\n#include "fns.h"\n#include <stddef.h>\n'
        "const struct { uint32_t addr; ppc_fn fn; } ppc_fn_list[] = {\n" + rows + "\n};\n"
        f"const size_t ppc_fn_count = {len(addrs)};\n")
    parts.append("table.c")
    write_if_changed(out / "sources.txt", "\n".join(parts) + "\n")
    stats = dict(lifter.stats)
    (out / "stats.json").write_text(json.dumps(stats, indent=1, sort_keys=True), encoding="utf-8")
    bad = {k: v for k, v in stats.items() if k.startswith(("unhandled", "unimplemented", "undecoded", "oe_used", "fp_rc", "call_unknown", "call_outside", "bctr_", "bl_local", "absolute"))}
    print(f"{len(addrs)} fonctions, {sum(v for k, v in stats.items() if k not in bad and isinstance(v, int))} instructions traduites, {len(parts)} fichiers, {time.time() - t0:.1f}s")
    print("points d'attention:", json.dumps(bad, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
