"""Générateur PowerPC 750CL -> C. Une fonction C par fonction du jeu (symbols.txt).

Chaque instruction produit quelques lignes C qui opèrent sur ppc_ctx (voir runtime/ppc.h).
Les accès aux registres passent par les macros R()/F()/FU()/P1() pour pouvoir changer
la représentation (variables locales) sans toucher aux règles de traduction.
"""
import bisect
import collections

from . import ppc
from .ppc import fields

M32 = 0xFFFFFFFF


def hx(v):
    return f"0x{v & M32:X}u"


def fn_name(addr):
    return f"fn_{addr:08X}"


class Lifter:
    def __init__(self, dol, symbols, overrides=None):
        self.dol = dol
        self.fns = {}
        for s in symbols:
            if s.attrs.get("type") == "function" and "size" in s.attrs:
                self.fns[s.address] = (int(s.attrs["size"], 16), s.name)
        self.sorted_starts = sorted(self.fns)
        self.overrides = overrides or {}
        self.hooks = {}   # adresse -> nom d'un crochet d'entree (int hook(ppc_ctx*) : non nul = le corps de la fonction est saute)
        self.jump_tables = []  # (adresse, [cibles])
        for s in symbols:
            if s.name.startswith("jumptable_") and s.attrs.get("type") == "object" and "size" in s.attrs:
                n = int(s.attrs["size"], 16) // 4
                try:
                    self.jump_tables.append((s.address, [dol.word(s.address + 4 * i) for i in range(n)]))
                except ValueError:
                    pass
        self.stats = collections.Counter()
        self.watch = set()
        self.synthetic = {}
        self._prepass()

    def _prepass(self):
        """Points d'entrée internes (_savegpr_N, sous-routines locales) : fonctions synthétiques [cible, fin)."""
        starts = sorted(self.fns)
        ends = [s + self.fns[s][0] for s in starts]
        new = {}
        for fa in starts:
            size, _ = self.fns[fa]
            hi = fa + size
            for pc in range(fa, hi, 4):
                w = self.dol.word(pc)
                m = ppc.decode(w)
                if m not in ("b", "bc") or (w >> 1) & 1:
                    continue
                t = self._target(w, pc, m)
                is_call = bool(w & 1) or not fa <= t < hi
                if not is_call or t in self.fns or t == pc + 4:
                    continue
                i = bisect.bisect_right(starts, t) - 1
                if i >= 0 and t < ends[i]:
                    new[t] = (ends[i] - t, f"{self.fns[starts[i]][1]}+{t - starts[i]:#x}")
                else:
                    self.stats["call_outside_any_function"] += 1
        for t, v in new.items():
            self.fns[t] = v
            self.synthetic[t] = v
        self.sorted_starts = sorted(self.fns)

    def _discover_tables(self, addr, hi, words, decoded):
        """Tables de sauts non étiquetées : constantes lis/addi pointant vers des mots menant dans la fonction."""
        found = []
        hi_regs = {}
        seen = set()
        for w, m in zip(words, decoded):
            f = fields(w)
            if m == "addis" and f["rA"] == 0:
                hi_regs[f["rD"]] = (f["uimm"] << 16) & M32
            elif m == "addi" and f["rA"] in hi_regs:
                base = (hi_regs[f["rA"]] + f["simm"]) & M32
                if base in seen or base & 3:
                    continue
                seen.add(base)
                sec = self.dol.section_at(base)
                if sec is None or sec.kind != "data":
                    continue
                targets = []
                p = base
                while self.dol.section_at(p) is sec and p + 4 <= sec.address + sec.size:
                    v = self.dol.word(p)
                    if not (addr <= v < hi) or v & 3:
                        break
                    targets.append(v)
                    p += 4
                if len(targets) >= 2:
                    found.append((base, targets))
        return found

    # ------------------------------------------------------------------
    def lift(self, addr):
        size, name = self.fns[addr]
        if addr in self.overrides:
            kind, *rest = self.overrides[addr]
            head = f"/* {name} @ {addr:#010x} : {kind} */\n"
            if kind == "impl":
                self.stats["hle_impl"] += 1
                return head + f"void hle_{rest[0]}(ppc_ctx* c);\nvoid {fn_name(addr)}(ppc_ctx* c) {{ hle_{rest[0]}(c); }}\n"
            self.stats["hle_stub"] += 1
            return head + f'void {fn_name(addr)}(ppc_ctx* c) {{ ppc_stub(c, "{rest[0]}"); }}\n'
        hi = addr + size
        words = [self.dol.word(a) for a in range(addr, hi, 4)]
        decoded = [ppc.decode(w) for w in words]
        tables = [t for t in self.jump_tables if addr <= t[1][0] < hi] if self.jump_tables else []
        tables += self._discover_tables(addr, hi, words, decoded)
        table_targets = sorted({t for _, ts in tables for t in ts if addr <= t < hi})
        labels = set(table_targets)
        for i, (w, m) in enumerate(zip(words, decoded)):
            pc = addr + 4 * i
            if m in ("b", "bc") and not (w >> 1) & 1 and not w & 1:
                tgt = self._target(w, pc, m)
                if addr <= tgt < hi:
                    labels.add(tgt)
            elif m in ("b", "bc") and (w >> 1) & 1:
                self.stats["absolute_branch"] += 1
        w_ = addr in self.watch
        out = [f"/* {name} @ {addr:#010x} ({size} octets) */", f"{'static ' if w_ else ''}void {fn_name(addr)}{'_orig' if w_ else ''}(ppc_ctx* __restrict__ c) {{", f"  PPC_ENTER({hx(addr)});"]
        if addr in self.hooks:
            out.insert(1, f"int {self.hooks[addr]}(ppc_ctx* c);")
            out.append(f"  if ({self.hooks[addr]}(c)) return;")
        ends_open = True
        for i, (w, m) in enumerate(zip(words, decoded)):
            pc = addr + 4 * i
            if pc in labels:
                out.append(f"L_{pc:08X}:;")
            if m is None:
                self.stats["undecoded"] += 1
                out.append(f"  ppc_unimplemented(c, {hx(pc)}, {hx(w)});")
                ends_open = True
                continue
            self.stats[m] += 1
            lines, terminal = self.insn(pc, w, m, addr, hi, table_targets)
            out.extend("  " + l for l in lines)
            ends_open = not terminal
        if ends_open:
            nxt = hi
            if nxt in self.fns and nxt not in self.overrides:
                out.append(f"  {fn_name(nxt)}(c); /* passage au code suivant */")
            else:
                out.append(f"  ppc_call_addr(c, {hx(nxt)}); /* passage au code suivant */")
        out.append("}")
        if w_:
            out.append(f"void {fn_name(addr)}(ppc_ctx* c) {{ ppc_watch(c, {hx(addr)}, 0); {fn_name(addr)}_orig(c); ppc_watch(c, {hx(addr)}, 1); }}")
        return "\n".join(out) + "\n"

    @staticmethod
    def _target(w, pc, m):
        if m == "b":
            d = w & 0x03FFFFFC
            if d & 0x02000000:
                d -= 0x04000000
        else:
            d = w & 0xFFFC
            if d & 0x8000:
                d -= 0x10000
        return (pc + d) & M32

    def _call(self, tgt):
        if tgt in self.fns:
            return f"{fn_name(tgt)}(c);"
        self.stats["call_unknown_target"] += 1
        return f"ppc_call_addr(c, {hx(tgt)});"

    def _cond(self, bo, bi):
        """(instructions préalables, expression booléenne ou None si inconditionnel)."""
        pre = []
        terms = []
        if not bo & 4:
            pre.append("c->ctr--;")
            terms.append("c->ctr == 0" if bo & 2 else "c->ctr != 0")
        if not bo & 16:
            terms.append(f"c->cr[{bi}]" if bo & 8 else f"!c->cr[{bi}]")
        return pre, (" && ".join(terms) if terms else None)

    # ------------------------------------------------------------------
    def insn(self, pc, w, m, lo, hi, table_targets):  # noqa: C901
        f = fields(w)
        d, a, b, cc, s = f["rD"], f["rA"], f["rB"], f["rC"], f["rS"]
        simm, uimm, rc = f["simm"], f["uimm"], f["rc"]
        nxt = (pc + 4) & M32
        L = []

        def rcs(reg_expr):
            if rc:
                L.append(f"ppc_rc(c, {reg_expr});")

        def setr(dst, expr, withrc=True):
            L.append(f"R({dst}) = {expr};")
            if withrc:
                rcs(f"R({dst})")

        def ea_d(update=False):
            if update or a:
                return f"R({a}) + {hx(simm)}"
            return hx(simm)

        def ea_x(update=False):
            return f"R({a}) + R({b})" if (update or a) else f"R({b})"

        # --- sauts ---------------------------------------------------
        if m in ("b", "bc"):
            tgt = self._target(w, pc, m)
            lk = f["lk"]
            if m == "b":
                pre, cond = [], None
            else:
                pre, cond = self._cond(f["bo"], f["bi"])
            L.extend(pre)
            if f["aa"]:
                tgt = (w & (0x03FFFFFC if m == "b" else 0xFFFC)) & M32
            local = lo <= tgt < hi
            if lk:
                if local and tgt == nxt:
                    body = [f"c->lr = {hx(nxt)};"]
                elif local:
                    # récursion (tgt == début) ou sous-routine interne : vrai appel, jamais un goto
                    body = [f"c->lr = {hx(nxt)};", self._call(tgt)]
                    self.stats["bl_local_as_call"] += 1
                else:
                    body = [f"c->lr = {hx(nxt)};", self._call(tgt)]
                terminal = False
            elif local:
                body = [f"goto L_{tgt:08X};"]
                terminal = cond is None
            else:
                body = [self._call(tgt), "return;"]
                terminal = cond is None
            if cond is None:
                L.extend(body)
            else:
                L.append(f"if ({cond}) {{ " + " ".join(body) + " }")
                terminal = False
            return L, terminal if not lk else False
        if m in ("bclr", "bcctr"):
            pre, cond = self._cond(f["bo"], f["bi"]) if m == "bclr" else self._cond(f["bo"] | 4, f["bi"])
            L.extend(pre)
            lk = f["lk"]
            if m == "bclr":
                if lk:
                    body = [f"{{ uint32_t t = c->lr; c->lr = {hx(nxt)}; ppc_call_addr(c, t); }}"]
                else:
                    body = ["return;"]
            else:
                if lk:
                    body = [f"c->lr = {hx(nxt)};", "ppc_call_addr(c, c->ctr);"]
                elif table_targets:
                    cases = " ".join(f"case {hx(t)}: goto L_{t:08X};" for t in table_targets)
                    body = [f"switch (c->ctr) {{ {cases} default: ppc_jump_addr(c, c->ctr); return; }}"]
                    self.stats["bctr_switch"] += 1
                else:
                    body = ["ppc_jump_addr(c, c->ctr);", "return;"]
                    self.stats["bctr_dynamic"] += 1
            if cond is None:
                L.extend(body)
                return L, not lk
            L.append(f"if ({cond}) {{ " + " ".join(body) + " }")
            return L, False

        # --- entiers arithmétiques ------------------------------------
        if m == "addi":
            setr(d, hx(simm) if not a else f"R({a}) + {hx(simm)}", False)
        elif m == "addis":
            v = (uimm << 16) & M32
            setr(d, hx(v) if not a else f"R({a}) + {hx(v)}", False)
        elif m == "addic":
            setr(d, f"ppc_addc(c, R({a}), {hx(simm)})", False)
        elif m == "addic.":
            L.append(f"R({d}) = ppc_addc(c, R({a}), {hx(simm)});")
            L.append(f"ppc_rc(c, R({d}));")
        elif m == "subfic":
            setr(d, f"ppc_subfc(c, R({a}), {hx(simm)})", False)
        elif m == "mulli":
            setr(d, f"R({a}) * {hx(simm)}", False)
        elif m in ("add", "addc", "adde", "addze", "addme", "subf", "subfc", "subfe", "subfze",
                   "subfme", "neg", "mullw", "mulhw", "mulhwu", "divw", "divwu"):
            if f["oe"]:
                self.stats["oe_used"] += 1
            expr = {
                "add": f"R({a}) + R({b})", "addc": f"ppc_addc(c, R({a}), R({b}))",
                "adde": f"ppc_adde(c, R({a}), R({b}))", "addze": f"ppc_addze(c, R({a}))",
                "addme": f"ppc_addme(c, R({a}))", "subf": f"R({b}) - R({a})",
                "subfc": f"ppc_subfc(c, R({a}), R({b}))", "subfe": f"ppc_subfe(c, R({a}), R({b}))",
                "subfze": f"ppc_subfze(c, R({a}))", "subfme": f"ppc_subfme(c, R({a}))",
                "neg": f"-R({a})", "mullw": f"R({a}) * R({b})", "mulhw": f"ppc_mulhw(R({a}), R({b}))",
                "mulhwu": f"ppc_mulhwu(R({a}), R({b}))", "divw": f"ppc_divw(R({a}), R({b}))",
                "divwu": f"ppc_divwu(R({a}), R({b}))",
            }[m]
            setr(d, expr)
        # --- logique ----------------------------------------------------
        elif m == "ori":
            if not (s == 0 and a == 0 and uimm == 0):
                setr(a, f"R({s}) | {hx(uimm)}", False)
        elif m == "oris":
            setr(a, f"R({s}) | {hx(uimm << 16)}", False)
        elif m == "xori":
            setr(a, f"R({s}) ^ {hx(uimm)}", False)
        elif m == "xoris":
            setr(a, f"R({s}) ^ {hx(uimm << 16)}", False)
        elif m == "andi.":
            L.append(f"R({a}) = R({s}) & {hx(uimm)};")
            L.append(f"ppc_rc(c, R({a}));")
        elif m == "andis.":
            L.append(f"R({a}) = R({s}) & {hx(uimm << 16)};")
            L.append(f"ppc_rc(c, R({a}));")
        elif m in ("and", "or", "xor", "nand", "nor", "eqv", "andc", "orc"):
            expr = {"and": f"R({s}) & R({b})", "or": f"R({s}) | R({b})" if s != b else f"R({s})",
                    "xor": f"R({s}) ^ R({b})", "nand": f"~(R({s}) & R({b}))",
                    "nor": f"~(R({s}) | R({b}))", "eqv": f"~(R({s}) ^ R({b}))",
                    "andc": f"R({s}) & ~R({b})", "orc": f"R({s}) | ~R({b})"}[m]
            setr(a, expr)
        elif m == "extsb":
            setr(a, f"(uint32_t)(int32_t)(int8_t)R({s})")
        elif m == "extsh":
            setr(a, f"(uint32_t)(int32_t)(int16_t)R({s})")
        elif m == "cntlzw":
            setr(a, f"ppc_cntlzw(R({s}))")
        elif m == "slw":
            setr(a, f"ppc_slw(R({s}), R({b}))")
        elif m == "srw":
            setr(a, f"ppc_srw(R({s}), R({b}))")
        elif m == "sraw":
            setr(a, f"ppc_sraw(c, R({s}), R({b}))")
        elif m == "srawi":
            setr(a, f"ppc_sraw(c, R({s}), {f['sh']})")
        elif m == "rlwinm":
            sh, mb, me = f["sh"], f["mb"], f["me"]
            mk = self._mask(mb, me)
            if sh == 0:
                expr = f"R({s})" if mk == M32 else f"R({s}) & {hx(mk)}"
            elif mb <= me and me <= 31 - sh:
                expr = f"R({s}) << {sh}" if (mb == 0 and me == 31 - sh) else f"(R({s}) << {sh}) & {hx(mk)}"
            elif mb <= me and mb >= 32 - sh:
                rsh = 32 - sh
                expr = f"R({s}) >> {rsh}" if (mb == rsh and me == 31) else f"(R({s}) >> {rsh}) & {hx(mk)}"
            else:
                expr = f"ppc_rotl(R({s}), {sh}) & {hx(mk)}"
            setr(a, expr)
        elif m == "rlwimi":
            sh = f["sh"]
            mk = self._mask(f["mb"], f["me"])
            rot = f"R({s})" if sh == 0 else f"ppc_rotl(R({s}), {sh})"
            setr(a, f"({rot} & {hx(mk)}) | (R({a}) & {hx(~mk)})")
        elif m == "rlwnm":
            setr(a, f"ppc_rotl(R({s}), R({b})) & {hx(self._mask(f['mb'], f['me']))}")
        # --- comparaisons ---------------------------------------------
        elif m == "cmpi":
            L.append(f"ppc_cmp_s(c, {f['crfd']}, (int32_t)R({a}), {simm});")
        elif m == "cmpli":
            L.append(f"ppc_cmp_u(c, {f['crfd']}, R({a}), {hx(uimm)});")
        elif m == "cmp":
            L.append(f"ppc_cmp_s(c, {f['crfd']}, (int32_t)R({a}), (int32_t)R({b}));")
        elif m == "cmpl":
            L.append(f"ppc_cmp_u(c, {f['crfd']}, R({a}), R({b}));")
        # --- chargements / rangements ----------------------------------
        elif m in ("lwz", "lbz", "lhz", "lha", "lwzu", "lbzu", "lhzu", "lhau"):
            up = m.endswith("u")
            sfx = "_ram" if a in (1, 2, 13) else ""
            op = {"lwz": "rd32", "lwzu": "rd32", "lbz": "rd8", "lbzu": "rd8", "lhz": "rd16", "lhzu": "rd16",
                  "lha": "rd16s", "lhau": "rd16s"}[m] + sfx
            L.append(f"{{ uint32_t ea = {ea_d(up)}; R({d}) = {op}(ea);" + (f" R({a}) = ea;" if up else "") + " }")
        elif m in ("lwzx", "lbzx", "lhzx", "lhax", "lwzux", "lbzux", "lhzux", "lhaux", "lwbrx", "lhbrx", "lwarx"):
            up = m.endswith("ux")
            if m == "lwbrx" or m == "lhbrx":
                op = "__builtin_bswap32(rd32(ea))" if m == "lwbrx" else "__builtin_bswap16((uint16_t)rd16(ea))"
                L.append(f"{{ uint32_t ea = {ea_x()}; R({d}) = {op}; }}")
            else:
                op = {"lwzx": "rd32", "lbzx": "rd8", "lhzx": "rd16", "lhax": "rd16s", "lwzux": "rd32",
                      "lbzux": "rd8", "lhzux": "rd16", "lhaux": "rd16s", "lwarx": "rd32"}[m]
                L.append(f"{{ uint32_t ea = {ea_x(up)}; R({d}) = {op}(ea);" + (f" R({a}) = ea;" if up else "") + " }")
        elif m in ("stw", "stb", "sth", "stwu", "stbu", "sthu"):
            up = m.endswith("u")
            sfx = "_ram" if a in (1, 2, 13) else ""
            op = {"stw": "wr32", "stwu": "wr32", "stb": "wr8", "stbu": "wr8", "sth": "wr16", "sthu": "wr16"}[m] + sfx
            L.append(f"{{ uint32_t ea = {ea_d(up)}; {op}(ea, R({s}));" + (f" R({a}) = ea;" if up else "") + " }")
        elif m in ("stwx", "stbx", "sthx", "stwux", "stbux", "sthux", "stwbrx", "sthbrx"):
            up = m.endswith("ux")
            if m == "stwbrx":
                L.append(f"{{ uint32_t ea = {ea_x()}; wr32(ea, __builtin_bswap32(R({s}))); }}")
            elif m == "sthbrx":
                L.append(f"{{ uint32_t ea = {ea_x()}; wr16(ea, __builtin_bswap16((uint16_t)R({s}))); }}")
            else:
                op = {"stwx": "wr32", "stbx": "wr8", "sthx": "wr16", "stwux": "wr32", "stbux": "wr8", "sthux": "wr16"}[m]
                L.append(f"{{ uint32_t ea = {ea_x(up)}; {op}(ea, R({s}));" + (f" R({a}) = ea;" if up else "") + " }")
        elif m == "stwcx.":
            L.append(f"{{ uint32_t ea = {ea_x()}; wr32(ea, R({s})); ppc_set_cr(c, 0, 0, 0, 1); }}")
        elif m == "lmw":
            op = "rd32_ram" if a in (1, 2, 13) else "rd32"
            L.append(f"{{ uint32_t ea = {ea_d()}; for (int i = {d}; i < 32; i++, ea += 4) R(i) = {op}(ea); }}")
        elif m == "stmw":
            op = "wr32_ram" if a in (1, 2, 13) else "wr32"
            L.append(f"{{ uint32_t ea = {ea_d()}; for (int i = {s}; i < 32; i++, ea += 4) {op}(ea, R(i)); }}")
        elif m in ("lfs", "lfsu"):
            up = m == "lfsu"
            op = "rdf32_ram" if a in (1, 2, 13) else "rdf32"
            L.append(f"{{ uint32_t ea = {ea_d(up)}; double v = (double){op}(ea); F({d}) = v; P1({d}) = v;" + (f" R({a}) = ea;" if up else "") + " }")
        elif m in ("lfsx", "lfsux"):
            up = m == "lfsux"
            L.append(f"{{ uint32_t ea = {ea_x(up)}; double v = (double)rdf32(ea); F({d}) = v; P1({d}) = v;" + (f" R({a}) = ea;" if up else "") + " }")
        elif m in ("lfd", "lfdu"):
            up = m == "lfdu"
            op = "rd64_ram" if a in (1, 2, 13) else "rd64"
            L.append(f"{{ uint32_t ea = {ea_d(up)}; FU({d}) = {op}(ea);" + (f" R({a}) = ea;" if up else "") + " }")
        elif m in ("lfdx", "lfdux"):
            up = m == "lfdux"
            L.append(f"{{ uint32_t ea = {ea_x(up)}; FU({d}) = rd64(ea);" + (f" R({a}) = ea;" if up else "") + " }")
        elif m in ("stfs", "stfsu"):
            up = m == "stfsu"
            op = "wrf32_ram" if a in (1, 2, 13) else "wrf32"
            L.append(f"{{ uint32_t ea = {ea_d(up)}; {op}(ea, (float)F({s}));" + (f" R({a}) = ea;" if up else "") + " }")
        elif m in ("stfsx", "stfsux"):
            up = m == "stfsux"
            L.append(f"{{ uint32_t ea = {ea_x(up)}; wrf32(ea, (float)F({s}));" + (f" R({a}) = ea;" if up else "") + " }")
        elif m in ("stfd", "stfdu"):
            up = m == "stfdu"
            op = "wr64_ram" if a in (1, 2, 13) else "wr64"
            L.append(f"{{ uint32_t ea = {ea_d(up)}; {op}(ea, FU({s}));" + (f" R({a}) = ea;" if up else "") + " }")
        elif m in ("stfdx", "stfdux"):
            up = m == "stfdux"
            L.append(f"{{ uint32_t ea = {ea_x(up)}; wr64(ea, FU({s}));" + (f" R({a}) = ea;" if up else "") + " }")
        elif m == "stfiwx":
            L.append(f"{{ uint32_t ea = {ea_x()}; wr32(ea, (uint32_t)FU({s})); }}")
        elif m in ("psq_l", "psq_lu", "psq_st", "psq_stu"):
            up = m.endswith("u")
            dd = w & 0xFFF
            if dd & 0x800:
                dd -= 0x1000
            wbit, ii = (w >> 15) & 1, (w >> 12) & 7
            ea = f"R({a}) + {hx(dd)}" if (a or up) else hx(dd)
            sfx = "_ram" if a in (1, 2, 13) else ""
            fn = ("ppc_psq_l" if m.startswith("psq_l") else "ppc_psq_st") + sfx
            reg = d
            L.append(f"{{ uint32_t ea = {ea}; {fn}(c, {reg}, ea, {wbit}, {ii});" + (f" R({a}) = ea;" if up else "") + " }")
        elif m in ("psq_lx", "psq_lux", "psq_stx", "psq_stux"):
            up = m.endswith("ux")
            wbit, ii = (w >> 10) & 1, (w >> 7) & 7
            fn = "ppc_psq_l" if m.startswith("psq_l") else "ppc_psq_st"
            L.append(f"{{ uint32_t ea = {ea_x(up)}; {fn}(c, {d}, ea, {wbit}, {ii});" + (f" R({a}) = ea;" if up else "") + " }")
        elif m == "dcbz" or m == "dcbz_l":
            L.append(f"{{ uint32_t ea = {ea_x()}; PPC_WW(ea & ~31u, 32, 0); memset(PPC_MEM(ea & ~31u), 0, 32); }}")
        elif m in ("dcbst", "dcbf", "dcbi", "dcbt", "dcbtst", "icbi", "sync", "isync", "eieio", "tlbie", "tlbsync"):
            L.append(f"/* {m} */")
        # --- registres spéciaux -----------------------------------------
        elif m == "mfspr":
            spr = f["spr"]
            if spr == 1:
                L.append(f"R({d}) = ((uint32_t)c->xer_so << 31) | ((uint32_t)c->xer_ov << 30) | ((uint32_t)c->xer_ca << 29) | c->xer_bc;")
            elif spr == 8:
                L.append(f"R({d}) = c->lr;")
            elif spr == 9:
                L.append(f"R({d}) = c->ctr;")
            elif spr in (268, 269):
                L.append(f"R({d}) = (uint32_t)(ppc_timebase() {'>> 32' if spr == 269 else '& 0xFFFFFFFFu'});")
            elif 912 <= spr <= 919:
                L.append(f"R({d}) = c->gqr[{spr - 912}];")
            else:
                L.append(f"R({d}) = c->spr[{spr}];")
        elif m == "mtspr":
            spr = f["spr"]
            if spr == 1:
                L.append(f"c->xer_so = (R({s}) >> 31) & 1; c->xer_ov = (R({s}) >> 30) & 1; c->xer_ca = (R({s}) >> 29) & 1; c->xer_bc = R({s}) & 0x7F;")
            elif spr == 8:
                L.append(f"c->lr = R({s});")
            elif spr == 9:
                L.append(f"c->ctr = R({s});")
            elif 912 <= spr <= 919:
                L.append(f"c->gqr[{spr - 912}] = R({s});")
            else:
                L.append(f"c->spr[{spr}] = R({s});")
        elif m == "mftb":
            spr = f["spr"]
            L.append(f"R({d}) = (uint32_t)(ppc_timebase() {'>> 32' if spr == 269 else '& 0xFFFFFFFFu'});")
        elif m == "mfmsr":
            L.append(f"R({d}) = c->msr;")
        elif m == "mtmsr":
            L.append(f"c->msr = R({s});")
        elif m == "mfsr":
            L.append(f"R({d}) = c->sr[{(w >> 16) & 15}];")
        elif m == "mtsr":
            L.append(f"c->sr[{(w >> 16) & 15}] = R({s});")
        elif m == "mfsrin":
            L.append(f"R({d}) = c->sr[R({b}) >> 28];")
        elif m == "mtsrin":
            L.append(f"c->sr[R({b}) >> 28] = R({s});")
        elif m == "mfcr":
            L.append(f"R({d}) = ppc_mfcr(c);")
        elif m == "mtcrf":
            L.append(f"ppc_mtcrf(c, {f['crm']}, R({s}));")
        elif m == "mcrf":
            L.append(f"for (int i = 0; i < 4; i++) c->cr[{4 * f['crfd']} + i] = c->cr[{4 * f['crfs']} + i];")
        elif m in ("crxor", "crand", "cror", "crnor", "crnand", "creqv", "crandc", "crorc"):
            bt, ba, bb = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
            x, y = f"c->cr[{ba}]", f"c->cr[{bb}]"
            e = {"crxor": f"{x} ^ {y}", "crand": f"{x} & {y}", "cror": f"{x} | {y}", "crnor": f"!({x} | {y})",
                 "crnand": f"!({x} & {y})", "creqv": f"!({x} ^ {y})", "crandc": f"{x} & !{y}",
                 "crorc": f"{x} | !{y}"}[m]
            L.append(f"c->cr[{bt}] = (uint8_t)({e});")
        elif m == "sc":
            L.append("ppc_syscall(c);")
        elif m in ("tw", "twi"):
            rhs = f"R({b})" if m == "tw" else hx(simm)
            L.append(f"ppc_tw(c, {d}, R({a}), {rhs}, {hx(pc)}, {hx(w)});")
        elif m == "rfi" or m in ("lswx", "lswi", "stswx", "stswi", "mcrxr", "eciwx", "ecowx", "mcrfs"):
            L.append(f"ppc_unimplemented(c, {hx(pc)}, {hx(w)});")
            self.stats["unimplemented_" + m] += 1
        # --- virgule flottante -----------------------------------------
        elif m in ("fadd", "fsub", "fmul", "fdiv", "fmadd", "fmsub", "fnmadd", "fnmsub", "fsel", "frsqrte",
                   "frsp", "fctiw", "fctiwz", "fneg", "fabs", "fnabs", "fmr"):
            e = {
                "fadd": f"F({d}) = F({a}) + F({b});", "fsub": f"F({d}) = F({a}) - F({b});",
                "fmul": f"F({d}) = F({a}) * F({cc});", "fdiv": f"F({d}) = F({a}) / F({b});",
                "fmadd": f"F({d}) = fma(F({a}), F({cc}), F({b}));", "fmsub": f"F({d}) = fma(F({a}), F({cc}), -F({b}));",
                "fnmadd": f"F({d}) = -fma(F({a}), F({cc}), F({b}));", "fnmsub": f"F({d}) = -fma(F({a}), F({cc}), -F({b}));",
                "fsel": f"F({d}) = ppc_fsel(F({a}), F({b}), F({cc}));",
                "frsqrte": f"F({d}) = ppc_frsqrte(F({b}));", "frsp": f"F({d}) = ppc_sgl(F({b}));",
                "fctiw": f"FU({d}) = ppc_fctiw(F({b}), 0);", "fctiwz": f"FU({d}) = ppc_fctiw(F({b}), 1);",
                "fneg": f"FU({d}) = FU({b}) ^ 0x8000000000000000ull;", "fabs": f"FU({d}) = FU({b}) & 0x7FFFFFFFFFFFFFFFull;",
                "fnabs": f"FU({d}) = FU({b}) | 0x8000000000000000ull;", "fmr": f"FU({d}) = FU({b});",
            }[m]
            L.append(e)
            if rc:
                self.stats["fp_rc"] += 1
        elif m in ("fadds", "fsubs", "fmuls", "fdivs", "fmadds", "fmsubs", "fnmadds", "fnmsubs", "fres"):
            e = {
                "fadds": f"F({a}) + F({b})", "fsubs": f"F({a}) - F({b})", "fmuls": f"F({a}) * F({cc})",
                "fdivs": f"F({a}) / F({b})", "fmadds": f"fma(F({a}), F({cc}), F({b}))",
                "fmsubs": f"fma(F({a}), F({cc}), -F({b}))", "fnmadds": f"-fma(F({a}), F({cc}), F({b}))",
                "fnmsubs": f"-fma(F({a}), F({cc}), -F({b}))", "fres": f"ppc_fres(F({b}))",
            }[m]
            L.append(f"{{ double t = ppc_sgl({e}); F({d}) = t; P1({d}) = t; }}")
        elif m in ("fcmpu", "fcmpo"):
            L.append(f"ppc_fcmp(c, {f['crfd']}, F({a}), F({b}));")
        elif m == "mffs":
            L.append(f"FU({d}) = 0xFFF8000000000000ull | c->fpscr;")
        elif m == "mtfsf":
            fm = (w >> 17) & 0xFF
            L.append(f"{{ uint32_t v = (uint32_t)FU({b}); for (int i = 0; i < 8; i++) if ({fm} & (0x80 >> i)) c->fpscr = (c->fpscr & ~(0xFu << (28 - 4 * i))) | (v & (0xFu << (28 - 4 * i))); }}")
        elif m == "mtfsfi":
            L.append(f"c->fpscr = (c->fpscr & ~(0xFu << (28 - 4 * {f['crfd']}))) | ({(w >> 12) & 15}u << (28 - 4 * {f['crfd']}));")
        elif m == "mtfsb1":
            L.append(f"c->fpscr |= 1u << (31 - {d});")
        elif m == "mtfsb0":
            L.append(f"c->fpscr &= ~(1u << (31 - {d}));")
        # --- simples appariés -------------------------------------------
        elif m.startswith("ps_"):
            self._ps(L, m, d, a, b, cc, f)
        else:
            self.stats["unhandled_" + m] += 1
            L.append(f"ppc_unimplemented(c, {hx(pc)}, {hx(w)}); /* {m} non traduit */")
        return L, False

    @staticmethod
    def _mask(mb, me):
        a = M32 >> mb
        bb = (M32 << (31 - me)) & M32
        return (a & bb) if mb <= me else (a | bb)

    @staticmethod
    def _ps(L, m, d, a, b, cc, f):
        def two(e0, e1, rnd=True):
            if rnd:
                L.append(f"{{ double t0 = ppc_sgl({e0}), t1 = ppc_sgl({e1}); F({d}) = t0; P1({d}) = t1; }}")
            else:
                L.append(f"{{ double t0 = {e0}, t1 = {e1}; F({d}) = t0; P1({d}) = t1; }}")
        A0, A1, B0, B1, C0, C1 = f"F({a})", f"P1({a})", f"F({b})", f"P1({b})", f"F({cc})", f"P1({cc})"
        if m == "ps_add": two(f"{A0} + {B0}", f"{A1} + {B1}")
        elif m == "ps_sub": two(f"{A0} - {B0}", f"{A1} - {B1}")
        elif m == "ps_mul": two(f"{A0} * {C0}", f"{A1} * {C1}")
        elif m == "ps_div": two(f"{A0} / {B0}", f"{A1} / {B1}")
        elif m == "ps_madd": two(f"fma({A0}, {C0}, {B0})", f"fma({A1}, {C1}, {B1})")
        elif m == "ps_msub": two(f"fma({A0}, {C0}, -{B0})", f"fma({A1}, {C1}, -{B1})")
        elif m == "ps_nmadd": two(f"-fma({A0}, {C0}, {B0})", f"-fma({A1}, {C1}, {B1})")
        elif m == "ps_nmsub": two(f"-fma({A0}, {C0}, -{B0})", f"-fma({A1}, {C1}, -{B1})")
        elif m == "ps_sum0": two(f"{A0} + {B1}", f"{C1}")
        elif m == "ps_sum1": two(f"{C0}", f"{A0} + {B1}")
        elif m == "ps_muls0": two(f"{A0} * {C0}", f"{A1} * {C0}")
        elif m == "ps_muls1": two(f"{A0} * {C1}", f"{A1} * {C1}")
        elif m == "ps_madds0": two(f"fma({A0}, {C0}, {B0})", f"fma({A1}, {C0}, {B1})")
        elif m == "ps_madds1": two(f"fma({A0}, {C1}, {B0})", f"fma({A1}, {C1}, {B1})")
        elif m == "ps_sel": two(f"ppc_fsel({A0}, {B0}, {C0})", f"ppc_fsel({A1}, {B1}, {C1})", False)
        elif m == "ps_res": two(f"ppc_fres({B0})", f"ppc_fres({B1})", False)
        elif m == "ps_rsqrte": two(f"ppc_frsqrte({B0})", f"ppc_frsqrte({B1})")
        elif m == "ps_neg": two(f"-{B0}", f"-{B1}", False)
        elif m == "ps_abs": two(f"fabs({B0})", f"fabs({B1})", False)
        elif m == "ps_nabs": two(f"-fabs({B0})", f"-fabs({B1})", False)
        elif m == "ps_mr": two(f"{B0}", f"{B1}", False)
        elif m == "ps_merge00": two(f"{A0}", f"{B0}", False)
        elif m == "ps_merge01": two(f"{A0}", f"{B1}", False)
        elif m == "ps_merge10": two(f"{A1}", f"{B0}", False)
        elif m == "ps_merge11": two(f"{A1}", f"{B1}", False)
        elif m in ("ps_cmpu0", "ps_cmpo0"): L.append(f"ppc_fcmp(c, {f['crfd']}, {A0}, {B0});")
        elif m in ("ps_cmpu1", "ps_cmpo1"): L.append(f"ppc_fcmp(c, {f['crfd']}, {A1}, {B1});")
        else: L.append(f"/* {m} non traduit */")
