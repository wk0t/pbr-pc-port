"""Diagnostics du recompilateur : cibles d'appel inconnues, bl locaux, bctr dynamiques."""
import bisect
import collections

from . import dol as D
from . import ppc
from .lift import Lifter


def main():
    d = D.Dol()
    syms = D.load_symbols()
    lf = Lifter(d, syms)
    starts = sorted(lf.fns)
    allsyms = sorted((s.address, s.name, s.attrs.get("type", "?")) for s in syms)
    addrs = [a for a, _, _ in allsyms]

    def near(t):
        i = bisect.bisect_right(addrs, t) - 1
        return allsyms[i] if i >= 0 else None

    unknown = collections.Counter()
    unknown_from = collections.defaultdict(list)
    local_bl = []
    dyn = []
    for fa in starts:
        size, name = lf.fns[fa]
        hi = fa + size
        tables = [t for t in lf.jump_tables if fa <= t[1][0] < hi]
        for pc in range(fa, hi, 4):
            w = d.word(pc)
            m = ppc.decode(w)
            if m in ("b", "bc") and (w & 1) and not (w >> 1) & 1:
                t = lf._target(w, pc, m)
                if fa <= t < hi:
                    if t != pc + 4:
                        local_bl.append((pc, name, t))
                elif t not in lf.fns:
                    unknown[t] += 1
                    unknown_from[t].append(name)
            if m == "b" and not w & 1:
                t = lf._target(w, pc, m)
                if not fa <= t < hi and t not in lf.fns:
                    unknown[t] += 1
                    unknown_from[t].append(name)
            if m == "bcctr" and not w & 1 and not tables:
                dyn.append((pc, name))
    print("cibles inconnues distinctes:", len(unknown), "appels:", sum(unknown.values()))
    for t, n in unknown.most_common(25):
        sec = d.section_at(t)
        print(f"  {t:#010x} x{n} section={'text' + str(sec.index) if sec else 'HORS-DOL'} proche={near(t)} depuis={unknown_from[t][:2]}")
    print("bl vers etiquette locale:", len(local_bl))
    for pc, name, t in local_bl[:15]:
        print(f"  {pc:#010x} {name} -> {t:#010x}")
    print("bctr sans table:", len(dyn))
    for pc, name in dyn[:20]:
        print(f"  {pc:#010x} {name}")


if __name__ == "__main__":
    main()
