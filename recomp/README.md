# recomp : recompilation statique de main.dol (Pokémon Battle Revolution, RPBP01)

Voir `docs/progress-static-recomp.md` pour la méthode, les preuves, les limites et les étapes suivantes.

Prérequis locaux : le DOL extrait (`research/extracted/RPBP01/sys/main.dol`, SHA-1 `ffcd539d239722b8bb27e45c9ad4aacc818c8933`), `research/pbr-decomp/config/RPBP01/symbols.txt`, MinGW-w64 dans `C:\mingw64`, Python 3.11.

```powershell
python -m recomp.coverage
python -m recomp.gen
python -m recomp.build --trace
build\recomp\pbr_recomp_trace.exe --watchdog 20
```

Le code généré et les exécutables restent dans `build/` (ignoré par Git).
