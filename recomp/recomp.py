#!/usr/bin/env python3
"""Static recompiler: AArch64 ELF shared object -> C for a 32-bit big-endian host.

  recomp.py translate lib.so -o out.c     translate every function symbol
  recomp.py coverage  lib.so              how much of a library the translator knows
  recomp.py apk       game.apk            the same for every ARM64 library in your own APK

Guest memory stays little-endian; every access goes through the byte-swapping helpers
in runtime/guest.h. Guest pointers are 64-bit values holding a 32-bit host address.
An instruction the translator does not know is an error, never a silent guess.
"""
import argparse, collections, os, re, sys, tempfile, zipfile
try:
    from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
    from capstone import arm64_const as A
    from elftools.elf.elffile import ELFFile
except ModuleNotFoundError as e:
    sys.exit(f"Falta el modulo de Python '{e.name}'. Instalalo con:\n"
             "  python -m pip install capstone pyelftools")

OP_REG, OP_IMM, OP_MEM, OP_FP = A.ARM64_OP_REG, A.ARM64_OP_IMM, A.ARM64_OP_MEM, A.ARM64_OP_FP
SFT = {A.ARM64_SFT_LSL: "lsl", A.ARM64_SFT_LSR: "lsr", A.ARM64_SFT_ASR: "asr", A.ARM64_SFT_ROR: "ror"}
EXT = {A.ARM64_EXT_UXTB: "uint8_t", A.ARM64_EXT_UXTH: "uint16_t", A.ARM64_EXT_UXTW: "uint32_t",
       A.ARM64_EXT_UXTX: "uint64_t", A.ARM64_EXT_SXTB: "int8_t", A.ARM64_EXT_SXTH: "int16_t",
       A.ARM64_EXT_SXTW: "int32_t", A.ARM64_EXT_SXTX: "int64_t"}
SIGNED = {"lt", "le", "gt", "ge"}
INV = {"eq": "ne", "ne": "eq", "hs": "lo", "lo": "hs", "mi": "pl", "pl": "mi", "vs": "vc", "vc": "vs",
       "hi": "ls", "ls": "hi", "ge": "lt", "lt": "ge", "gt": "le", "le": "gt"}
CMP = {"eq": "==", "ne": "!=", "hs": ">=", "lo": "<", "hi": ">", "ls": "<=", "ge": ">=", "lt": "<", "gt": ">", "le": "<="}
LOADS = {"ldr": None, "ldur": None, "ldrb": "u8", "ldurb": "u8", "ldrh": "u16", "ldurh": "u16",
         "ldrsb": "s8", "ldursb": "s8", "ldrsh": "s16", "ldursh": "s16", "ldrsw": "s32", "ldursw": "s32"}
STORES = {"str": None, "stur": None, "strb": "u8", "sturb": "u8", "strh": "u16", "sturh": "u16"}
NOPS = {"nop", "bti", "paciasp", "autiasp", "hint", "prfm", "prfum"}
FP2 = {"fadd": "+", "fsub": "-", "fmul": "*", "fdiv": "/"}
KNOWN = set(LOADS) | set(STORES) | NOPS | set(FP2) | set("""ldp stp ldpsw add adds sub subs neg negs cmp cmn
 and ands orr orn eor eon bic bics tst mvn mov movz movk movn lsl lsr asr ror ubfx sbfx ubfiz sbfiz bfi bfxil bfc
 sxtb sxth sxtw uxtb uxth mul mneg madd msub smull umull smnegl umnegl smaddl umaddl smsubl umsubl smulh umulh udiv sdiv
 csel csinc csinv csneg cset csetm cinc cinv cneg ccmp ccmn clz rev rev16 rbit extr adr adrp b bl blr br ret
 cbz cbnz tbz tbnz fmov fneg fabs fsqrt fcmp fcmpe fcsel fmadd fmsub fnmadd fnmsub fnmul scvtf ucvtf
 fcvtzs fcvtzu fcvt udf brk""".split())


ARGS = {("x", n) for n in range(9)} | {("f", n) for n in range(8)}      # x8: hidden result pointer
RESULTS = {("x", 0), ("x", 1)} | {("f", n) for n in range(4)}


class Unsupported(Exception):
    pass


def known(mnem, ops):
    """Can translate() handle this instruction? Used on text only, so it stays fast."""
    if mnem.startswith("b."):
        return True
    if mnem == "movi":
        return (ops[:1] == "d" and ops.endswith("#0000000000000000")) or (".2s" in ops and "msl" not in ops)
    if mnem not in KNOWN:
        return False
    first = ops.lstrip("{ ")
    return not (first[:1] == "v" or first[:1] == "q" or ".4s" in ops or ".2d" in ops or ".16b" in ops
                or ".8b" in ops or ".2s" in ops or ".8h" in ops or ".4h" in ops)


class Lib:
    def __init__(self, path):
        self.f = open(path, "rb")
        self.elf = ELFFile(self.f)
        if self.elf["e_machine"] != "EM_AARCH64" or not self.elf.little_endian:
            sys.exit(f"{path}: not a little-endian AArch64 library ({self.elf['e_machine']})")
        self.segs = [(s["p_vaddr"], s["p_filesz"], s["p_memsz"], s["p_flags"], s.data())
                     for s in self.elf.iter_segments() if s["p_type"] == "PT_LOAD"]
        self.code = [s for s in self.elf.iter_sections() if s["sh_flags"] & 4 and s["sh_type"] == "SHT_PROGBITS"]
        self.funcs, self.names = {}, {}
        for name in (".symtab", ".dynsym"):
            sec = self.elf.get_section_by_name(name)
            for s in sec.iter_symbols() if sec else ():
                if s["st_info"]["type"] == "STT_FUNC" and s["st_shndx"] != "SHN_UNDEF" and s["st_size"]:
                    self.funcs.setdefault(s["st_value"], s["st_size"])
                    self.names.setdefault(s["st_value"], s.name)

    def read(self, va, n):
        for v, fs, _, _, d in self.segs:
            if v <= va and va + n <= v + fs:
                return d[va - v:va - v + n]
        raise ValueError(hex(va))

    def relocs(self):
        out = []
        for sec in self.elf.iter_sections():
            if sec["sh_type"] != "SHT_RELA":
                continue
            syms = self.elf.get_section(sec["sh_link"])
            for r in sec.iter_relocations():
                t, off = r["r_info_type"], r["r_offset"]
                if t == 1027:                                       # RELATIVE
                    out.append((off, r["r_addend"]))
                elif t in (257, 1025, 1026):                        # ABS64, GLOB_DAT, JUMP_SLOT
                    s = syms.get_symbol(r["r_info_sym"])
                    if s["st_shndx"] == "SHN_UNDEF":
                        raise Unsupported(f"import {s.name}: imports are not bridged yet")
                    out.append((off, s["st_value"] + (r["r_addend"] if t == 257 else 0)))
                else:
                    raise Unsupported(f"relocation type {t}")
        return out


class Fn:
    def __init__(self, lib, md, va, size):
        self.lib, self.va, self.end = lib, va, va + size
        self.ins = list(md.disasm(lib.read(va, size), va))
        if len(self.ins) * 4 != size:
            raise Unsupported(f"undecodable word in function {va:#x}")
        self.used, self.fused, self.written = set(), set(), set()
        self.fkind = {}                       # FP register -> widths this function uses it with
        self.flag = None                      # (kind, width) of the last flag setter in this block
        self.calls = set()

    # ---- operands
    def reg(self, i, r):
        """(kind, number, width)"""
        n = i.reg_name(r)
        n = {"fp": "x29", "lr": "x30"}.get(n, n)
        if n in ("xzr", "wzr"):
            return "z", 0, 64 if n[0] == "x" else 32
        if n in ("sp", "wsp"):
            self.used.add(31)
            return "g", 31, 64 if n == "sp" else 32
        if n[0] in "xw":
            self.used.add(int(n[1:]))
            return "g", int(n[1:]), 64 if n[0] == "x" else 32
        if n[0] in "sd":
            w = 32 if n[0] == "s" else 64
            self.fused.add(int(n[1:]))
            self.fkind.setdefault(int(n[1:]), set()).add(w)
            return "f", int(n[1:]), w
        raise Unsupported(f"{i.mnemonic} {i.op_str}: vector register {n}")

    def rd(self, i, r):
        k, n, w = self.reg(i, r)
        if k == "z":
            return "0ull" if w == 64 else "0u"
        if k == "f":
            return f"f{n}.s" if w == 32 else f"f{n}.d"
        return f"x{n}" if w == 64 else f"(uint32_t)x{n}"

    def wr(self, i, r, e):
        k, n, w = self.reg(i, r)
        if k == "z":
            return f"(void)({e});"
        self.written.add(("f" if k == "f" else "x", n))
        if k == "f":
            return f"f{n}.s = {e};" if w == 32 else f"f{n}.d = {e};"
        return f"x{n} = {e};" if w == 64 else f"x{n} = (uint32_t)({e});"

    def width(self, i, k=0):
        return self.reg(i, i.operands[k].reg)[2]

    def val(self, i, k, w):
        """Operand k as an unsigned w-bit expression, with its shift or extension."""
        o = i.operands[k]
        if o.type == OP_IMM:
            v = o.imm << (o.shift.value if o.shift.type == A.ARM64_SFT_LSL else 0)
            return f"{v & ((1 << w) - 1):#x}" + ("ull" if w == 64 else "u")
        if o.type != OP_REG:
            raise Unsupported(f"{i.mnemonic} {i.op_str}")
        e = self.rd(i, o.reg)
        T = f"uint{w}_t"
        if o.ext:
            e = f"({T})(int{w}_t)({EXT[o.ext]}){e}"
            return f"({e} << {o.shift.value})" if o.shift.value else f"({e})"
        if o.shift.type:
            return f"{SFT[o.shift.type]}{w}({e}, {o.shift.value})"
        return e

    # ---- memory
    def mem(self, i, k):
        """(address expression, statements before, statements after)"""
        m = i.operands[k].mem
        base = self.rd(i, m.base)
        if m.index:
            o = i.operands[k]
            idx = self.rd(i, m.index)
            if o.ext:
                idx = f"(uint32_t)({EXT[o.ext]}){idx}"
            idx = f"((uint32_t){idx} << {o.shift.value})"
            return f"(uint32_t){base} + {idx}", "", ""
        post = i.operands[k + 1] if len(i.operands) > k + 1 else None
        if post is not None:
            return f"(uint32_t){base}", "", self.wr(i, m.base, f"{base} + {post.imm & (2**64 - 1):#x}ull")
        if i.writeback:
            return f"(uint32_t){base}", self.wr(i, m.base, f"{base} + {m.disp & (2**64 - 1):#x}ull"), ""
        return f"(uint32_t){base} + {m.disp & 0xffffffff:#x}u", "", ""

    def load(self, i, r, ty, addr):
        k, _, w = self.reg(i, r)
        if k == "f":
            return self.wr(i, r, f"ldf{w}({addr})")
        if ty is None:
            ty = f"u{w}"
        e = f"ld{ty}({addr})"
        if ty[0] == "s":
            e = f"(uint{w}_t)(int{w}_t){e}"
        return self.wr(i, r, e)

    def store(self, i, r, ty, addr):
        k, _, w = self.reg(i, r)
        if k == "f":
            return f"stf{w}({addr}, {self.rd(i, r)});"
        ty = ty or f"u{w}"
        return f"st{ty}({addr}, {self.rd(i, r)});"

    # ---- flags
    def setf(self, kind, w, a, b):
        self.flag = (kind, w)
        if kind == "fcmp":
            return f"{{ {'float' if w == 32 else 'double'} a_ = {a}, b_ = {b}; fa{w} = a_; fb{w} = b_; nzcv = f_fcmp(a_, b_); }}"
        return f"ga{w} = {a}; gb{w} = {b}; nzcv = f_{kind}{w}(ga{w}, gb{w});"

    def cond(self, c):
        c = {"cs": "hs", "cc": "lo"}.get(c, c)
        if c in ("al", "nv"):
            return "1"
        if self.flag:
            kind, w = self.flag
            a, b, s = f"ga{w}", f"gb{w}", f"(int{w}_t)"
            if kind == "sub" and c in CMP:
                return f"({s}{a} {CMP[c]} {s}{b})" if c in SIGNED else f"({a} {CMP[c]} {b})"
            if kind == "logic" and c in ("eq", "ne", "mi", "pl", "lt", "ge", "gt", "le"):
                op = {"mi": "<", "pl": ">="}.get(c) or CMP[c]
                return f"({s}{a} {op} 0)"
            if kind == "fcmp":
                a, b = f"fa{w}", f"fb{w}"
                # AArch64 defines which conditions hold when a or b is a NaN
                t = {"eq": f"{a} == {b}", "ne": f"{a} != {b}", "mi": f"{a} < {b}", "ls": f"{a} <= {b}",
                     "gt": f"{a} > {b}", "ge": f"{a} >= {b}", "pl": f"!({a} < {b})", "hi": f"!({a} <= {b})",
                     "le": f"!({a} > {b})", "lt": f"!({a} >= {b})"}.get(c)
                if t:
                    return f"({t})"
        return f"cc_{c}(nzcv)"

    # ---- control flow
    def goto(self, t):
        if self.va <= t < self.end:
            return f"{{ @INTO@ goto L{t:x}; }}"
        return self.tail(t)

    def tail(self, t):
        self.calls.add(t)
        return f"{{ @CALL@ fn_{t:x}(c); return; }}"

    def one(self, i):
        m, o = i.mnemonic, i.operands
        n = len(o)
        if m in NOPS:
            return ";"
        if m in ("udf", "brk"):
            return f"guest_trap({i.address:#x}u);"
        if m == "ret":
            return "{ @RET@ return; }"
        if m == "b" or m.startswith("b."):
            g = self.goto(o[0].imm)
            return g if m == "b" else f"if ({self.cond(m[2:])}) {g}"
        if m in ("cbz", "cbnz"):
            return f"if ({self.rd(i, o[0].reg)} {'==' if m == 'cbz' else '!='} 0) {self.goto(o[1].imm)}"
        if m in ("tbz", "tbnz"):
            bit = o[1].imm
            w = 64 if bit > 31 else 32
            v = self.rd(i, o[0].reg)
            t = f"((uint{w}_t){v} >> {bit}) & 1"
            return f"if ({'!' if m == 'tbz' else ''}({t})) {self.goto(o[2].imm)}"
        if m == "bl":
            self.calls.add(o[0].imm)
            return f"@CALL@ fn_{o[0].imm:x}(c); @GET@"
        if m == "blr":
            return f"{{ uint32_t t_ = (uint32_t){self.rd(i, o[0].reg)}; @CALL@ guest_call(c, t_); @GET@ }}"
        if m == "br":
            # A switch's jump table lands inside this function; anything else is a tail call.
            tgt = self.rd(i, o[0].reg)
            return f"{{ t_br = (uint32_t){tgt} - guest_base; goto dispatch; }}"
        if m in ("adr", "adrp"):
            return self.wr(i, o[0].reg, f"GUEST({o[1].imm:#x}u)")

        if m in LOADS:
            if o[1].type == OP_IMM:                                  # literal pool
                return self.load(i, o[0].reg, LOADS[m], f"guest_base + {o[1].imm:#x}u")
            a, pre, post = self.mem(i, 1)
            if post:                                                 # the address is read before the write-back
                return f"{{ uint32_t p_ = {a}; {post} {self.load(i, o[0].reg, LOADS[m], 'p_')} }}"
            return f"{pre} {self.load(i, o[0].reg, LOADS[m], a)}"
        if m in STORES:
            a, pre, post = self.mem(i, 1)
            return f"{pre} {self.store(i, o[0].reg, STORES[m], a)} {post}"
        if m in ("ldp", "ldpsw", "stp"):
            a, pre, post = self.mem(i, 2)
            step = 4 if m == "ldpsw" else self.width(i) // 8
            if m == "stp":
                body = self.store(i, o[0].reg, None, "p_") + " " + self.store(i, o[1].reg, None, f"p_ + {step}")
            else:
                ty = "s32" if m == "ldpsw" else None
                body = self.load(i, o[0].reg, ty, "p_") + " " + self.load(i, o[1].reg, ty, f"p_ + {step}")
            return f"{{ {pre} uint32_t p_ = {a}; {post if m != 'stp' else ''} {body} {post if m == 'stp' else ''} }}"

        if m == "movi" and o[0].vas == A.ARM64_VAS_2S and o[1].shift.type in (0, A.ARM64_SFT_LSL):
            # compilers load a scalar float constant this way; both lanes get the value
            r, v = int(i.reg_name(o[0].reg)[1:]), o[1].imm << o[1].shift.value
            self.fused.add(r)
            self.written.add(("f", r))
            return f"f{r}.raw = {v | v << 32:#x}ull;"
        fpdst = n and o[0].type == OP_REG and self.reg(i, o[0].reg)[0] == "f"
        w = self.width(i) if n and o[0].type == OP_REG else 64
        T, S = f"uint{w}_t", f"int{w}_t"
        W = lambda e: self.wr(i, o[0].reg, e)
        V = lambda k: self.val(i, k, w)

        if m in ("cmp", "cmn"):
            return self.setf("sub" if m == "cmp" else "add", w, V(0), V(1))
        if m == "tst":
            return self.setf("logic", w, f"{V(0)} & {V(1)}", "0")
        if m in ("adds", "subs", "negs"):
            a, b = (V(1), V(2)) if m != "negs" else ("0", V(1))
            f = self.setf("add" if m == "adds" else "sub", w, a, b)
            return f"{f} {W(f'ga{w} ' + ('+' if m == 'adds' else '-') + f' gb{w}')}"
        if m in ("ands", "bics"):
            f = self.setf("logic", w, f"{V(1)} & {'~' if m == 'bics' else ''}{V(2)}", "0")
            return f"{f} {W(f'ga{w}')}"
        if m in ("ccmp", "ccmn"):
            c = self.cond(i_cond(i))
            f = self.setf("sub" if m == "ccmp" else "add", w, V(0), V(1))
            self.flag = None
            return f"if ({c}) {{ {f} }} else nzcv = {o[2].imm};"
        if m in ("add", "sub"):
            return W(f"{V(1)} {'+' if m == 'add' else '-'} {V(2)}")
        if m in ("and", "orr", "eor", "bic", "orn", "eon"):
            op = {"and": "&", "bic": "&", "orr": "|", "orn": "|", "eor": "^", "eon": "^"}[m]
            return W(f"{V(1)} {op} {'~' if m in ('bic', 'orn', 'eon') else ''}{V(2)}")
        if m == "neg":
            return W(f"0 - {V(1)}")
        if m == "mvn":
            return W(f"~{V(1)}")
        if m in ("mov", "movz"):
            return W(V(1))
        if m == "movn":
            return W(f"~{V(1)}")
        if m == "movk":
            s = o[1].shift.value
            return W(f"({self.rd(i, o[0].reg)} & {~(0xffff << s) & ((1 << w) - 1):#x}{'ull' if w == 64 else 'u'}) | {V(1)}")
        if m in ("lsl", "lsr", "asr", "ror"):
            s = o[2].imm if o[2].type == OP_IMM else f"(unsigned)({self.rd(i, o[2].reg)} & {w - 1})"
            return W(f"{m}{w}({V(1)}, {s})")
        if m in ("ubfx", "sbfx", "ubfiz", "sbfiz"):
            lsb, cnt = o[2].imm, o[3].imm
            t = "int" if m[0] == "s" else "uint"
            left = w - cnt - (lsb if m.endswith("x") else 0)
            e = f"(({t}{w}_t)(({T}){V(1)} << {left}) >> {w - cnt})"
            return W(f"({T}){e}" + (f" << {lsb}" if m.endswith("z") else ""))
        if m in ("bfi", "bfxil", "bfc"):
            src = "0" if m == "bfc" else V(1)
            lsb, cnt = o[n - 2].imm, o[n - 1].imm
            mask = ((1 << cnt) - 1) << (0 if m == "bfxil" else lsb)
            sh = f"({src} >> {lsb})" if m == "bfxil" else f"(({T}){src} << {lsb})"
            u = "ull" if w == 64 else "u"
            return W(f"({self.rd(i, o[0].reg)} & ~({T}){mask:#x}{u}) | ({sh} & {mask:#x}{u})")
        if m in ("sxtb", "sxth", "sxtw", "uxtb", "uxth"):
            t = {"b": "8", "h": "16", "w": "32"}[m[3]]
            t = f"{'int' if m[0] == 's' else 'uint'}{t}_t"
            return W(f"({T})({S})({t}){self.rd(i, o[1].reg)}")
        if m in ("mul", "mneg", "madd", "msub"):
            p = f"{V(1)} * {V(2)}"
            if m == "mul":
                return W(p)
            return W(f"{V(3) if n > 3 else '0'} {'+' if m == 'madd' else '-'} {p}")
        if m in ("smull", "umull", "smnegl", "umnegl", "smaddl", "umaddl", "smsubl", "umsubl"):
            t = "int" if m[0] == "s" else "uint"
            p = f"(uint64_t)(({t}64_t)({t}32_t){self.rd(i, o[1].reg)} * ({t}32_t){self.rd(i, o[2].reg)})"
            if m.endswith("negl"):
                return W(f"0 - {p}")
            return W(p if n == 3 else f"{V(3)} {'-' if 'sub' in m else '+'} {p}")
        if m in ("smulh", "umulh"):
            return W(f"{m}({V(1)}, {V(2)})")
        if m in ("udiv", "sdiv"):
            return W(f"{m}{w}({V(1)}, {V(2)})")
        if m == "clz":
            return W(f"clz{w}({V(1)})")
        if m in ("rev", "rev16", "rbit"):
            return W(f"{m}_{w}({V(1)})")
        if m == "extr":
            return W(f"extr{w}({V(1)}, {V(2)}, {o[3].imm})")

        if m in ("csel", "csinc", "csinv", "csneg", "fcsel"):
            b = {"csel": "{}", "fcsel": "{}", "csinc": "{} + 1", "csinv": "~{}", "csneg": "0 - {}"}[m]
            a1, a2 = (self.rd(i, o[k].reg) for k in (1, 2))
            return W(f"{self.cond(i_cond(i))} ? {a1} : {b.format(a2)}")
        if m in ("cset", "csetm"):
            return W(f"{self.cond(i_cond(i))} ? {'1' if m == 'cset' else f'~({T})0'} : 0")
        if m in ("cinc", "cinv", "cneg"):
            s = self.rd(i, o[1].reg)
            return W(f"{self.cond(i_cond(i))} ? {dict(cinc=s + ' + 1', cinv='~' + s, cneg='0 - ' + s)[m]} : {s}")

        # ---- scalar floating point
        R = lambda k: self.rd(i, o[k].reg)
        if m in FP2:
            return W(f"{R(1)} {FP2[m]} {R(2)}")
        if m == "fnmul":
            return W(f"-({R(1)} * {R(2)})")
        sfx = "f" if w == 32 else ""
        if m in ("fmadd", "fmsub", "fnmadd", "fnmsub"):
            neg = "-" if m in ("fmsub", "fnmadd") else ""
            acc = "-" if m in ("fnmadd", "fnmsub") else ""
            return W(f"__builtin_fma{sfx}({neg}{R(1)}, {R(2)}, {acc}{R(3)})")
        if m == "fneg":
            return W(f"-{R(1)}")
        if m == "fabs":
            return W(f"__builtin_fabs{sfx}({R(1)})")
        if m == "fsqrt":
            return W(f"g_sqrt{sfx}({R(1)})")
        if m in ("fcmp", "fcmpe"):
            return self.setf("fcmp", w, R(0), R(1) if o[1].type == OP_REG else "0")
        if m == "fmov":
            if o[1].type == OP_FP:
                return W(f"{o[1].fp!r}{sfx}")
            k = self.reg(i, o[1].reg)[0]
            if fpdst and k == "f":
                return W(R(1))
            if fpdst:
                return W(f"bits2f{w}({R(1)})")
            return W(f"f2bits{w}({R(1)})")
        if m == "movi" and fpdst and o[1].imm == 0:
            return W("0")
        if m in ("scvtf", "ucvtf"):
            k, _, sw = self.reg(i, o[1].reg)
            if k == "f":
                raise Unsupported(f"{m} {i.op_str}: integer held in an FP register")
            ft = "float" if w == 32 else "double"
            scale = f" * ({ft}){2.0 ** -o[2].imm!r}" if n == 3 else ""       # fixed point: #fbits
            return W(f"({ft})({'' if m[0] == 's' else 'u'}int{sw}_t){R(1)}{scale}")
        if m in ("fcvtzs", "fcvtzu") and not fpdst:
            scale = f" * {2.0 ** o[2].imm!r}" if n == 3 else ""
            return W(f"{m}{w}((double){R(1)}{scale})")
        if m == "fcvt":
            return W(f"({'float' if w == 32 else 'double'}){R(1)}")
        raise Unsupported(f"{m} {i.op_str}")

    # ---- registers across calls
    # Every function keeps its registers in C locals; the Ctx only carries what the ARM64 calling
    # convention passes: arguments, results and sp. x19-x28 and d8-d15 belong to whoever set them, so
    # they never travel, and the rest is dead at a call. Code that breaks the convention (hand-written
    # assembly, compiler-outlined fragments) needs its own handling.
    def dirty_sets(self, writes, has_br):
        """(per instruction, per loop header): ARGS written since entry or the last call, so not in the
        Ctx yet; and those to store on the way into a loop. When every way back to a loop's header has
        gone through a call, only the way in carries unsaved values: storing them there, once, beats
        storing them at the call in every round."""
        n = len(self.ins)
        if has_br:                                                   # a jump table: anything may lead anywhere
            return [set().union(*writes) & ARGS] * n, {}
        at = {i.address: k for k, i in enumerate(self.ins)}
        preds = [[] for _ in self.ins]
        for k, i in enumerate(self.ins):
            if is_branch(i) and i.operands[-1].imm in at:
                preds[at[i.operands[-1].imm]].append(k)
            if i.mnemonic not in ("b", "ret", "udf", "brk") and k + 1 < n:
                preds[k + 1].append(k)
        succs = [[] for _ in self.ins]
        for t, ps in enumerate(preds):
            for p in ps:
                succs[p].append(t)
        calls = [i.mnemonic in ("bl", "blr") for i in self.ins]
        heads = [t for t, ps in enumerate(preds) if any(p >= t for p in ps)]
        cut = {}
        while True:
            into, seen, work = [set() for _ in self.ins], {0}, [0]
            after = lambda k: set() if calls[k] else into[k] | (writes[k] & ARGS)
            while work:
                k = work.pop()
                out = after(k)
                for t in succs[k]:
                    new = out - cut.get(t, set())
                    if t not in seen or not new <= into[t]:
                        seen.add(t)
                        into[t] |= new
                        work.append(t)
            grew = False
            for t in heads:
                back = set().union(*(after(p) for p in preds[t] if p >= t))
                more = into[t] - back
                if more:
                    cut[t] = cut.get(t, set()) | more
                    grew = True
            if not grew:
                return into, {self.ins[t].address: (r, lambda k, r=r: after(k) & r) for t, r in cut.items()}

    def put(self, regs):
        out = []
        for k, n in sorted(regs):
            out.append(f"c->x[{n}] = x{n};" if k == "x" else f"c->f[{n}]{self.fview(n)[1]} = f{n};")
        return " ".join(out)

    def get(self, regs):
        out = []
        for k, n in sorted(regs):
            out.append(f"x{n} = c->x[{n}];" if k == "x" else f"f{n} = c->f[{n}]{self.fview(n)[1]};")
        return " ".join(out)

    def fview(self, n):
        """(C type, Ctx member): a plain float or double when the function uses only that view"""
        return {(32,): ("float", ".s"), (64,): ("double", ".d")}.get(tuple(self.fkind.get(n, ())), ("freg", ""))

    def emit(self):
        starts = {self.va}
        has_br = any(i.mnemonic == "br" for i in self.ins)
        for i in self.ins:
            if is_branch(i) and self.va <= i.operands[-1].imm < self.end:
                starts.add(i.operands[-1].imm)
        text, writes = [], []
        for i in self.ins:
            if i.address in starts or has_br:
                self.flag = None
            self.written = set()
            text.append(self.one(i))
            writes.append(self.written)
            if i.mnemonic in ("bl", "blr"):
                self.flag = None
        used = {("x", r) for r in self.used} | {("f", r) for r in self.fused}
        sp = used & {("x", 31)}
        dirty, enter = self.dirty_sets(writes, has_br)
        body = []
        for k, (i, t, d) in enumerate(zip(self.ins, text, dirty)):
            if k and i.address in enter and self.ins[k - 1].mnemonic not in ("b", "ret", "udf", "brk"):
                body.append("  " + self.put(enter[i.address][1](k - 1)))          # falling into a loop
            t = t.replace("@INTO@", self.put(enter[i.operands[-1].imm][1](k))
                          if is_branch(i) and i.operands[-1].imm in enter else "")
            if i.address in starts or has_br:
                body.append(f"L{i.address:x}:")
            t = t.replace("@CALL@", self.put(d | sp)).replace("@RET@", self.put(d & RESULTS))
            body.append("  " + t.replace("@GET@", self.get(used & RESULTS)))
        dec = ["uint32_t nzcv = 0, ga32 = 0, gb32 = 0; uint64_t ga64 = 0, gb64 = 0;",
               "float fa32 = 0, fb32 = 0; double fa64 = 0, fb64 = 0;",
               "(void)nzcv; (void)ga32; (void)gb32; (void)ga64; (void)gb64; (void)fa32; (void)fb32; (void)fa64; (void)fb64;"]
        for k, n in sorted(used):
            given = (k, n) in ARGS | sp
            if k == "x":
                dec.append(f"uint64_t x{n} = {f'c->x[{n}]' if given else '0'};")
            else:
                ty, view = self.fview(n)
                zero = "{0}" if ty == "freg" else "0"
                dec.append(f"{ty} f{n} = {f'c->f[{n}]{view}' if given else zero};")
        if has_br:
            dec.append("uint32_t t_br;")
        out = [f"void fn_{self.va:x}(Ctx *c) {{ /* {self.lib.names.get(self.va, '')} */"]
        out += ["  " + d for d in dec] + [self.views(b) for b in body]
        out.append(f"  guest_trap({self.end:#x}u);")
        if has_br:
            out += ["dispatch:", "  switch (t_br) {"]
            out += [f"    case {i.address:#x}u: goto L{i.address:x};" for i in self.ins]
            out += [f"    default: {self.put(dirty[0] | sp)} guest_call(c, guest_base + t_br); return;", "  }"]
        return "\n".join(out + ["}", ""])

    def views(self, t):
        """fN.s / fN.d / fN.raw -> fN where the local is a plain float or double"""
        def sub(m):
            n = int(m[1])
            return f"f{n}" if self.fview(n)[0] != "freg" else m[0]
        t = re.sub(r"\bf(\d+)\.raw = (\w+);", lambda m: m[0] if self.fview(int(m[1]))[0] == "freg" else
                   f"f{m[1]} = bits2f{min(self.fkind[int(m[1])])}((uint{min(self.fkind[int(m[1])])}_t){m[2]});", t)
        return re.sub(r"\bf(\d+)\.[sd]\b", sub, t)


def is_branch(i):
    return i.mnemonic in ("b", "cbz", "cbnz", "tbz", "tbnz") or i.mnemonic.startswith("b.")


def i_cond(i):
    return i.op_str.rsplit(",", 1)[1].strip()


def translate(a):
    lib = Lib(a.lib)
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    md.detail = True
    fns, errs, calls = [], collections.Counter(), set()
    for va, size in sorted(lib.funcs.items()):
        try:
            f = Fn(lib, md, va, size)
            fns.append((va, f.emit()))
            calls |= f.calls
        except Unsupported as e:
            errs[str(e)] += 1
            print(f"{lib.names[va]}: {e}", file=sys.stderr)
    missing = calls - {v for v, _ in fns}
    if errs or missing:
        sys.exit(f"{sum(errs.values())} functions not translated; {len(missing)} call targets missing")
    size = max(v + m for v, _, m, _, _ in lib.segs)
    img = bytearray(size)
    for v, fs, _, _, d in lib.segs:
        img[v:v + fs] = d[:fs]
    with open(a.o, "w") as o:
        o.write('/* generated by recomp.py; do not edit */\n#include "guest.h"\n\n')
        o.writelines(f"void fn_{v:x}(Ctx *c);\n" for v, _ in fns)
        o.write("\n" + "\n".join(t for _, t in fns))
        o.write(f"\nconst uint32_t guest_image_size = {size:#x}u;\nconst uint8_t guest_image[] = {{")
        o.write(",".join(map(str, img)) + "};\n")
        rel = lib.relocs()
        o.write(f"const uint32_t guest_reloc_count = {len(rel)};\nconst GuestReloc guest_relocs[] = {{")
        o.write(",".join(f"{{{x:#x}u,{y:#x}u}}" for x, y in rel) + ("" if rel else "{0,0}") + "};\n")
        o.write(f"const uint32_t guest_fn_count = {len(fns)};\nconst GuestFn guest_fns[] = {{\n")
        o.writelines(f'  {{{v:#x}u, fn_{v:x}, "{lib.names[v]}"}},\n' for v, _ in fns)
        o.write("};\n")
    print(f"{len(fns)} functions, {sum(lib.funcs[v] for v, _ in fns)} bytes of ARM64 code -> {a.o}")


def coverage(a):
    lib = Lib(a.lib)
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    md.skipdata = True
    tot, bad, why = 0, 0, collections.Counter()
    for s in lib.code:
        data, step = s.data(), 4 << 20
        for off in range(0, len(data), step):
            for _, _, m, ops in md.disasm_lite(data[off:off + step], s["sh_addr"] + off):
                tot += 1
                if not known(m, ops):
                    bad += 1
                    why[m] += 1
    text = sum(s["sh_size"] for s in lib.code)
    print(f"code            {text / 2**20:8.1f} MiB   ({tot} instructions)")
    print(f"memory image    {sum(m for _, _, m, _, _ in lib.segs) / 2**20:8.1f} MiB")
    print(f"function names  {len(lib.funcs):8d}")
    dyn = lib.elf.get_section_by_name(".dynsym")
    print(f"imports         {sum(1 for x in dyn.iter_symbols() if x['st_shndx'] == 'SHN_UNDEF' and x.name) if dyn else 0:8d}")
    print(f"known           {100 * (tot - bad) / max(tot, 1):8.2f} %")
    for m, k in why.most_common(a.top):
        print(f"  missing {m:12} {k:9d}")


def apk(a):
    if not os.path.isfile(a.apk):
        sys.exit(f"No existe el archivo: {a.apk}")
    with zipfile.ZipFile(a.apk) as z, tempfile.TemporaryDirectory() as tmp:
        libs = [i for i in z.infolist() if i.filename.startswith("lib/") and i.filename.endswith(".so")]
        print("ABIs:", ", ".join(sorted({i.filename.split("/")[1] for i in libs})) or "none")
        for k, i in enumerate(sorted(libs, key=lambda i: -i.file_size)):
            print(f"\n{i.filename}  {i.file_size / 2**20:.1f} MiB")
            if i.filename.split("/")[1] != "arm64-v8a":
                continue
            a.lib = os.path.join(tmp, f"{k}.so")             # never the name inside the archive
            with open(a.lib, "wb") as o:
                o.write(z.read(i))
            coverage(a)


p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
sp = p.add_subparsers(required=True)
q = sp.add_parser("translate"); q.add_argument("lib"); q.add_argument("-o", required=True); q.set_defaults(f=translate)
q = sp.add_parser("coverage"); q.add_argument("lib"); q.add_argument("--top", type=int, default=25); q.set_defaults(f=coverage)
q = sp.add_parser("apk"); q.add_argument("apk"); q.add_argument("--top", type=int, default=25); q.set_defaults(f=apk)
a = p.parse_args()
a.f(a)
