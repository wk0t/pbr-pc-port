"""Résout des adresses en noms de fonctions : python -m recomp.sym 80006124 8026B49C ..."""
import bisect
import sys

from . import dol as D


def main():
    fns = D.functions(D.load_symbols())
    starts = [f[0] for f in fns]
    for a in sys.argv[1:]:
        v = int(a, 16)
        i = bisect.bisect_right(starts, v) - 1
        if i >= 0 and v < fns[i][0] + fns[i][1]:
            print(f"{v:08X}  {fns[i][2]} +{v - fns[i][0]:#x}")
        else:
            print(f"{v:08X}  ?")


if __name__ == "__main__":
    main()
