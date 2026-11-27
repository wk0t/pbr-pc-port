"""Test différentiel du générateur : instructions entières exécutées en C (code généré) et par
une implémentation de référence indépendante écrite ici d'après le manuel PowerPC.

Usage : python -m recomp.difftest [--cases N]
"""
import argparse
import random
import struct
import subprocess
import sys
from pathlib import Path

from . import dol as D
from . import ppc
from .lift import Lifter

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "build" / "recomp" / "difftest"
M = 0xFFFFFFFF
REC = "<I32I32B3B2I"  # raw, r[32], cr[32], ca, so, pad, lr, ctr


def s32(x):
    x &= M
    return x - (1 << 32) if x >> 31 else x


def sext(x, bits):
    x &= (1 << bits) - 1
    return x - (1 << bits) if x >> (bits - 1) else x


def mask(mb, me):
    if mb <= me:
        return ((1 << (me - mb + 1)) - 1) << (31 - me)
    return M ^ (((1 << (mb - me - 1)) - 1) << (32 - mb))


def rotl(x, n):
    n &= 31
    return ((x << n) | (x >> (32 - n))) & M if n else x & M


def clz(x):
    return 32 - x.bit_length()


class St:
    def __init__(self, r, cr, ca, so, lr, ctr):
        self.r, self.cr, self.ca, self.so, self.lr, self.ctr = list(r), list(cr), ca, so, lr, ctr

    def cr0(self, v):
        v &= M
        s = s32(v)
        self.cr[0:4] = [int(s < 0), int(s > 0), int(s == 0), self.so]

    def setf(self, f, lt, gt, eq):
        self.cr[4 * f:4 * f + 4] = [int(lt), int(gt), int(eq), self.so]


def addc(st, a, b, cin):
    t = (a & M) + (b & M) + cin
    st.ca = t >> 32
    return t & M


def ref(raw, st):
    """Exécute `raw` sur St ; None si non couvert."""
    m = ppc.decode(raw)
    f = ppc.fields(raw)
    d, a, b, s = f["rD"], f["rA"], f["rB"], f["rS"]
    r = st.r
    rc = f["rc"]
    simm, uimm = f["simm"], f["uimm"]

    def put(reg, v, dorc=True):
        r[reg] = v & M
        if dorc and rc:
            st.cr0(v)

    if m == "addi":
        put(d, simm if a == 0 else r[a] + simm, False)
    elif m == "addis":
        put(d, (uimm << 16) if a == 0 else r[a] + (uimm << 16), False)
    elif m == "addic":
        put(d, addc(st, r[a], simm & M, 0), False)
    elif m == "addic.":
        v = addc(st, r[a], simm & M, 0); r[d] = v; st.cr0(v)
    elif m == "subfic":
        put(d, addc(st, ~r[a] & M, simm & M, 1), False)
    elif m == "mulli":
        put(d, s32(r[a]) * simm, False)
    elif m == "add":
        put(d, r[a] + r[b])
    elif m == "addc":
        put(d, addc(st, r[a], r[b], 0))
    elif m == "adde":
        put(d, addc(st, r[a], r[b], st.ca))
    elif m == "addze":
        put(d, addc(st, r[a], 0, st.ca))
    elif m == "addme":
        put(d, addc(st, r[a], M, st.ca))
    elif m == "subf":
        put(d, r[b] - r[a])
    elif m == "subfc":
        put(d, addc(st, ~r[a] & M, r[b], 1))
    elif m == "subfe":
        put(d, addc(st, ~r[a] & M, r[b], st.ca))
    elif m == "subfze":
        put(d, addc(st, ~r[a] & M, 0, st.ca))
    elif m == "subfme":
        put(d, addc(st, ~r[a] & M, M, st.ca))
    elif m == "neg":
        put(d, -r[a])
    elif m == "mullw":
        put(d, s32(r[a]) * s32(r[b]))
    elif m == "mulhw":
        put(d, (s32(r[a]) * s32(r[b])) >> 32)
    elif m == "mulhwu":
        put(d, (r[a] * r[b]) >> 32)
    elif m == "divw":
        if r[b] == 0 or (r[a] == 0x80000000 and r[b] == M):
            return None
        q = abs(s32(r[a])) // abs(s32(r[b]))
        put(d, q if (s32(r[a]) < 0) == (s32(r[b]) < 0) else -q)
    elif m == "divwu":
        if r[b] == 0:
            return None
        put(d, r[a] // r[b])
    elif m in ("and", "or", "xor", "nand", "nor", "eqv", "andc", "orc"):
        x, y = r[s], r[b]
        v = {"and": x & y, "or": x | y, "xor": x ^ y, "nand": ~(x & y), "nor": ~(x | y),
             "eqv": ~(x ^ y), "andc": x & ~y, "orc": x | ~y}[m]
        put(a, v)
    elif m == "ori":
        put(a, r[s] | uimm, False)
    elif m == "oris":
        put(a, r[s] | (uimm << 16), False)
    elif m == "xori":
        put(a, r[s] ^ uimm, False)
    elif m == "xoris":
        put(a, r[s] ^ (uimm << 16), False)
    elif m == "andi.":
        v = r[s] & uimm; r[a] = v; st.cr0(v)
    elif m == "andis.":
        v = r[s] & (uimm << 16); r[a] = v; st.cr0(v)
    elif m == "extsb":
        put(a, sext(r[s], 8))
    elif m == "extsh":
        put(a, sext(r[s], 16))
    elif m == "cntlzw":
        put(a, clz(r[s]))
    elif m == "slw":
        n = r[b] & 63
        put(a, 0 if n >= 32 else r[s] << n)
    elif m == "srw":
        n = r[b] & 63
        put(a, 0 if n >= 32 else r[s] >> n)
    elif m in ("sraw", "srawi"):
        n = (r[b] & 63) if m == "sraw" else f["sh"]
        sv = s32(r[s])
        if n >= 32:
            res = -1 if sv < 0 else 0
            st.ca = int(sv < 0)
        else:
            res = sv >> n
            st.ca = int(sv < 0 and (r[s] & ((1 << n) - 1)) != 0)
        put(a, res)
    elif m == "rlwinm":
        put(a, rotl(r[s], f["sh"]) & mask(f["mb"], f["me"]))
    elif m == "rlwnm":
        put(a, rotl(r[s], r[b] & 31) & mask(f["mb"], f["me"]))
    elif m == "rlwimi":
        mk = mask(f["mb"], f["me"])
        put(a, (rotl(r[s], f["sh"]) & mk) | (r[a] & ~mk))
    elif m == "cmp":
        x, y = s32(r[a]), s32(r[b]); st.setf(f["crfd"], x < y, x > y, x == y)
    elif m == "cmpl":
        x, y = r[a], r[b]; st.setf(f["crfd"], x < y, x > y, x == y)
    elif m == "cmpi":
        x, y = s32(r[a]), simm; st.setf(f["crfd"], x < y, x > y, x == y)
    elif m == "cmpli":
        x, y = r[a], uimm; st.setf(f["crfd"], x < y, x > y, x == y)
    elif m in ("crxor", "crand", "cror", "crnor", "crnand", "creqv", "crandc", "crorc"):
        bt, ba, bb = (raw >> 21) & 31, (raw >> 16) & 31, (raw >> 11) & 31
        x, y = st.cr[ba], st.cr[bb]
        v = {"crxor": x ^ y, "crand": x & y, "cror": x | y, "crnor": 1 - (x | y), "crnand": 1 - (x & y),
             "creqv": 1 - (x ^ y), "crandc": x & (1 - y), "crorc": x | (1 - y)}[m]
        st.cr[bt] = v
    elif m == "mcrf":
        st.cr[4 * f["crfd"]:4 * f["crfd"] + 4] = st.cr[4 * f["crfs"]:4 * f["crfs"] + 4]
    elif m == "mfcr":
        v = 0
        for bit in st.cr:
            v = (v << 1) | bit
        r[d] = v
    elif m == "mtcrf":
        for i in range(8):
            if f["crm"] & (0x80 >> i):
                for k in range(4):
                    st.cr[4 * i + k] = (r[s] >> (31 - (4 * i + k))) & 1
    elif m == "mfspr" and f["spr"] in (1, 8, 9):
        r[d] = {1: (st.so << 31) | (0 << 30) | (st.ca << 29), 8: st.lr, 9: st.ctr}[f["spr"]]
    elif m == "mtspr" and f["spr"] in (1, 8, 9):
        if f["spr"] == 1:
            st.so, st.ca = (r[s] >> 31) & 1, (r[s] >> 29) & 1
        elif f["spr"] == 8:
            st.lr = r[s]
        else:
            st.ctr = r[s]
    else:
        return None
    return st


MNEMS = ["addi", "addis", "addic", "addic.", "subfic", "mulli", "add", "addc", "adde", "addze", "addme", "subf", "subfc",
         "subfe", "subfze", "subfme", "neg", "mullw", "mulhw", "mulhwu", "divw", "divwu", "and", "or", "xor", "nand", "nor",
         "eqv", "andc", "orc", "ori", "oris", "xori", "xoris", "andi.", "andis.", "extsb", "extsh", "cntlzw", "slw", "srw",
         "sraw", "srawi", "rlwinm", "rlwnm", "rlwimi", "cmp", "cmpl", "cmpi", "cmpli", "crxor", "crand", "cror", "crnor",
         "crnand", "creqv", "crandc", "crorc", "mcrf", "mfcr", "mtcrf", "mfspr", "mtspr"]

# (primaire, xo, forme) pour fabriquer des encodages
ENC = {
    "addi": (14,), "addis": (15,), "addic": (12,), "addic.": (13,), "subfic": (8,), "mulli": (7,), "ori": (24,), "oris": (25,),
    "xori": (26,), "xoris": (27,), "andi.": (28,), "andis.": (29,), "cmpi": (11,), "cmpli": (10,),
    "rlwinm": (21,), "rlwimi": (20,), "rlwnm": (23,),
}
X31 = {"add": 266, "addc": 10, "adde": 138, "addze": 202, "addme": 234, "subf": 40, "subfc": 8, "subfe": 136, "subfze": 200,
       "subfme": 232, "neg": 104, "mullw": 235, "mulhw": 75, "mulhwu": 11, "divw": 491, "divwu": 459, "and": 28, "or": 444,
       "xor": 316, "nand": 476, "nor": 124, "eqv": 284, "andc": 60, "orc": 412, "extsb": 954, "extsh": 922, "cntlzw": 26,
       "slw": 24, "srw": 536, "sraw": 792, "srawi": 824, "cmp": 0, "cmpl": 32, "mfcr": 19, "mtcrf": 144, "mfspr": 339, "mtspr": 467}
X19 = {"crxor": 193, "crand": 257, "cror": 449, "crnor": 33, "crnand": 225, "creqv": 289, "crandc": 129, "crorc": 417, "mcrf": 0}


def encode(m, rnd):
    rd = rnd.randrange(32); ra = rnd.randrange(32); rb = rnd.randrange(32)
    rc = rnd.randrange(2)
    if m in ENC:
        op = ENC[m][0]
        if op in (20, 21, 23):
            sh_or_rb = rnd.randrange(32); mb = rnd.randrange(32); me = rnd.randrange(32)
            return (op << 26) | (rd << 21) | (ra << 16) | (sh_or_rb << 11) | (mb << 6) | (me << 1) | rc
        imm = rnd.choice([0, 1, 0x7FFF, 0x8000, 0xFFFF, 0xFFFE, rnd.randrange(65536)])
        crf = rnd.randrange(8)
        if m in ("cmpi", "cmpli"):
            return (op << 26) | (crf << 23) | (ra << 16) | imm
        return (op << 26) | (rd << 21) | (ra << 16) | imm
    if m in X31:
        xo = X31[m]
        if m in ("cmp", "cmpl"):
            return (31 << 26) | (rnd.randrange(8) << 23) | (ra << 16) | (rb << 11) | (xo << 1)
        if m == "mfcr":
            return (31 << 26) | (rd << 21) | (xo << 1)
        if m == "mtcrf":
            return (31 << 26) | (rd << 21) | (rnd.randrange(256) << 12) | (xo << 1)
        if m in ("mfspr", "mtspr"):
            spr = rnd.choice([1, 8, 9])
            return (31 << 26) | (rd << 21) | ((spr & 31) << 16) | ((spr >> 5) << 11) | (xo << 1)
        base = (31 << 26) | (rd << 21) | (ra << 16) | (rb << 11) | (xo << 1)
        return base | (rc if m not in ("mfcr",) else 0)
    if m in X19:
        bt, ba, bb = rnd.randrange(32), rnd.randrange(32), rnd.randrange(32)
        if m == "mcrf":
            return (19 << 26) | (rnd.randrange(8) << 23) | (rnd.randrange(8) << 18)
        return (19 << 26) | (bt << 21) | (ba << 16) | (bb << 11) | (X19[m] << 1)
    raise KeyError(m)


EDGE = [0, 1, 2, 31, 32, 33, 0x7FFFFFFF, 0x80000000, 0x80000001, M, M - 1, 0x0000FFFF, 0xFFFF0000, 0x55555555, 0xAAAAAAAA]


def rand_state(rnd):
    r = [rnd.choice(EDGE) if rnd.random() < 0.5 else rnd.getrandbits(32) for _ in range(32)]
    cr = [rnd.randrange(2) for _ in range(32)]
    return St(r, cr, rnd.randrange(2), rnd.randrange(2), rnd.getrandbits(32), rnd.getrandbits(32))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cases", type=int, default=150, help="cas par mnémonique")
    args = ap.parse_args()
    rnd = random.Random(12345)
    OUT.mkdir(parents=True, exist_ok=True)
    lifter = Lifter(D.Dol(), D.load_symbols())
    cases = []
    for m in MNEMS:
        n = 0
        tries = 0
        while n < args.cases and tries < args.cases * 20:
            tries += 1
            raw = encode(m, rnd)
            if ppc.decode(raw) != m:
                continue
            st = rand_state(rnd)
            exp = ref(raw, St(st.r, st.cr, st.ca, st.so, st.lr, st.ctr))
            if exp is None:
                continue
            cases.append((m, raw, st, exp))
            n += 1
    # fichiers de la boucle
    blob = bytearray()
    for _, raw, st, _ in cases:
        blob += struct.pack(REC, raw, *st.r, *st.cr, st.ca, st.so, 0, st.lr, st.ctr)
    (OUT / "cases.bin").write_bytes(bytes(blob))
    body = []
    for i, (m, raw, st, _) in enumerate(cases):
        lines, _ = lifter.insn(0x80000000, raw, m, 0x80000000, 0x80000004, [])
        body.append(f"  case {i}: {{ " + " ".join(lines) + " } break;")
    harness = r'''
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
typedef struct { uint32_t raw; uint32_t r[32]; uint8_t cr[32]; uint8_t ca, so, pad; uint32_t lr, ctr; } rec_t;
#pragma pack(pop)
int main(int argc, char** argv) {
  FILE* f = fopen(argv[1], "rb"); FILE* o = fopen(argv[2], "wb");
  rec_t rec; int k = 0;
  while (fread(&rec, sizeof rec, 1, f) == 1) {
    ppc_ctx c; memset(&c, 0, sizeof c);
    memcpy(c.r, rec.r, sizeof c.r); memcpy(c.cr, rec.cr, 32);
    c.xer_ca = rec.ca; c.xer_so = rec.so; c.lr = rec.lr; c.ctr = rec.ctr;
    run(k++, &c);
    memcpy(rec.r, c.r, sizeof c.r); memcpy(rec.cr, c.cr, 32);
    rec.ca = c.xer_ca; rec.so = c.xer_so; rec.lr = c.lr; rec.ctr = c.ctr;
    fwrite(&rec, sizeof rec, 1, o);
  }
  fclose(o); return 0;
}
'''
    (OUT / "harness.c").write_text(harness, encoding="utf-8")
    exe = OUT / "harness.exe"
    r = subprocess.run([r"C:\mingw64\bin\gcc.exe", "-O1", "-w", "-I", str(ROOT / "recomp" / "runtime"), str(OUT / "harness.c"), "-o", str(exe), "-lm"], capture_output=True, text=True)
    if r.returncode:
        print(r.stderr[-3000:]); return 2
    subprocess.run([str(exe), str(OUT / "cases.bin"), str(OUT / "out.bin")], check=True)
    out = (OUT / "out.bin").read_bytes()
    size = struct.calcsize(REC)
    bad = {}
    for i, (m, raw, st, exp) in enumerate(cases):
        rec = struct.unpack(REC, out[i * size:(i + 1) * size])
        got_r, got_cr, ca, so, _, lr, ctr = rec[1:33], rec[33:65], rec[65], rec[66], rec[67], rec[68], rec[69]
        want = (exp.r, exp.cr, exp.ca, exp.so, exp.lr, exp.ctr)
        have = (list(got_r), list(got_cr), ca, so, lr, ctr)
        if want != have:
            bad.setdefault(m, []).append((raw, st, want, have))
    print(f"{len(cases)} cas, {len(MNEMS)} mnemoniques")
    for m, lst in bad.items():
        raw, st, want, have = lst[0]
        diffs = [f"r{k}: attendu {want[0][k]:08X} obtenu {have[0][k]:08X}" for k in range(32) if want[0][k] != have[0][k]]
        cr = [k for k in range(32) if want[1][k] != have[1][k]]
        print(f"ECHEC {m}: {len(lst)} cas ; exemple raw={raw:08X} {diffs[:3]} cr_diff={cr[:6]} ca {want[2]}/{have[2]} lr {want[4]:08X}/{have[4]:08X} ctr {want[5]:08X}/{have[5]:08X}")
    print("tous les mnemoniques couverts concordent" if not bad else f"{len(bad)} mnemoniques en echec")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
