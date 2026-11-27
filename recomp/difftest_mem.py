"""Test différentiel : chargements/rangements et virgule flottante (référence Python indépendante).

Usage : python -m recomp.difftest_mem [--cases N]
"""
import argparse
import math
import random
import struct
import subprocess
import sys
from fractions import Fraction

from . import dol as D
from . import ppc
from .difftest import M, OUT, ROOT, s32
from .lift import Lifter

WIN = 0x80100000          # fenêtre mémoire testée
WSIZE = 0x400
REC = f"<I32I32Q32dd{WSIZE}s"  # raw, r[32], f[32] bits, ps1[32] (double), pad, mémoire
REC = f"<I32I32Q32d{WSIZE}s"


def f32(x):
    try:
        return struct.unpack("<f", struct.pack("<f", x))[0]
    except OverflowError:
        return math.copysign(math.inf, x)


def bits(d):
    return struct.unpack("<Q", struct.pack("<d", d))[0]


def dbl(b):
    return struct.unpack("<d", struct.pack("<Q", b & 0xFFFFFFFFFFFFFFFF))[0]


class Mem:
    def __init__(self, data):
        self.b = bytearray(data)

    def rd(self, a, n):
        o = a - WIN
        if o < 0 or o + n > WSIZE:
            raise IndexError
        return int.from_bytes(self.b[o:o + n], "big")

    def wr(self, a, n, v):
        o = a - WIN
        if o < 0 or o + n > WSIZE:
            raise IndexError
        self.b[o:o + n] = (v & ((1 << (8 * n)) - 1)).to_bytes(n, "big")


def sx(v, n):
    return v - (1 << n) if v >> (n - 1) else v


def ref(raw, r, fb, p1, mem):
    m = ppc.decode(raw)
    f = ppc.fields(raw)
    d, a, b, s, simm = f["rD"], f["rA"], f["rB"], f["rS"], f["simm"]
    try:
        def ea_d(up=False):
            return ((r[a] if (a or up) else 0) + simm) & M

        def ea_x(up=False):
            return ((r[a] if (a or up) else 0) + r[b]) & M

        sizes = {"lwz": 4, "lbz": 1, "lhz": 2, "lha": 2}
        if m in ("lwz", "lbz", "lhz", "lha", "lwzu", "lbzu", "lhzu", "lhau"):
            up = m.endswith("u"); base = m[:-1] if up else m
            ea = ea_d(up); v = mem.rd(ea, sizes[base])
            r[d] = sx(v, 16) & M if base == "lha" else v
            if up: r[a] = ea
        elif m in ("lwzx", "lbzx", "lhzx", "lhax", "lwzux", "lbzux", "lhzux", "lhaux"):
            up = m.endswith("ux"); base = m[:-2] if up else m[:-1]
            ea = ea_x(up); v = mem.rd(ea, sizes[base])
            r[d] = sx(v, 16) & M if base == "lha" else v
            if up: r[a] = ea
        elif m in ("stw", "stb", "sth", "stwu", "stbu", "sthu"):
            up = m.endswith("u"); base = (m[:-1] if up else m)[2:]
            ea = ea_d(up); mem.wr(ea, {"w": 4, "b": 1, "h": 2}[base], r[s])
            if up: r[a] = ea
        elif m in ("stwx", "stbx", "sthx", "stwux", "stbux", "sthux"):
            up = m.endswith("ux"); base = (m[:-2] if up else m[:-1])[2:]
            ea = ea_x(up); mem.wr(ea, {"w": 4, "b": 1, "h": 2}[base], r[s])
            if up: r[a] = ea
        elif m == "lwbrx":
            r[d] = int.from_bytes(mem.rd(ea_x(), 4).to_bytes(4, "big"), "little")
        elif m == "lhbrx":
            r[d] = int.from_bytes(mem.rd(ea_x(), 2).to_bytes(2, "big"), "little")
        elif m == "stwbrx":
            mem.wr(ea_x(), 4, int.from_bytes((r[s] & M).to_bytes(4, "big"), "little"))
        elif m == "sthbrx":
            mem.wr(ea_x(), 2, int.from_bytes((r[s] & 0xFFFF).to_bytes(2, "big"), "little"))
        elif m == "lmw":
            ea = ea_d()
            for i in range(d, 32): r[i] = mem.rd(ea, 4); ea += 4
        elif m == "stmw":
            ea = ea_d()
            for i in range(s, 32): mem.wr(ea, 4, r[i]); ea += 4
        elif m in ("lfs", "lfsu", "lfsx", "lfsux"):
            up = m.endswith("u") or m.endswith("ux")
            ea = ea_x(up) if m.endswith("x") or m.endswith("ux") else ea_d(up)
            v = struct.unpack(">f", mem.rd(ea, 4).to_bytes(4, "big"))[0]
            fb[d] = bits(v); p1[d] = v
            if up: r[a] = ea
        elif m in ("lfd", "lfdu", "lfdx", "lfdux"):
            up = m.endswith("u") or m.endswith("ux")
            ea = ea_x(up) if m.endswith("x") or m.endswith("ux") else ea_d(up)
            fb[d] = mem.rd(ea, 8)
            if up: r[a] = ea
        elif m in ("stfs", "stfsu", "stfsx", "stfsux"):
            up = m.endswith("u") or m.endswith("ux")
            ea = ea_x(up) if m.endswith("x") or m.endswith("ux") else ea_d(up)
            mem.wr(ea, 4, int.from_bytes(struct.pack(">f", f32(dbl(fb[s]))), "big"))
            if up: r[a] = ea
        elif m in ("stfd", "stfdu", "stfdx", "stfdux"):
            up = m.endswith("u") or m.endswith("ux")
            ea = ea_x(up) if m.endswith("x") or m.endswith("ux") else ea_d(up)
            mem.wr(ea, 8, fb[s])
            if up: r[a] = ea
        elif m in ("fadd", "fsub", "fmul", "fdiv", "fadds", "fsubs", "fmuls", "fdivs"):
            x, y, c = dbl(fb[a]), dbl(fb[b]), dbl(fb[f["rC"]])
            base = m.rstrip("s") if m.endswith("s") and m != "fsub" else m
            base = m[:-1] if m.endswith("s") else m
            try:
                if base == "fadd": v = x + y
                elif base == "fsub": v = x - y
                elif base == "fmul": v = x * c
                else: v = x / y
            except ZeroDivisionError:
                return None
            if math.isnan(v) or math.isnan(x) or math.isnan(y) or math.isnan(c): return None
            if m.endswith("s"):
                v = f32(v); fb[d] = bits(v); p1[d] = v
            else:
                fb[d] = bits(v)
        elif m in ("fmadd", "fmsub", "fnmadd", "fnmsub", "fmadds", "fmsubs", "fnmadds", "fnmsubs"):
            x, y, c = dbl(fb[a]), dbl(fb[b]), dbl(fb[f["rC"]])
            if any(math.isnan(t) or math.isinf(t) for t in (x, y, c)): return None
            ex = Fraction(x) * Fraction(c)
            ex = ex + Fraction(y) if m.rstrip("s") in ("fmadd", "fnmadd") else ex - Fraction(y)
            if m.rstrip("s") in ("fnmadd", "fnmsub"): ex = -ex
            try: v = float(ex)
            except OverflowError: return None
            if m.endswith("s"):
                v = f32(v); fb[d] = bits(v); p1[d] = v
            else:
                fb[d] = bits(v)
        elif m in ("fneg", "fabs", "fnabs", "fmr"):
            x = fb[b]
            fb[d] = {"fneg": x ^ (1 << 63), "fabs": x & ~(1 << 63), "fnabs": x | (1 << 63), "fmr": x}[m]
        elif m == "frsp":
            x = dbl(fb[b])
            if math.isnan(x): return None
            fb[d] = bits(f32(x))
        elif m in ("fctiw", "fctiwz"):
            x = dbl(fb[b])
            if math.isnan(x) or math.isinf(x): return None
            if m == "fctiwz": v = int(x)
            else: v = round(x)  # arrondi pair
            v = max(-(1 << 31), min((1 << 31) - 1, v))
            fb[d] = 0xFFF8000000000000 | (v & M)
        elif m == "fsel":
            x, y, c = dbl(fb[a]), dbl(fb[b]), dbl(fb[f["rC"]])
            if math.isnan(x): return None
            fb[d] = fb[f["rC"]] if x >= 0 else fb[b]
        else:
            return None
    except IndexError:
        return None
    return True


MN = ["lwz", "lbz", "lhz", "lha", "lwzu", "lbzu", "lhzu", "lhau", "lwzx", "lbzx", "lhzx", "lhax", "lwzux", "lbzux", "lhzux", "lhaux",
      "stw", "stb", "sth", "stwu", "stbu", "sthu", "stwx", "stbx", "sthx", "stwux", "stbux", "sthux", "lwbrx", "lhbrx", "stwbrx",
      "sthbrx", "lmw", "stmw", "lfs", "lfsu", "lfsx", "lfsux", "lfd", "lfdu", "lfdx", "lfdux", "stfs", "stfsu", "stfsx", "stfsux",
      "stfd", "stfdu", "stfdx", "stfdux", "fadd", "fsub", "fmul", "fdiv", "fadds", "fsubs", "fmuls", "fdivs", "fmadd", "fmsub",
      "fnmadd", "fnmsub", "fmadds", "fmsubs", "fnmadds", "fnmsubs", "fneg", "fabs", "fnabs", "fmr", "frsp", "fctiw", "fctiwz", "fsel"]

OP = {"lwz": 32, "lwzu": 33, "lbz": 34, "lbzu": 35, "stw": 36, "stwu": 37, "stb": 38, "stbu": 39, "lhz": 40, "lhzu": 41, "lha": 42,
      "lhau": 43, "sth": 44, "sthu": 45, "lmw": 46, "stmw": 47, "lfs": 48, "lfsu": 49, "lfd": 50, "lfdu": 51, "stfs": 52,
      "stfsu": 53, "stfd": 54, "stfdu": 55}
X31 = {"lwzx": 23, "lbzx": 87, "lhzx": 279, "lhax": 343, "lwzux": 55, "lbzux": 119, "lhzux": 311, "lhaux": 375, "stwx": 151,
       "stbx": 215, "sthx": 407, "stwux": 183, "stbux": 247, "sthux": 439, "lwbrx": 534, "lhbrx": 790, "stwbrx": 662,
       "sthbrx": 918, "lfsx": 535, "lfsux": 567, "lfdx": 599, "lfdux": 631, "stfsx": 663, "stfsux": 695, "stfdx": 727, "stfdux": 759}
FP63 = {"fadd": 21, "fsub": 20, "fmul": 25, "fdiv": 18, "fmadd": 29, "fmsub": 28, "fnmadd": 31, "fnmsub": 30, "fsel": 23}
FP59 = {"fadds": 21, "fsubs": 20, "fmuls": 25, "fdivs": 18, "fmadds": 29, "fmsubs": 28, "fnmadds": 31, "fnmsubs": 30}
FP63X = {"fneg": 40, "fabs": 264, "fnabs": 136, "fmr": 72, "frsp": 12, "fctiw": 14, "fctiwz": 15}


def encode(m, rnd):
    rd, ra, rb, rcc = rnd.randrange(32), rnd.randrange(32), rnd.randrange(32), rnd.randrange(32)
    if m in OP:
        disp = rnd.choice(range(-64, 64, 1)) & 0xFFFF
        if m in ("lmw", "stmw"):
            rd = rnd.randrange(24, 32)
        return (OP[m] << 26) | (rd << 21) | (ra << 16) | disp
    if m in X31:
        return (31 << 26) | (rd << 21) | (ra << 16) | (rb << 11) | (X31[m] << 1)
    if m in FP63:
        return (63 << 26) | (rd << 21) | (ra << 16) | (rb << 11) | (rcc << 6) | (FP63[m] << 1)
    if m in FP59:
        return (59 << 26) | (rd << 21) | (ra << 16) | (rb << 11) | (rcc << 6) | (FP59[m] << 1)
    return (63 << 26) | (rd << 21) | (rb << 11) | (FP63X[m] << 1)


def rand_f(rnd):
    c = rnd.random()
    if c < 0.15: return rnd.choice([0.0, -0.0, 1.0, -1.0, 0.5, 2.5, 1e-310, 3.4e38, 1e300])
    if c < 0.6: return rnd.uniform(-1000, 1000)
    return struct.unpack("<d", struct.pack("<Q", rnd.getrandbits(64)))[0] if rnd.random() < 0.3 else rnd.uniform(-1e6, 1e6) * 10 ** rnd.randint(-8, 8)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cases", type=int, default=120)
    args = ap.parse_args()
    rnd = random.Random(777)
    OUT.mkdir(parents=True, exist_ok=True)
    lifter = Lifter(D.Dol(), D.load_symbols())
    cases = []
    for m in MN:
        n = tries = 0
        while n < args.cases and tries < args.cases * 40:
            tries += 1
            raw = encode(m, rnd)
            if ppc.decode(raw) != m:
                continue
            r = [rnd.choice([0, 1, M, 0x80000000, rnd.getrandbits(32)]) for _ in range(32)]
            for i in range(32):
                if rnd.random() < 0.5:
                    r[i] = WIN + 0x100 + rnd.randrange(-0x60, 0x60) * 1
            fb = [bits(rand_f(rnd)) for _ in range(32)]
            p1 = [f32(rand_f(rnd)) for _ in range(32)]
            mem0 = bytes(rnd.getrandbits(8) for _ in range(WSIZE))
            er, efb, ep1, emem = list(r), list(fb), list(p1), Mem(mem0)
            if ref(raw, er, efb, ep1, emem) is None:
                continue
            cases.append((m, raw, r, fb, p1, mem0, er, efb, ep1, emem.b))
            n += 1
    blob = bytearray()
    for c in cases:
        blob += struct.pack(REC, c[1], *c[2], *c[3], *c[4], c[5])
    (OUT / "mcases.bin").write_bytes(bytes(blob))
    body = []
    for i, c in enumerate(cases):
        lines, _ = lifter.insn(0x80000000, c[1], c[0], 0x80000000, 0x80000004, [])
        body.append(f"  case {i}: {{ " + " ".join(lines) + " } break;")
    harness = r'''
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppc.h"
uint8_t* ppc_mem;
void ppc_call_addr(ppc_ctx* c, uint32_t a) { (void)c; (void)a; abort(); }
void ppc_jump_addr(ppc_ctx* c, uint32_t a) { (void)c; (void)a; abort(); }
void ppc_syscall(ppc_ctx* c) { (void)c; }
void ppc_unimplemented(ppc_ctx* c, uint32_t a, uint32_t r) { (void)c; (void)a; (void)r; abort(); }
void ppc_stub(ppc_ctx* c, const char* n) { (void)c; (void)n; }
void ppc_watch(ppc_ctx* c, uint32_t a, int e) { (void)c; (void)a; (void)e; }
void gx_wgpipe(uint64_t v, int s) { (void)v; (void)s; }
uint64_t ppc_timebase(void) { return 0; }
static void run(int k, ppc_ctx* c) {
  switch (k) {
''' + "\n".join(body) + r'''
  default: abort();
  }
}
#pragma pack(push,1)
typedef struct { uint32_t raw; uint32_t r[32]; uint64_t f[32]; double p1[32]; uint8_t mem[''' + str(WSIZE) + r''']; } rec_t;
#pragma pack(pop)
int main(int argc, char** argv) {
  ppc_mem = VirtualAlloc(NULL, 0x20000000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  FILE* f = fopen(argv[1], "rb"); FILE* o = fopen(argv[2], "wb");
  rec_t rec; int k = 0;
  while (fread(&rec, sizeof rec, 1, f) == 1) {
    ppc_ctx c; memset(&c, 0, sizeof c);
    memcpy(c.r, rec.r, sizeof c.r);
    for (int i = 0; i < 32; i++) { c.f[i].u = rec.f[i]; c.ps1[i] = rec.p1[i]; }
    memcpy(PPC_MEM(0x80100000u), rec.mem, sizeof rec.mem);
    run(k++, &c);
    memcpy(rec.r, c.r, sizeof c.r);
    for (int i = 0; i < 32; i++) { rec.f[i] = c.f[i].u; rec.p1[i] = c.ps1[i]; }
    memcpy(rec.mem, PPC_MEM(0x80100000u), sizeof rec.mem);
    fwrite(&rec, sizeof rec, 1, o);
  }
  fclose(o); return 0;
}
'''
    (OUT / "mharness.c").write_text(harness, encoding="utf-8")
    exe = OUT / "mharness.exe"
    rr = subprocess.run([r"C:\mingw64\bin\gcc.exe", "-O1", "-w", "-I", str(ROOT / "recomp" / "runtime"), str(OUT / "mharness.c"), "-o", str(exe), "-lm"], capture_output=True, text=True)
    if rr.returncode:
        print(rr.stderr[-3000:]); return 2
    subprocess.run([str(exe), str(OUT / "mcases.bin"), str(OUT / "mout.bin")], check=True)
    out = (OUT / "mout.bin").read_bytes()
    size = struct.calcsize(REC)
    bad = {}
    for i, c in enumerate(cases):
        rec = struct.unpack(REC, out[i * size:(i + 1) * size])
        gr, gf, gp, gm = rec[1:33], rec[33:65], rec[65:97], rec[97]
        m, raw, _, _, _, _, er, efb, ep1, emem = c
        errs = []
        for k in range(32):
            if gr[k] != er[k]: errs.append(f"r{k} {er[k]:08X}/{gr[k]:08X}")
            ok = gf[k] == efb[k] or (math.isnan(dbl(gf[k])) and math.isnan(dbl(efb[k])))
            if not ok: errs.append(f"f{k} {efb[k]:016X}/{gf[k]:016X}")
        if bytes(gm) != bytes(emem): errs.append("memoire")
        if errs: bad.setdefault(m, []).append((raw, errs))
    print(f"{len(cases)} cas, {len(MN)} mnemoniques")
    for m, lst in bad.items():
        print(f"ECHEC {m}: {len(lst)} cas ; ex raw={lst[0][0]:08X} {lst[0][1][:3]}")
    print("tous concordent" if not bad else f"{len(bad)} mnemoniques en echec")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
