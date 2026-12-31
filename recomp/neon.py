"""Vector (Advanced SIMD) instructions, one C statement per lane.

A register is a freg (runtime/guest.h). Lane numbers are ARM64's; the I8/I16/I32 macros turn them
into array positions on either byte order. A scalar b/h/s/d operand is a vector with one lane.
"""
import re
from capstone import arm64_const as A

ARR = {getattr(A, f"ARM64_VAS_{c}{l}"): (c, b) for l, b, cs in
       (("B", 8, (16, 8)), ("H", 16, (8, 4)), ("S", 32, (4, 2)), ("D", 64, (2, 1))) for c in cs}
SCALAR = {"b": 8, "h": 16, "s": 32, "d": 64, "q": 128}
NAMES = {8: "b[I8({})]", 16: "h[I16({})]", 32: "w[I32({})]", 64: "q[{}]"}
FNAMES = {32: "fs[I32({})]", 64: "fd[{}]"}
INT2 = {"add": "+", "sub": "-", "mul": "*", "and": "&", "orr": "|", "eor": "^"}
FP2 = {"fadd": "+", "fsub": "-", "fmul": "*", "fdiv": "/"}
CMPS = {"cmeq": ("u", "=="), "cmhi": ("u", ">"), "cmhs": ("u", ">="), "cmgt": ("s", ">"), "cmge": ("s", ">="),
        "cmlt": ("s", "<"), "cmle": ("s", "<="), "fcmeq": ("f", "=="), "fcmgt": ("f", ">"), "fcmge": ("f", ">="),
        "fcmlt": ("f", "<"), "fcmle": ("f", "<=")}
FMINMAX = {"fmin": "g_fmin", "fmax": "g_fmax", "fminnm": "g_fminnm", "fmaxnm": "g_fmaxnm"}
ROUND = {"frintm": "floor", "frintp": "ceil", "frintz": "trunc", "frinta": "round", "frintn": "rint", "frintx": "rint", "frinti": "rint"}
TOINT = {"fcvtzs": "", "fcvtms": "floor", "fcvtps": "ceil", "fcvtas": "round", "fcvtns": "rint"}
TOINT.update({k[:-1] + "u": v for k, v in list(TOINT.items())})


def lane(n, bits, i, kind="u"):
    if kind == "f":
        return f"f{n}." + FNAMES[bits].format(i)
    e = f"f{n}." + NAMES[bits].format(i)
    return f"(int{bits}_t){e}" if kind == "s" else e


class Vec:
    """One instruction's operands, seen as lanes."""

    def __init__(self, fn, i, unsupported):
        self.fn, self.i, self.bad = fn, i, unsupported

    def arr(self, k):
        """(register, lanes, bits per lane, index or None)"""
        i, o = self.i, self.i.operands[k]
        if o.type != A.ARM64_OP_REG:
            raise self.bad(f"{i.mnemonic} {i.op_str}")
        name = i.reg_name(o.reg)
        if name[0] not in "vbhsdq" or name == "sp":
            raise self.bad(f"{i.mnemonic} {i.op_str}")
        n = int(name[1:])
        self.fn.used |= 1 << 32 + n
        self.fn.fkind.setdefault(n, set()).add(128)
        idx = o.vector_index if o.vector_index is not None and o.vector_index >= 0 else None
        if idx is not None:
            part = i.op_str.split(",")[k]                            # v1.s[2]: the size is in the text only
            return n, 1, SCALAR[part.split(".")[1].split("[")[0][-1]], idx
        if o.vas:
            if o.vas not in ARR:
                raise self.bad(f"{i.mnemonic} {i.op_str}")
            return (n, *ARR[o.vas], None)
        return n, 1, SCALAR[name[0]] if name[0] != "v" else 128, None

    def out(self, n, body, keep=False, bits=128):
        """keep: the lanes start with the register's old value. bits: how much the instruction writes;
        everything above is cleared."""
        self.fn.written |= 1 << 32 + n
        start = f"t_ = f{n};" if keep else "t_.q[0] = t_.q[1] = 0;"
        end = (" t_.q[1] = 0;" if keep and bits < 128 else "") + (" t_.hi_ = 0;" if keep and bits == 32 else "")
        return f"{{ freg t_; {start} {' '.join(body)}{end} f{n} = t_; }}"

    def T(self, bits, i, kind="u"):
        if bits == 128 or kind == "f" and bits < 32:
            raise self.bad(f"{self.i.mnemonic} {self.i.op_str}")
        return "t_." + (FNAMES if kind == "f" else NAMES)[bits].format(i)

    def src(self, k, j, kind="u"):
        """Lane j of operand k; an indexed operand gives the same lane every time."""
        n, _, b, idx = self.arr(k)
        if b == 128 or kind == "f" and b < 32:                       # 16-bit floats, polynomials
            raise self.bad(f"{self.i.mnemonic} {self.i.op_str}")
        return lane(n, b, j if idx is None else idx, kind)

    def gpr(self, k):
        return self.fn.rd(self.i, self.i.operands[k].reg)

    def isreg(self, k, first):
        o = self.i.operands[k]
        if o.type != A.ARM64_OP_REG:
            return False
        name = self.i.reg_name(o.reg)
        return {"fp": "x29", "lr": "x30"}.get(name, name)[0] in first

    def run(self):
        i, o, m = self.i, self.i.operands, self.i.mnemonic
        n, fail = len(o), self.bad(f"{self.i.mnemonic} {self.i.op_str}")
        two = m.endswith("2")
        base = m[:-1] if two else m

        if m[:3] in ("ld1", "st1", "ld2", "st2", "ld3", "st3", "ld4", "st4"):
            return self.structs()

        # ---- between general and vector registers
        if m in ("umov", "smov") or (m in ("mov", "fmov") and self.isreg(0, "wx")):
            _, _, w = self.fn.reg(i, o[0].reg)
            e = self.src(1, 0, "s" if m == "smov" else "u")
            return self.fn.wr(i, o[0].reg, f"(uint{w}_t)(int{w}_t){e}" if m == "smov" else e)
        d, cnt, b, didx = self.arr(0)
        if m in ("dup", "mov", "ins") and didx is None and n == 2:
            if self.isreg(1, "wx"):
                return self.out(d, [f"{self.T(b, j)} = (uint{b}_t){self.gpr(1)};" for j in range(cnt)])
            s, _, sb, sidx = self.arr(1)
            if sidx is not None:
                return self.out(d, [f"{self.T(sb, j)} = {lane(s, sb, sidx)};" for j in range(cnt)])
            if m == "mov":
                self.fn.written |= 1 << 32 + d
                return f"f{d} = f{s};" + (f" f{d}.q[1] = 0;" if cnt * b == 64 else "")
        if m in ("mov", "ins", "fmov") and didx is not None:
            e = f"(uint{b}_t){self.gpr(1)}" if self.isreg(1, "wx") else self.src(1, 0)
            return self.out(d, [f"{self.T(b, didx)} = {e};"], keep=True)
        if didx is not None:
            raise fail

        # ---- constants
        if m in ("movi", "mvni"):
            sh, v = o[1].shift, o[1].imm
            if sh.type == A.ARM64_SFT_LSL:
                v <<= sh.value
            elif sh.type == A.ARM64_SFT_MSL:
                v = (v << sh.value) | ((1 << sh.value) - 1)
            if m == "mvni":
                v = ~v
            u = "ull" if b == 64 else "u"
            return self.out(d, [f"{self.T(b, j)} = {v & ((1 << b) - 1):#x}{u};" for j in range(cnt)])
        if m == "fmov" and o[1].type == A.ARM64_OP_FP:
            return self.out(d, [f"{self.T(b, j, 'f')} = {o[1].fp!r}{'f' if b == 32 else ''};" for j in range(cnt)])
        if m in ("orr", "bic") and o[1].type == A.ARM64_OP_IMM:
            v = o[1].imm << (o[1].shift.value if o[1].shift.type == A.ARM64_SFT_LSL else 0)
            op = f"|= {v:#x}u" if m == "orr" else f"&= (uint{b}_t)~{v:#x}u"
            return self.out(d, [f"{self.T(b, j)} {op};" for j in range(cnt)], True, cnt * b)

        # ---- lane by lane, same shape in and out
        each = lambda e, kind="u", keep=False: self.out(d, [f"{self.T(b, j, kind)} = {e(j)};" for j in range(cnt)], keep, cnt * b)
        S = self.src
        U = f"uint{b}_t"
        sfx = "f" if b == 32 else ""
        fp = b in (32, 64)
        if m in INT2 and n == 3:
            return each(lambda j: f"({U})({S(1, j)} {INT2[m]} {S(2, j)})" if b > 16 or m != "mul" else f"({U})((uint32_t){S(1, j)} * {S(2, j)})")
        if m in ("bic", "orn") and n == 3:
            return each(lambda j: f"({U})({S(1, j)} {'&' if m == 'bic' else '|'} ~{S(2, j)})")
        if m in ("mvn", "not", "neg", "abs", "cnt", "clz"):
            f = {"mvn": "~{u}", "not": "~{u}", "neg": "0 - {u}", "abs": "{s} < 0 ? 0 - {u} : {u}",
                 "cnt": "__builtin_popcount({u})", "clz": f"clz{max(b, 32)}({{u}}) - {max(b, 32) - b}"}[m]
            return each(lambda j: f"({U})({f.format(u=S(1, j), s=S(1, j, 's'))})")
        if m in ("mla", "mls"):
            return each(lambda j: f"({U})({self.T(b, j)} {'+' if m == 'mla' else '-'} (uint32_t){S(1, j)} * {S(2, j)})", keep=True)
        if m in ("bsl", "bit", "bif"):
            f = {"bsl": "(({t} & {a}) | (~{t} & {b}))", "bit": "(({b} & {a}) | (~{b} & {t}))", "bif": "((~{b} & {a}) | ({b} & {t}))"}[m]
            return each(lambda j: f"({U}){f.format(t=self.T(b, j), a=S(1, j), b=S(2, j))}", keep=True)
        if m in ("umin", "umax", "smin", "smax") and n == 3:
            return each(lambda j: f"{S(1, j, m[0])} {'<' if m[1:] == 'min' else '>'} {S(2, j, m[0])} ? {S(1, j)} : {S(2, j)}")
        lo = lambda sg: f"-{1 << (b - 1)}ll" if sg == "s" else "0"
        hi = lambda sg: f"{(1 << (b - (sg == 's'))) - 1}ll"
        if b < 64 and m[1:] in ("hadd", "rhadd", "hsub", "abd", "aba", "qadd", "qsub") and n == 3 and m[0] in "us":
            sg = m[0]
            x, y = (lambda j: f"(int64_t){S(1, j, sg)}"), (lambda j: f"(int64_t){S(2, j, sg)}")
            f = {"hadd": "({x} + {y}) >> 1", "rhadd": "({x} + {y} + 1) >> 1", "hsub": "({x} - {y}) >> 1", "abd": "g_absdiff({x}, {y})",
                 "aba": "{t} + g_absdiff({x}, {y})", "qadd": f"g_sat({{x}} + {{y}}, {lo(sg)}, {hi(sg)})",
                 "qsub": f"g_sat({{x}} - {{y}}, {lo(sg)}, {hi(sg)})"}[m[1:]]
            return each(lambda j: f"({U})({f.format(x=x(j), y=y(j), t=self.T(b, j))})", keep=m[1:] == "aba")
        if b == 64 and m in ("uqadd", "sqadd", "uqsub", "sqsub"):
            return each(lambda j: f"g_{m}64({S(1, j)}, {S(2, j)})")
        if m in ("sqdmulh", "sqrdmulh") and b in (16, 32):
            r = f" + (1ll << {b - 2})" if m == "sqrdmulh" else ""   # halved before the shift, so nothing overflows
            return each(lambda j: f"({U})g_sat(((int64_t){S(1, j, 's')} * {S(2, j, 's')}{r}) >> {b - 1}, {lo('s')}, {hi('s')})")
        if m in ("urshr", "srshr", "ursra", "srsra"):
            v, sg = o[2].imm, m[0]
            e = lambda j: f"g_rshr{b}_{sg}({S(1, j)}, {v})"
            if m.endswith("sra"):
                return each(lambda j: f"({U})({self.T(b, j)} + {e(j)})", keep=True)
            return each(lambda j: f"({U}){e(j)}")
        if m in CMPS:
            k, op = CMPS[m]
            rhs = (lambda j: S(2, j, k)) if o[2].type == A.ARM64_OP_REG else (lambda j: "0")
            return each(lambda j: f"{S(1, j, k)} {op} {rhs(j)} ? ({U})~({U})0 : 0")
        if m == "cmtst":
            return each(lambda j: f"{S(1, j)} & {S(2, j)} ? ({U})~({U})0 : 0")
        if m in ("shl", "ushr", "sshr", "usra", "ssra", "sri", "sli") and o[2].type == A.ARM64_OP_IMM:
            v = o[2].imm
            if m == "shl":
                return each(lambda j: f"({U})({S(1, j)} << {v})")
            if m in ("sri", "sli"):
                mask = ((1 << b) - 1) >> v if m == "sri" else ((1 << b) - 1) << v & ((1 << b) - 1)
                e = lambda j: f"({U}){S(1, j)} << {v}" if m == "sli" else ("0" if v == b else f"{S(1, j)} >> {v}")
                return each(lambda j: f"({U})(({self.T(b, j)} & ({U})~{mask:#x}ull) | ({U})({e(j)}))", keep=True)
            sg, v2 = m[0], min(v, b - 1)
            e = lambda j: "0" if sg == "u" and v == b else f"({S(1, j, sg)} >> {v2 if sg == 's' else v})"
            if m.endswith("sra"):
                return each(lambda j: f"({U})({self.T(b, j)} + {e(j)})", keep=True)
            return each(lambda j: f"({U}){e(j)}")
        if m in ("ushl", "sshl"):
            return each(lambda j: f"({U})g_{m}{b}({S(1, j)}, (int8_t){S(2, j)})")
        if m == "sqshlu":
            return each(lambda j: f"({U})({S(1, j, 's')} < 0 ? 0 : g_shift({S(1, j)}, {o[2].imm}, {b}, 0, 0, 1))")
        if m[1:] in ("rshl", "qshl", "qrshl") and m[0] in "us":      # rounded when it goes right, clamped when it goes left
            by = (lambda j: f"(int8_t){S(2, j)}") if o[2].type == A.ARM64_OP_REG else (lambda j: o[2].imm)
            x = (lambda j: f"(uint64_t)(int64_t){S(1, j, 's')}") if m[0] == "s" else (lambda j: S(1, j))
            return each(lambda j: f"({U})g_shift({x(j)}, {by(j)}, {b}, {int(m[0] == 's')}, {int('r' in m[:3])}, {int('q' in m)})")
        if m in ("sqabs", "sqneg"):
            f = f"{{u}} == {1 << (b - 1):#x}ull ? {(1 << (b - 1)) - 1:#x}ull : " + ("{s} < 0 ? 0 - {u} : {u}" if m == "sqabs" else "0 - {u}")
            return each(lambda j: f"({U})({f.format(u=S(1, j), s=S(1, j, 's'))})")
        if m in ("suqadd", "usqadd"):                                # one side signed, the other not
            if b < 64:
                return each(lambda j: f"({U})g_sat((int64_t){lane(d, b, j, m[0])} + {S(1, j, 'u' if m[0] == 's' else 's')}, {lo(m[0])}, {hi(m[0])})")
            return each(lambda j: f"g_{m}64({lane(d, b, j)}, {S(1, j)})")
        if m == "cls":
            return each(lambda j: f"({U})(clz32(({U})({S(1, j)} ^ ({S(1, j, 's')} >> 1))) - {33 - b})")
        if m == "rbit":
            return each(lambda j: f"(uint8_t)(rbit_32({S(1, j)}) >> 24)")
        if m == "pmul":
            return each(lambda j: f"(uint8_t)g_pmul8({S(1, j)}, {S(2, j)})")
        if fp and m in ("facge", "facgt"):
            return each(lambda j: f"__builtin_fabs{sfx}({S(1, j, 'f')}) {'>=' if m == 'facge' else '>'} __builtin_fabs{sfx}({S(2, j, 'f')}) ? ({U})~({U})0 : 0")
        if fp and m in ("fmulx", "frecps", "frsqrts"):
            return each(lambda j: f"g_{m}{sfx}({S(1, j, 'f')}, {S(2, j, 'f')})", "f")
        if fp and m in ("frecpe", "frsqrte"):
            return each(lambda j: f"g_{m}{sfx}({S(1, j, 'f')})", "f")
        if m in ("urecpe", "ursqrte"):
            return each(lambda j: f"g_{m}({S(1, j)})")
        if fp and m in FP2 and n == 3:
            return each(lambda j: f"{S(1, j, 'f')} {FP2[m]} {S(2, j, 'f')}", "f")
        if fp and m in ("fmla", "fmls"):
            return each(lambda j: f"__builtin_fma{sfx}({'-' if m == 'fmls' else ''}{S(1, j, 'f')}, {S(2, j, 'f')}, {self.T(b, j, 'f')})", "f", True)
        if fp and m in FMINMAX and n == 3:
            return each(lambda j: f"{FMINMAX[m]}{sfx}({S(1, j, 'f')}, {S(2, j, 'f')})", "f")
        if fp and m in ("fneg", "fabs", "fsqrt"):
            f = {"fneg": "-", "fabs": f"__builtin_fabs{sfx}", "fsqrt": f"g_sqrt{sfx}"}[m]
            return each(lambda j: f"{f}({S(1, j, 'f')})", "f")
        if fp and m == "fabd":
            return each(lambda j: f"__builtin_fabs{sfx}({S(1, j, 'f')} - {S(2, j, 'f')})", "f")
        if fp and m in ROUND:
            return each(lambda j: f"__builtin_{ROUND[m]}{sfx}({S(1, j, 'f')})", "f")
        if fp and m in ("scvtf", "ucvtf") and not self.isreg(1, "wx"):
            scale = f" * {2.0 ** -o[2].imm!r}{sfx}" if n == 3 else ""
            return each(lambda j: f"({'float' if b == 32 else 'double'}){S(1, j, m[0])}{scale}", "f")
        if fp and m in TOINT:
            sc = f" * {2.0 ** o[2].imm!r}" if n == 3 else ""
            rnd = f"__builtin_{TOINT[m]}" if TOINT[m] else ""
            return each(lambda j: f"fcvtz{m[-1]}{b}({rnd}((double){S(1, j, 'f')}{sc}))")

        # ---- rearranging
        lanes = lambda k: [S(k, j) for j in range(self.arr(k)[1])]
        put = lambda es: self.out(d, [f"{self.T(b, j)} = {e};" for j, e in enumerate(es)])
        if m == "ext":
            v = o[3].imm
            return put((lanes(1) + lanes(2))[v:v + cnt])
        if m in ("zip1", "zip2", "uzp1", "uzp2", "trn1", "trn2"):
            x, y, hi = lanes(1), lanes(2), m[3] == "2"
            if m[:3] == "zip":
                h = cnt // 2 if hi else 0
                return put([e for j in range(cnt // 2) for e in (x[h + j], y[h + j])])
            if m[:3] == "uzp":
                return put((x + y)[hi::2])
            return put([e for j in range(0, cnt, 2) for e in (x[j + hi], y[j + hi])])
        if m in ("rev16", "rev32", "rev64"):
            g = int(m[3:]) // b
            x = lanes(1)
            return put([x[j ^ (g - 1)] for j in range(cnt)])
        if m in ("tbl", "tbx"):
            tabs = [self.arr(k)[0] for k in range(1, n - 1)]
            idx = lanes(n - 1)
            get = " : ".join(f"{idx[0]} < {16 * (t + 1)} ? f{r}.b[I8(({idx[0]}) & 15)]" for t, r in enumerate(tabs))
            if m == "tbx":                                           # out of reach: stays as it was
                return self.out(d, [f"{self.T(b, j)} = {get.replace(idx[0], e)} : {self.T(b, j)};" for j, e in enumerate(idx)], True, cnt * b)
            return put([get.replace(idx[0], e) + " : 0" for e in idx])

        # ---- narrower, wider, across
        if base in ("addhn", "subhn", "raddhn", "rsubhn"):
            half, r = cnt // 2 if two else 0, f" + (1ull << {b - 1})" if base[0] == "r" else ""
            op = "+" if "add" in base else "-"
            return self.out(d, [f"{self.T(b, half + j)} = ({U})(((uint64_t){S(1, j)} {op} {S(2, j)}{r}) >> {b});" for j in range(self.arr(1)[1])], two)
        N = {"rshrn": ("u", 1, ""), "uqshrn": ("u", 0, "u"), "uqrshrn": ("u", 1, "u"), "sqshrn": ("s", 0, "s"),
             "sqrshrn": ("s", 1, "s"), "sqshrun": ("s", 0, "u"), "sqrshrun": ("s", 1, "u")}
        if base in N:
            sg, rnd, sat = N[base]
            c1, half, v = self.arr(1), cnt // 2 if two else 0, o[2].imm
            body = []
            for j in range(c1[1]):
                e = f"g_rshr{c1[2]}_{sg}({S(1, j)}, {v})" if rnd else f"({S(1, j, sg)} >> {v})"
                e = e if not sat else f"g_satu({e}, {hi(sat)})" if sg == "u" else f"g_sat((int64_t){e}, {lo(sat)}, {hi(sat)})"
                body.append(f"{self.T(b, half + j)} = ({U}){e};")
            return self.out(d, body, two)
        if base in ("xtn", "shrn", "sqxtn", "uqxtn", "sqxtun", "fcvtn"):
            half = cnt // 2 if two else 0
            wide = self.arr(1)[1]
            if base == "fcvtn":
                if b == 16:
                    return self.out(d, [f"{self.T(16, half + j)} = (uint16_t)float_to_half({S(1, j, 'f')});" for j in range(wide)], two)
                if b != 32:
                    raise fail
                return self.out(d, [f"{self.T(32, half + j, 'f')} = (float){S(1, j, 'f')};" for j in range(wide)], two)
            v = o[2].imm if base == "shrn" else 0
            f = {"xtn": "{u}", "shrn": f"({{u}} >> {v})", "sqxtn": f"g_sat({{s}}, -{1 << (b - 1)}ll, {(1 << (b - 1)) - 1}ll)",
                 "uqxtn": f"({{u}} > {(1 << b) - 1}u ? {(1 << b) - 1}u : {{u}})", "sqxtun": f"g_sat({{s}}, 0, {(1 << b) - 1}ll)"}[base]
            return self.out(d, [f"{self.T(b, half + j)} = ({U}){f.format(u=S(1, j), s=S(1, j, 's'))};" for j in range(wide)], two)
        if base == "fcvtl":
            c1 = self.arr(1)
            if c1[2] == 16:
                return self.out(d, [f"{self.T(32, j, 'f')} = half_to_float({S(1, j + (4 if two else 0))});" for j in range(4)])
            if c1[2] != 32:
                raise fail
            return self.out(d, [f"{self.T(64, j, 'f')} = {S(1, j + (2 if two else 0), 'f')};" for j in range(2)])
        if base in ("ushll", "sshll", "uxtl", "sxtl", "shll"):
            v = o[2].imm if n == 3 else 0
            sg = "s" if base[0] == "s" and base != "shll" else "u"
            return self.out(d, [f"{self.T(b, j)} = ({U})(({U})(int{b}_t){S(1, j + (cnt if two else 0), sg)} << {v});" for j in range(cnt)])
        W = {f"{s}{op}": (s, op) for s in "us" for op in ("addl", "subl", "addw", "subw", "mull", "mlal", "mlsl", "abdl", "abal")}
        if base in W:
            sg, op = W[base]
            up = lambda k, j: f"({U})(int{b}_t){S(k, j + (cnt if two and self.arr(k)[3] is None and not (op[-1] == 'w' and k == 1) else 0), sg)}"
            body = []
            for j in range(cnt):
                x, y, t = up(1, j), up(2, j), self.T(b, j)
                if op[:3] in ("add", "sub"):
                    e = f"{x} {'+' if op[0] == 'a' else '-'} {y}"
                elif op[:3] == "aba" or op[:3] == "abd":
                    e = f"(int{b}_t){x} > (int{b}_t){y} ? {x} - {y} : {y} - {x}"
                    e = f"{t} + ({e})" if op == "abal" else e
                else:
                    p = f"(uint64_t){x} * {y}"
                    e = {"mull": p, "mlal": f"{t} + {p}", "mlsl": f"{t} - {p}"}[op]
                body.append(f"{t} = ({U})({e});")
            return self.out(d, body, op in ("abal", "mlal", "mlsl"))
        far = lambda k, j: j + (cnt if two and self.arr(k)[3] is None else 0)
        if base in ("sqdmull", "sqdmlal", "sqdmlsl") and b in (32, 64):
            body = []
            for j in range(cnt):
                p = f"({U})((int{b}_t){S(1, far(1, j), 's')} * {S(2, far(2, j), 's')})"
                e = f"g_sqadd{b}({p}, {p})"
                body.append(f"{self.T(b, j)} = " + (e if base == "sqdmull" else f"g_sq{'add' if base == 'sqdmlal' else 'sub'}{b}({self.T(b, j)}, {e})") + ";")
            return self.out(d, body, base != "sqdmull", cnt * b)
        if base == "pmull" and b == 16:
            return self.out(d, [f"{self.T(b, j)} = g_pmul8({S(1, far(1, j))}, {S(2, far(2, j))});" for j in range(cnt)])
        if m in ("addp", "faddp", "fmaxp", "fminp", "fmaxnmp", "fminnmp", "umaxp", "uminp", "smaxp", "sminp"):
            k = "f" if m[0] == "f" else m[0] if m[0] in "us" else "u"
            x = [S(1, j, k) for j in range(self.arr(1)[1])] + ([S(2, j, k) for j in range(self.arr(2)[1])] if n == 3 else [])
            f = (lambda p, q: f"{p} + {q}") if m in ("addp", "faddp") else \
                (lambda p, q: f"{FMINMAX[m[:-1]]}{sfx}({p}, {q})") if k == "f" else \
                (lambda p, q: f"{p} {'<' if 'min' in m else '>'} {q} ? {p} : {q}")
            return self.out(d, [f"{self.T(b, j, 'f' if k == 'f' else 'u')} = {f(x[2 * j], x[2 * j + 1])};" for j in range(len(x) // 2)])
        if m in ("addv", "uaddlv", "saddlv"):
            wide = f"(uint{b}_t)(int{b}_t)" if m != "addv" else ""
            return put([" + ".join(wide + S(1, j, "s" if m[0] == "s" else "u") for j in range(self.arr(1)[1]))])
        if m in ("fmaxv", "fminv", "fmaxnmv", "fminnmv"):
            f, x = FMINMAX[m[:-1]] + sfx, [S(1, j, "f") for j in range(self.arr(1)[1])]
            while len(x) > 1:
                x = [f"{f}({p}, {q})" for p, q in zip(x[::2], x[1::2])]
            return self.out(d, [f"{self.T(b, 0, 'f')} = {x[0]};"])
        if m in ("umaxv", "uminv", "smaxv", "sminv"):
            c, op = self.arr(1)[1], "<" if "min" in m else ">"
            return self.out(d, [f"{self.T(b, 0)} = {S(1, 0)};"] +
                            [f"if ({S(1, j, m[0])} {op} (({'int' if m[0] == 's' else 'uint'}{b}_t){self.T(b, 0)})) {self.T(b, 0)} = {S(1, j)};" for j in range(1, c)])
        if m in ("uadalp", "sadalp"):
            return self.out(d, [f"{self.T(b, j)} += ({U})(int{b}_t){S(1, 2 * j, m[0])} + ({U})(int{b}_t){S(1, 2 * j + 1, m[0])};" for j in range(cnt)], True, cnt * b)
        if m in ("uaddlp", "saddlp"):
            return put([f"({U})(({U})(int{b}_t){S(1, 2 * j, m[0])} + ({U})(int{b}_t){S(1, 2 * j + 1, m[0])})" for j in range(cnt)])
        raise fail

    def structs(self):
        """ld1..ld4, st1..st4, ld1r: whole registers, one element, or one element to every lane"""
        i, m = self.i, self.i.mnemonic
        k = sum(1 for x in i.operands if x.type == A.ARM64_OP_REG and i.reg_name(x.reg)[0] == "v")
        regs = [self.arr1(j) for j in range(k)]
        base = self.fn.rd(i, i.operands[k].mem.base)
        addr, post, by = f"(uint32_t){base}", "", re.search(r"\], (#?)(\w+)$", i.op_str)
        if by:                                                       # capstone's operand list can lack the step
            step = f"{int(by[2], 0)}u" if by[1] else self.fn.rd(i, i.operands[-1].reg)
            post = self.fn.wr(i, i.operands[k].mem.base, f"{base} + {step}")
        step, load, rep = int(m[2]), m[0] == "l", m.endswith("r")
        _, cnt, b, idx = regs[0]
        off = 0
        body = [f"uint32_t p_ = {addr};"]
        if load and idx is None:
            body += [f"f{r[0]}.q[0] = f{r[0]}.q[1] = 0;" for r in regs]
        order = [(r, j) for r in regs for j in range(cnt)] if step == 1 and idx is None and not rep else \
                [(r, j if idx is None else idx) for j in range(1 if rep or idx is not None else cnt) for r in regs]
        for (n, *_), j in order:
            t = lane(n, b, j)
            if rep:
                body += [f"{lane(n, b, q)} = ldu{b}(p_ + {off});" for q in range(cnt)]
            else:
                body.append(f"{t} = ldu{b}(p_ + {off});" if load else f"stu{b}(p_ + {off}, {t});")
            off += b // 8
        if load:
            for r in regs:
                self.fn.written |= 1 << 32 + r[0]
                self.fn.partial |= 0 if idx is None else 1 << 32 + r[0]          # the other lanes stay
        return f"{{ {' '.join(body)} {post} }}"

    def arr1(self, k):
        n = int(self.i.reg_name(self.i.operands[k].reg)[1:])
        self.fn.used |= 1 << 32 + n
        self.fn.fkind.setdefault(n, set()).add(128)
        spec = self.i.op_str.split("}")[0].split(".")[1].split(",")[0].strip()       # 4s, or s
        idx = self.i.op_str.split("}")[1]
        idx = int(idx[1:idx.index("]")], 0) if idx.startswith("[") else None
        return n, int(spec[:-1] or 1), SCALAR[spec[-1]], idx
