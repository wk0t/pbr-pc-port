"""Jalon 1 : toutes les instructions des 13 890 fonctions du DOL se décodent-elles ?

Usage : python -m recomp.coverage
"""
import collections
import hashlib
import sys

from . import dol as D
from . import ppc


def main():
    d = D.Dol()
    sha = hashlib.sha1(d.data).hexdigest()
    print("sha1 main.dol:", sha, "OK" if sha == D.EXPECTED_SHA1 else "DIFFERENT")
    fns = D.functions(D.load_symbols())
    print("fonctions (symbols.txt):", len(fns))
    hist = collections.Counter()
    bad = []
    total = 0
    for addr, size, name in fns:
        for a in range(addr, addr + size, 4):
            raw = d.word(a)
            m = ppc.decode(raw)
            total += 1
            if m is None:
                bad.append((a, raw, name))
            else:
                hist[m] += 1
    print("instructions:", total, "non décodées:", len(bad))
    for a, raw, name in bad[:20]:
        print(f"  {a:#010x} {raw:08x} dans {name}")
    print("mnémoniques distincts:", len(hist))
    print(", ".join(f"{k}={v}" for k, v in hist.most_common()))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
