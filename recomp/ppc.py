"""Décodeur PowerPC 750CL (Broadway) : mnémonique de base + champs bruts.

Les drapeaux Rc / OE / LK / AA restent dans le mot brut ; le générateur C les lit.
Retourne None pour un mot non décodable (donnée dans une zone de code, par exemple).
"""

# opcode primaire -> mnémonique direct (formes D, I, B, M, DS)
PRIMARY = {
    3: "twi", 7: "mulli", 8: "subfic", 10: "cmpli", 11: "cmpi", 12: "addic", 13: "addic.",
    14: "addi", 15: "addis", 16: "bc", 17: "sc", 18: "b",
    20: "rlwimi", 21: "rlwinm", 23: "rlwnm",
    24: "ori", 25: "oris", 26: "xori", 27: "xoris", 28: "andi.", 29: "andis.",
    32: "lwz", 33: "lwzu", 34: "lbz", 35: "lbzu", 36: "stw", 37: "stwu", 38: "stb", 39: "stbu",
    40: "lhz", 41: "lhzu", 42: "lha", 43: "lhau", 44: "sth", 45: "sthu", 46: "lmw", 47: "stmw",
    48: "lfs", 49: "lfsu", 50: "lfd", 51: "lfdu", 52: "stfs", 53: "stfsu", 54: "stfd", 55: "stfdu",
    56: "psq_l", 57: "psq_lu", 60: "psq_st", 61: "psq_stu",
}

OP19 = {0: "mcrf", 16: "bclr", 50: "rfi", 33: "crnor", 129: "crandc", 150: "isync", 193: "crxor",
        225: "crnand", 257: "crand", 289: "creqv", 417: "crorc", 449: "cror", 528: "bcctr"}

# opcode 31 : champ XO sur 10 bits (OE masqué pour les formes arithmétiques)
OP31 = {
    0: "cmp", 4: "tw", 8: "subfc", 10: "addc", 11: "mulhwu", 19: "mfcr", 20: "lwarx", 23: "lwzx",
    24: "slw", 26: "cntlzw", 28: "and", 32: "cmpl", 40: "subf", 54: "dcbst", 55: "lwzux", 60: "andc",
    75: "mulhw", 83: "mfmsr", 86: "dcbf", 87: "lbzx", 104: "neg", 119: "lbzux", 124: "nor",
    136: "subfe", 138: "adde", 144: "mtcrf", 146: "mtmsr", 150: "stwcx.", 151: "stwx", 183: "stwux",
    200: "subfze", 202: "addze", 210: "mtsr", 215: "stbx", 232: "subfme", 234: "addme", 235: "mullw",
    242: "mtsrin", 246: "dcbtst", 247: "stbux", 266: "add", 278: "dcbt", 279: "lhzx", 284: "eqv",
    306: "tlbie", 310: "eciwx", 311: "lhzux", 316: "xor", 339: "mfspr", 343: "lhax", 371: "mftb",
    375: "lhaux", 407: "sthx", 412: "orc", 438: "ecowx", 439: "sthux", 444: "or", 459: "divwu",
    467: "mtspr", 470: "dcbi", 476: "nand", 491: "divw", 512: "mcrxr", 533: "lswx", 534: "lwbrx",
    535: "lfsx", 536: "srw", 566: "tlbsync", 567: "lfsux", 595: "mfsr", 597: "lswi", 598: "sync",
    599: "lfdx", 631: "lfdux", 659: "mfsrin", 661: "stswx", 662: "stwbrx", 663: "stfsx",
    695: "stfsux", 725: "stswi", 727: "stfdx", 759: "stfdux", 790: "lhbrx", 792: "sraw",
    824: "srawi", 854: "eieio", 918: "sthbrx", 922: "extsh", 954: "extsb", 982: "icbi",
    983: "stfiwx", 1014: "dcbz",
}
OE_BASES = {"subfc", "addc", "subf", "neg", "subfe", "adde", "subfze", "addze", "subfme", "addme",
            "mullw", "add", "divwu", "divw"}

OP59 = {18: "fdivs", 20: "fsubs", 21: "fadds", 24: "fres", 25: "fmuls", 28: "fmsubs",
        29: "fmadds", 30: "fnmsubs", 31: "fnmadds"}
OP63_5 = {18: "fdiv", 20: "fsub", 21: "fadd", 23: "fsel", 25: "fmul", 26: "frsqrte", 28: "fmsub",
          29: "fmadd", 30: "fnmsub", 31: "fnmadd"}
OP63_10 = {0: "fcmpu", 12: "frsp", 14: "fctiw", 15: "fctiwz", 32: "fcmpo", 38: "mtfsb1", 40: "fneg",
           64: "mcrfs", 70: "mtfsb0", 72: "fmr", 134: "mtfsfi", 136: "fnabs", 264: "fabs",
           583: "mffs", 711: "mtfsf"}

OP4_5 = {10: "ps_sum0", 11: "ps_sum1", 12: "ps_muls0", 13: "ps_muls1", 14: "ps_madds0",
         15: "ps_madds1", 18: "ps_div", 20: "ps_sub", 21: "ps_add", 23: "ps_sel", 24: "ps_res",
         25: "ps_mul", 26: "ps_rsqrte", 28: "ps_msub", 29: "ps_madd", 30: "ps_nmsub", 31: "ps_nmadd"}
OP4_10 = {0: "ps_cmpu0", 6: "psq_lx", 7: "psq_stx", 32: "ps_cmpo0", 38: "psq_lux", 39: "psq_stux",
          40: "ps_neg", 64: "ps_cmpu1", 72: "ps_mr", 96: "ps_cmpo1", 136: "ps_nabs",
          264: "ps_abs", 528: "ps_merge00", 560: "ps_merge01", 592: "ps_merge10",
          624: "ps_merge11", 1014: "dcbz_l"}


def decode(raw):
    op = raw >> 26
    if op in PRIMARY:
        return PRIMARY[op]
    xo10 = (raw >> 1) & 0x3FF
    if op == 19:
        return OP19.get(xo10)
    if op == 31:
        name = OP31.get(xo10)
        if name is None:
            name = OP31.get(xo10 & 0x1FF)  # OE=1
            if name in OE_BASES:
                return name
            return None
        return name
    if op == 59:
        return OP59.get((raw >> 1) & 0x1F)
    if op == 63:
        n = OP63_5.get((raw >> 1) & 0x1F)
        return n if n else OP63_10.get(xo10)
    if op == 4:
        n = OP4_5.get((raw >> 1) & 0x1F)
        return n if n else OP4_10.get(xo10)
    return None


def fields(raw):
    """Champs communs, extraits une fois."""
    s16 = raw & 0xFFFF
    return {
        "rD": (raw >> 21) & 31, "rS": (raw >> 21) & 31, "rA": (raw >> 16) & 31, "rB": (raw >> 11) & 31,
        "rC": (raw >> 6) & 31,
        "uimm": s16, "simm": s16 - 0x10000 if s16 & 0x8000 else s16,
        "rc": raw & 1, "oe": (raw >> 10) & 1, "lk": raw & 1, "aa": (raw >> 1) & 1,
        "sh": (raw >> 11) & 31, "mb": (raw >> 6) & 31, "me": (raw >> 1) & 31,
        "bo": (raw >> 21) & 31, "bi": (raw >> 16) & 31,
        "crfd": (raw >> 23) & 7, "crfs": (raw >> 18) & 7, "l": (raw >> 21) & 1,
        "spr": ((raw >> 16) & 31) | (((raw >> 11) & 31) << 5),
        "crm": (raw >> 12) & 0xFF,
    }
