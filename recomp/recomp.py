#!/usr/bin/env python3
"""Static recompiler: AArch64 ELF shared object -> C for a 32-bit big-endian host.

  recomp.py translate lib.so -o out.c     translate a library into one file; out.cc, if it catches C++ exceptions
  recomp.py translate game.apk --member libX.so -o folder
                                          a large library, split into many files, of C++ those that catch
  recomp.py imports game.apk              what its libraries still need from Android
  recomp.py coverage  lib.so              how much of a library the translator knows
  recomp.py apk       game.apk            the same for every ARM64 library in your own APK

Guest memory stays little-endian; every access goes through the byte-swapping helpers
in runtime/guest.h. Guest pointers are 64-bit values holding a 32-bit host address.
A function with an instruction the translator does not know becomes a stub that stops the program and
says which one: never a silent guess.
"""
import argparse, bisect, collections, io, itertools, multiprocessing, os, re, struct, sys, time, zipfile
try:
    from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
    from capstone import arm64_const as A
    from elftools.elf.elffile import ELFFile
except ModuleNotFoundError as e:
    sys.exit(f"Falta el modulo de Python '{e.name}'. Instalalo con:\n"
             "  python -m pip install capstone pyelftools")
from neon import Vec, FMINMAX, ROUND, TOINT
from flow import (Flow, decode, NAME, ENDS, HOOKERS, NOP, SP, LR, FLAGS, ARGS, RESULTS, LOST, NEVER_BACK, CALLS, CALLS_FAR, MAY_JUMP, bits, beside_code, by_number, ended, saves)
from throws import CLIMBERS, THROWS, climbers, functions, landings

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
         "ldrsb": "s8", "ldursb": "s8", "ldrsh": "s16", "ldursh": "s16", "ldrsw": "s32", "ldursw": "s32",
         "ldar": None, "ldarb": "u8", "ldarh": "u16", "ldapr": None, "ldaprb": "u8", "ldaprh": "u16"}
STORES = {"str": None, "stur": None, "strb": "u8", "sturb": "u8", "strh": "u16", "sturh": "u16",
          "stlr": None, "stlrb": "u8", "stlrh": "u16"}
NOPS = {"nop", "bti", "paciasp", "autiasp", "hint", "prfm", "prfum", "pacibsp", "autibsp", "pacia1716", "pacib1716", "autia1716", "autib1716", "xpaclri",
        "ic", "dc", "sev", "sevl"}                                   # there is no code to keep out of the cache
FP2 = {"fadd": "+", "fsub": "-", "fmul": "*", "fdiv": "/"}
VECTOR_ONLY = {"fabd", "faddp", "addp", "cmeq", "cmhi", "cmhs", "cmgt", "cmge", "cmlt", "cmle", "cmtst", "shl", "ushr", "sshr",
               "usra", "ssra", "ushl", "sshl", "fcmeq", "fcmgt", "fcmge", "fcmlt", "fcmle", "fmaxnmp", "fminnmp", "fmaxp", "fminp",
               "sqadd", "uqadd", "sqsub", "uqsub", "sqdmulh", "sqrdmulh", "sqxtn", "uqxtn", "sqxtun", "urshr", "srshr", "ursra", "srsra", "sli", "sri",
               "uqshrn", "uqrshrn", "sqshrn", "sqrshrn", "sqshrun", "sqrshrun", "srshl", "urshl", "sqshl", "uqshl", "sqrshl", "uqrshl", "sqshlu",
               "sqabs", "sqneg", "suqadd", "usqadd", "sqdmull", "sqdmlal", "sqdmlsl", "facge", "facgt", "fmulx", "frecps", "frsqrts", "frecpe", "frsqrte"}

SETJMP = {"setjmp", "_setjmp", "sigsetjmp", "__sigsetjmp"}


class Unsupported(Exception):
    pass


class Lib:
    def __init__(self, f, path=None, at=0, link=None):
        path = path or f
        if isinstance(f, str):
            with open(f, "rb") as h:
                f = io.BytesIO(h.read())
        self.elf = ELFFile(f)
        if self.elf["e_machine"] != "EM_AARCH64" or not self.elf.little_endian:
            sys.exit(f"{path}: not a little-endian AArch64 library ({self.elf['e_machine']})")
        self.at, self.soname = at, os.path.basename(str(path))
        self.segs = [(at + s["p_vaddr"], s["p_filesz"], s["p_memsz"], s["p_flags"], s.data())
                     for s in self.elf.iter_segments() if s["p_type"] == "PT_LOAD"]
        self.code = [Code(at + s["sh_addr"], s["sh_size"], s.data()) for s in self.elf.iter_sections()
                     if s["sh_flags"] & 4 and s["sh_type"] == "SHT_PROGBITS"]
        self.funcs, self.names = {}, {}
        for name in (".symtab", ".dynsym"):
            sec = self.elf.get_section_by_name(name)
            for s in sec.iter_symbols() if sec else ():
                if s["st_info"]["type"] == "STT_FUNC" and s["st_shndx"] != "SHN_UNDEF" and s["st_size"]:
                    self.funcs.setdefault(at + s["st_value"], s["st_size"])
                    self.names.setdefault(at + s["st_value"], s.name)

        self.named = len(self.funcs)
        self.eh_functions()
        self.climbers = climbers(self)
        self.image_end = (max(v + m for v, _, m, _, _ in self.segs) + 4095) & ~4095
        self.odd_relocs = collections.Counter()
        dyn, sec = self.elf.get_section_by_name(".dynamic"), self.elf.get_section_by_name(".dynsym")
        self.needed = [t.needed for t in dyn.iter_tags() if t.entry.d_tag == "DT_NEEDED"] if dyn else []
        self.exports = {}                                            # name -> (address, is it a function)
        for s in sec.iter_symbols() if sec else ():
            if s["st_shndx"] not in ("SHN_UNDEF", "SHN_ABS") and s["st_info"]["bind"] != "STB_LOCAL" and s["st_info"]["type"] != "STT_TLS" and s.name:
                self.exports.setdefault(s.name, (at + s["st_value"], s["st_info"]["type"] == "STT_FUNC"))
        init = self.elf.get_section_by_name(".init_array")
        self.init = (at + init["sh_addr"], init["sh_size"] // 8) if init else (0, 0)
        if link is None:                                             # on its own; in a Program, once all are placed
            Program([self])

    def eh_functions(self):
        """Exception tables list every C++ function's start and size, named or not, and where its own table is"""
        sec, self.lsda = self.elf.get_section_by_name(".eh_frame"), {}
        for start, size, table in functions(sec.data(), self.at + sec["sh_addr"]) if sec else ():
            self.funcs.setdefault(start, size)
            self.names.setdefault(start, f"sub_{start:x}")
            if table:
                self.lsda[start] = table

    def landings(self, va):
        """Where an exception goes on in the function at va, if it comes out of a call: see throws.py"""
        t = self.lsda.get(va)
        for v, fs, _, _, d in self.segs if t else ():
            if v <= t < v + fs:
                return landings(d, t - v, v, va)
        return ()

    def needs(self, name):
        return any(s.name == name and s["st_shndx"] == "SHN_UNDEF" for s in self.elf.get_section_by_name(".dynsym").iter_symbols())

    def read(self, va, n):
        for v, fs, _, _, d in self.segs:
            if v <= va and va + n <= v + fs:
                return d[va - v:va - v + n]
        raise ValueError(hex(va))

    def in_code(self, va):
        return any(s["sh_addr"] <= va < s["sh_addr"] + s["sh_size"] for s in self.code)

    def link(self, find):
        self.relocs = self.read_relocs(find)
        self.plt = self.read_plt()
        ours = {self.exports[n][0]: find(n, 0) for n in HOOKERS if n in self.exports} | {a: find(n, 0) for a, n in self.climbers.items()}
        self.plt.update({k: ours.get(t, t) for k, t in self.plt.items()} | ours)
        self.relocs = [(a, ours.get(v, v)) for a, v in self.relocs]

    def read_relocs(self, find):
        """[(address, value)]; find(name, kind) gives the address of what this library does not define"""
        out, base = [], self.at

        def one(off, info, addend, syms):
            t = info & 0xffffffff
            if t == 1027:                                            # RELATIVE
                return out.append((base + off, base + addend))
            if t not in (257, 1025, 1026):                           # not ABS64, GLOB_DAT, JUMP_SLOT
                self.odd_relocs[t] += 1
                return
            s = syms.get_symbol(info >> 32)
            if s["st_shndx"] != "SHN_UNDEF":
                return out.append((base + off, base + s["st_value"] + addend))
            kind = 2 if s["st_info"]["bind"] == "STB_WEAK" else 1 if s["st_info"]["type"] == "STT_OBJECT" else 0
            out.append((base + off, find(s.name, kind) + addend))

        for sec in self.elf.iter_sections():
            kind, d = sec["sh_type"], None
            kind = {0x60000002: "SHT_ANDROID_RELA", 0x6fffff00: "SHT_RELR", 19: "SHT_RELR"}.get(kind, kind)
            if kind not in ("SHT_RELA", "SHT_ANDROID_RELA", "SHT_RELR", "SHT_ANDROID_RELR"):
                continue
            d = sec.data()
            u64 = lambda p: int.from_bytes(d[p:p + 8], "little")
            if kind.endswith("RELR"):                                # an address, then bitmaps of the words after it
                at = 0
                for p in range(0, len(d), 8):
                    v = u64(p)
                    places = [v] if not v & 1 else [at + 8 * n for n in range(63) if v >> (n + 1) & 1]
                    at = v + 8 if not v & 1 else at + 63 * 8
                    out += [(base + x, base + int.from_bytes(self.read(base + x, 8), "little")) for x in places]
                continue
            syms = self.elf.get_section(sec["sh_link"]) if sec["sh_link"] else self.elf.get_section_by_name(".dynsym")
            if kind == "SHT_RELA":
                for p in range(0, len(d), 24):
                    a = u64(p + 16)
                    one(u64(p), u64(p + 8), a - (1 << 64) if a >> 63 else a, syms)
                continue
            if d[:4] != b"APS2":                                     # Android's packed form
                sys.exit(f"{sec.name}: unknown packed relocations")
            pos = 4

            def sleb():
                nonlocal pos
                v = sh = 0
                while True:
                    x = d[pos]
                    pos += 1
                    v |= (x & 127) << sh
                    sh += 7
                    if not x & 128:
                        return v - (1 << sh) if x & 64 else v
            left, off, addend = sleb(), sleb(), 0
            while left > 0:
                n, flags = sleb(), sleb()
                by_info, by_delta, by_addend, has_addend = (flags >> b & 1 for b in range(4))
                delta = sleb() if by_delta else 0
                info = sleb() if by_info else 0
                if has_addend and by_addend:
                    addend += sleb()
                elif not has_addend:
                    addend = 0
                for _ in range(n):
                    off += delta if by_delta else sleb()
                    i = info if by_info else sleb()
                    if has_addend and not by_addend:
                        addend += sleb()
                    one(off, i, addend, syms)
                left -= n
        self.got = dict(out)
        return out

    def read_plt(self):
        """Linker stubs: address -> where the stub jumps"""
        out, md = {}, Cs(CS_ARCH_ARM64, CS_MODE_ARM)
        md.detail = True
        for sec in self.elf.iter_sections():
            if not sec.name.startswith((".plt", ".iplt")):
                continue
            run, page, slot = [], 0, None
            for i in md.disasm(sec.data(), self.at + sec["sh_addr"]):
                run.append(i.address)
                if i.mnemonic == "adrp":
                    page, slot = i.operands[1].imm, None
                elif i.mnemonic == "ldr" and i.op_str.startswith("x17") and i.operands[1].type == OP_MEM:
                    slot = page + i.operands[1].mem.disp
                elif i.mnemonic == "br":
                    if slot in self.got:
                        out.update(dict.fromkeys(run, self.got[slot]))
                    run = []
                elif i.mnemonic == "nop":
                    run = []
        return out


class Program:
    """Libraries side by side in one address space, linked to each other as Android would: what one needs
    is looked for in the libraries it depends on, nearest first, and otherwise it is an import."""
    def __init__(self, libs):
        self.libs, self.imports, index = libs, [], {}
        self.catch = False                                           # whether what is written is C++, which can catch exceptions
        self.image_end = max(l.image_end for l in libs)              # imports get addresses after the image, 16 bytes each
        by_name = {l.soname: l for l in libs}
        self.order, seen, self.literals, self.refs = [], set(), frozenset(), []

        def visit(l):                                                # constructors: a library's needs come first
            if l.soname not in seen:
                seen.add(l.soname)
                for n in l.needed:
                    if n in by_name:
                        visit(by_name[n])
                self.order.append(l)
        for l in libs:
            visit(l)
        for l in libs:
            near = [l]
            for x in near:
                near += [by_name[n] for n in x.needed if n in by_name and by_name[n] not in near]

            def find(name, kind, near=near[1:]):
                for x in near:
                    if name in x.exports and name not in HOOKERS | CLIMBERS:
                        return x.exports[name][0]
                if (name, kind) not in index:
                    index[name, kind] = len(self.imports)
                    self.imports.append((name, kind))
                return self.image_end + 16 * index[name, kind]
            l.link(find)
        merge = lambda k: {x: y for l in libs for x, y in getattr(l, k).items()}
        self.funcs, self.names, self.plt, self.got = merge("funcs"), merge("names"), merge("plt"), merge("got")
        self.segs, self.code, self.relocs = ([x for l in libs for x in getattr(l, k)] for k in ("segs", "code", "relocs"))
        self.odd_relocs = sum((l.odd_relocs for l in libs), collections.Counter())
        for l in libs:
            l.hookable = any(HOOKERS & x.exports.keys() for x in libs) and not HOOKERS & l.exports.keys() and l.soname != "libc++_shared.so"
            l.imports, l.callee, l.import_name = self.imports, self.callee, self.import_name
        self.ranges = [(s["sh_addr"], s["sh_addr"] + s["sh_size"]) for s in self.code]

    def read(self, va, n):
        for l in self.libs:
            if l.at <= va < l.image_end:
                return l.read(va, n)
        raise ValueError(hex(va))

    def in_code(self, va):
        for a, b in self.ranges:
            if a <= va < b:
                return True
        return False

    def stretch(self, va):
        """Where the stretch of code that va is in starts and ends"""
        return next(((a, b) for a, b in self.ranges if a <= va < b), None)

    def landings(self, va):
        return next((l.landings(va) for l in self.libs if l.at <= va < l.image_end), ()) if self.catch else ()

    def table(self, va):
        return next(l.lsda[va] for l in self.libs if va in l.lsda)

    def can_hook(self, va):
        return any(l.hookable and l.at <= va < l.image_end for l in self.libs)

    def callee(self, t):
        """(C function, address still to be translated or None) for a direct call to t"""
        t = self.plt.get(t, t)
        if not 0 <= t < self.image_end + 16 * len(self.imports):          # data taken for code
            raise Unsupported(f"a call to {t:#x}, outside the libraries")
        if t >= self.image_end:
            return f"imp_{(t - self.image_end) // 16}", None
        return f"fn_{t:x}", t

    def import_name(self, t):
        t = self.plt.get(t, t)
        return self.imports[(t - self.image_end) // 16][0] if 0 <= t - self.image_end < 16 * len(self.imports) else None


class Code(dict):
    """A stretch of code: where it ends up, and its bytes"""
    def __init__(self, at, size, data):
        super().__init__(sh_addr=at, sh_size=size)
        self.data = lambda: data


class Odd:
    """What a piece of code that does not keep to the calling convention needs: registers, as bits"""
    def __init__(self, start=0, end=0, to=(), back=()):
        self.start, self.end = start, end                            # expected in the Ctx at the start; to leave there at the end
        self.to, self.back = dict(to), dict(back)                    # by address: to leave for it; to take back from it


class Fn(Flow):
    names = {}                                # capstone's number of a register -> what reg() says, its bit, and the width of the view

    def __init__(self, lib, va, size, loose=False, odd=None):
        """loose: no table says that a function starts here, and size is only how far it could go"""
        self.lib, self.va, self.loose, self.rules = lib, va, loose, odd or Odd()
        self.unknown, self.odd, self.consts, self.leaves, self.looks = [], [], None, {}, 0
        self.used = self.written = self.partial = 0
        self.fkind = {}                       # FP register -> widths this function uses it with
        self.flag = None                      # (kind, width) of the last flag setter in this block
        self.calls, self.ends = set(), set()  # what it calls or jumps to; what it only jumps to
        self.reached(size) if loose else self.all_of(size)
        self.anywhere = "?" in self.jumps.values()

    def lands(self):
        """{address of a call: (where an exception that comes out of it goes on, what is asked of it there)}"""
        out = {}
        for a, b, to, ask in self.lib.landings(self.va):
            for i in self.ins[max(a - self.va, 0) >> 2:max(b - self.va + 3, 0) >> 2]:
                name = self.lib.import_name(i.operands[0].imm) if i.way == CALLS else None
                if i.way >= CALLS and (not name or name in THROWS):  # what Android provides does not throw
                    if self.va <= to < self.stop and to & 3 == 0:
                        out[i.address] = to, ask
                    else:
                        self.astray += 1                             # another function's: not seen so far
        return out

    # ---- operands
    def reg(self, i, r):
        """(kind, number, width)"""
        e = self.names.get(r)
        if e is None:
            n = NAME[r]
            if n in ("xzr", "wzr"):
                e = ("z", 0, 64 if n[0] == "x" else 32), 0, 0
            elif n in ("sp", "wsp"):
                e = ("g", 31, 64 if n == "sp" else 32), SP, 0
            elif n[0] in "xw":
                e = ("g", int(n[1:]), 64 if n[0] == "x" else 32), 1 << int(n[1:]), 0
            elif n[0] in "qbhsd":
                w = {"q": 128, "d": 64, "s": 32, "h": 16, "b": 8}[n[0]]
                e = ("f", int(n[1:]), w), 1 << 32 + int(n[1:]), w if w in (32, 64) else 128
            else:
                raise Unsupported(f"{i.mnemonic} {i.op_str}: vector register {n}")
            self.names[r] = e
        self.used |= e[1]
        if e[2]:
            self.fkind.setdefault(e[0][1], set()).add(e[2])
        return e[0]

    def rd(self, i, r):
        k, n, w = self.reg(i, r)
        if k == "z":
            return "0ull" if w == 64 else "0u"
        if k == "f":
            if w not in (32, 64):
                raise Unsupported(f"{i.mnemonic} {i.op_str}")
            return f"f{n}.s" if w == 32 else f"f{n}.d"
        return f"x{n}" if w == 64 else f"(uint32_t)x{n}"

    def wr(self, i, r, e):
        k, n, w = self.reg(i, r)
        if k == "z":
            return f"(void)({e});"
        self.written |= 1 << (32 + n if k == "f" else n)
        if k == "f":
            return f"f{n}.s = {e};@Z{n}s@" if w == 32 else f"f{n}.d = {e};@Z{n}d@"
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
        k, n, w = self.reg(i, r)
        if w == 128:
            self.written |= 1 << 32 + n
            return f"f{n}.q[0] = ldu64({addr}); f{n}.q[1] = ldu64({addr} + 8);"
        if k == "f" and w < 32:
            self.written |= 1 << 32 + n
            return f"f{n}.raw = ldu{w}({addr}); f{n}.q[1] = 0;"
        if k == "f":
            return self.wr(i, r, f"ldf{w}({addr})")
        if ty is None:
            ty = f"u{w}"
        e = f"ld{ty}({addr})"
        if ty[0] == "s":
            e = f"(uint{w}_t)(int{w}_t){e}"
        return self.wr(i, r, e)

    def store(self, i, r, ty, addr):
        k, n, w = self.reg(i, r)
        if w == 128:
            return f"stu64({addr}, f{n}.q[0]); stu64({addr} + 8, f{n}.q[1]);"
        if k == "f" and w < 32:
            return f"stu{w}({addr}, (uint{w}_t)f{n}.raw);"
        if k == "f":
            return f"stf{w}({addr}, {self.rd(i, r)});"
        ty = ty or f"u{w}"
        return f"st{ty}({addr}, {self.rd(i, r)});"

    # ---- flags
    def setf(self, kind, w, a, b):
        self.flag = (kind, w)
        self.written |= FLAGS
        if kind == "fcmp":
            return f"{{ {'float' if w == 32 else 'double'} a_ = {a}, b_ = {b}; fa{w} = a_; fb{w} = b_; nzcv = f_fcmp(a_, b_); }}"
        return f"ga{w} = {a}; gb{w} = {b}; nzcv = f_{kind}{w}(ga{w}, gb{w});"

    def cond(self, c):
        c = {"cs": "hs", "cc": "lo"}.get(c, c)
        if c in ("al", "nv"):
            return "1"
        self.used |= FLAGS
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
        return f"{{ @INTO{t:x}@ goto L{t:x}; }}" if t in self.where else self.tail(t)

    def tail(self, t):
        name = self.direct(t)
        self.ends.add(t)
        return f"{{ @CALL@{self.extra(t)} {name}(c); return; }}"

    def extra(self, t):
        return f" @TO{t:x}@" if t in self.rules.to else ""

    def direct(self, t):
        name, t = self.lib.callee(t)
        if t is not None:
            self.calls.add(t)
            self.leaves.setdefault(self.k, []).append(t)
        return name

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
        if m == "bl" and self.sets_jump(i):
            return self.setjmp(i)
        if m == "bl":
            t = o[0].imm
            return f"@CALL@{self.extra(t)} {self.direct(t)}(c); @GET@" + (f" @BACK{t:x}@" if t in self.rules.back else "")
        if m == "blr":
            return f"{{ uint32_t t_ = (uint32_t){self.rd(i, o[0].reg)}; @CALL@ guest_call(c, t_); @GET@ }}"
        if m == "br":
            tgt, to = self.rd(i, o[0].reg), self.jumps[i.address]
            if to is None:
                return f"{{ uint32_t t_ = (uint32_t){tgt}; @CALL@ guest_call(c, t_); return; }}"
            if to != "?":
                if len(to) == 1 and to[0] not in self.where:
                    return self.tail(to[0])
                cases = " ".join(f"case {t:#x}u: {self.goto(t)}" for t in to)
                return f"switch ((uint32_t){tgt} - guest_base) {{ {cases} default: guest_trap({i.address:#x}u); }}"
            return f"{{ t_br = (uint32_t){tgt} - guest_base; goto dispatch; }}"
        if m in ("adr", "adrp"):
            return self.wr(i, o[0].reg, f"GUEST({o[1].imm:#x}u)")

        if m in ("dmb", "dsb", "isb"):
            return "__atomic_thread_fence(__ATOMIC_SEQ_CST);"
        if m in ("yield", "wfe", "wfi"):                             # someone waits for another thread
            return "host_relax(1);"
        if m == "clrex":
            return "ex_a = 0;"
        if m == "msr" and i.op_str.startswith(("fpsr", "fpcr")):     # nobody reads the exceptions; tiny numbers are never flushed to zero
            return ";"
        if m == "mrs":
            if i.op_str.endswith(("fpcr", "fpsr")):                  # round to nearest, no exceptions
                return self.wr(i, o[0].reg, "0")
            if i.op_str.endswith("dczid_el0"):                       # "dc zva" is not allowed
                return self.wr(i, o[0].reg, "0x10")
            if i.op_str.endswith("ctr_el0"):                         # cache lines of 64 bytes
                return self.wr(i, o[0].reg, "0x84448004u")
            if i.op_str.endswith("cntvct_el0"):                      # a clock, in nanoseconds
                return self.wr(i, o[0].reg, "guest_ticks()")
            if i.op_str.endswith("cntfrq_el0"):
                return self.wr(i, o[0].reg, "1000000000u")
            if not i.op_str.endswith("tpidr_el0"):
                raise Unsupported(f"{m} {i.op_str}")
            return self.wr(i, o[0].reg, "c->tls")
        x = re.fullmatch(r"(ld|st)(a|l)?xr(b|h)?", m)
        if x:                                                        # exclusives: a compare-and-swap of the value read
            st = x[1] == "st"
            sz = {"b": 8, "h": 16, None: self.width(i, 1 if st else 0)}[x[3]]
            a = f"(uint32_t){self.rd(i, o[-1].mem.base)}"
            if not st:
                return f"ex_a = {a}; ex_v = ldx{sz}(ex_a); {self.wr(i, o[0].reg, 'ex_v')}" + (" ACQUIRE;" if x[2] else "")
            rel = "RELEASE; " if x[2] else ""
            return f"{rel}{{ int ok_ = ex_a == {a} && stx{sz}(ex_a, ex_v, {self.rd(i, o[1].reg)}); ex_a = 0; {self.wr(i, o[0].reg, '!ok_')} }}"
        x = re.fullmatch(r"(ldadd|ldclr|ldeor|ldset|swp|cas|stadd|stclr|steor|stset)(a|l|al)?(b|h)?", m)
        if x:                                                        # one-instruction atomics
            sz = {"b": 8, "h": 16, None: self.width(i, 0)}[x[3]]
            v = f"(uint{sz}_t){self.rd(i, o[0].reg)}"
            head = f"uint32_t a_ = (uint32_t){self.rd(i, o[-1].mem.base)}; uint64_t v_ = {v}, o_; __atomic_thread_fence(__ATOMIC_SEQ_CST); "
            tail = " __atomic_thread_fence(__ATOMIC_SEQ_CST); "
            if x[1] == "cas":                                        # expected and result, new value
                new = f"(uint{sz}_t){self.rd(i, o[1].reg)}"
                return f"{{ {head}uint64_t n_ = {new}; do o_ = ldx{sz}(a_); while (o_ == v_ && !stx{sz}(a_, o_, n_));{tail}{self.wr(i, o[0].reg, 'o_')} }}"
            e = {"add": "o_ + v_", "clr": "o_ & ~v_", "eor": "o_ ^ v_", "set": "o_ | v_", "swp": "v_"}[x[1][-3:]]
            back = "" if x[1][:2] == "st" else self.wr(i, o[1].reg, "o_")
            return f"{{ {head}do o_ = ldx{sz}(a_); while (!stx{sz}(a_, o_, {e}));{tail}{back} }}"
        if m in LOADS and m[2:4] in ("ar", "ap"):
            if not LOADS[m] and self.width(i, 0) == 64:
                return self.wr(i, o[0].reg, f"ldx64({self.mem(i, 1)[0]})") + " ACQUIRE;"
            return self.load(i, o[0].reg, LOADS[m], self.mem(i, 1)[0]) + " ACQUIRE;"
        if m in STORES and m[2:4] == "lr":
            if not STORES[m] and self.width(i, 0) == 64:
                return f"RELEASE; stl64({self.mem(i, 1)[0]}, {self.rd(i, o[0].reg)}); __atomic_thread_fence(__ATOMIC_SEQ_CST);"
            return "RELEASE; " + self.store(i, o[0].reg, STORES[m], self.mem(i, 1)[0]) + " __atomic_thread_fence(__ATOMIC_SEQ_CST);"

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
        if m in ("ldp", "ldpsw", "stp", "ldnp", "stnp"):
            a, pre, post = self.mem(i, 2)
            step = 4 if m == "ldpsw" else self.width(i) // 8
            st = m[0] == "s"
            if st:
                body = self.store(i, o[0].reg, None, "p_") + " " + self.store(i, o[1].reg, None, f"p_ + {step}")
            else:
                ty = "s32" if m == "ldpsw" else None
                body = self.load(i, o[0].reg, ty, "p_") + " " + self.load(i, o[1].reg, ty, f"p_ + {step}")
            return f"{{ {pre} uint32_t p_ = {a}; {'' if st else post} {body} {post if st else ''} }}"

        if m == "movi" and o[0].vas == A.ARM64_VAS_2S and o[1].shift.type in (0, A.ARM64_SFT_LSL):
            # compilers load a scalar float constant this way; both lanes get the value
            r, v = int(NAME[o[0].reg][1:]), o[1].imm << o[1].shift.value
            self.used |= 1 << 32 + r
            self.written |= 1 << 32 + r
            return f"f{r}.raw = {v | v << 32:#x}ull;@Z{r}d@"
        if m == "movi" and not o[0].vas:
            v = o[1].imm & (2**64 - 1)
            return self.wr(i, o[0].reg, "0" if v == 0 else f"bits2f64({v:#x}ull)")
        if m == "fcvt" and "h" in (i.op_str[0], i.op_str.split(", ")[1][0]):          # half precision
            (_, d, dw), (_, n, nw) = self.reg(i, o[0].reg), self.reg(i, o[1].reg)
            if nw == 64:                                             # rounding twice would not be the same
                raise Unsupported(f"{m} {i.op_str}")
            for r, z in ((d, dw), (n, nw)):
                if z == 16:
                    self.fkind.setdefault(r, set()).add(128)
            if nw == 16:
                return self.wr(i, o[0].reg, f"half_to_float((uint16_t)f{n}.q[0])")
            self.written |= 1 << 32 + d
            return f"{{ uint32_t h_ = float_to_half({self.rd(i, o[1].reg)}); f{d}.q[0] = h_; f{d}.q[1] = 0; }}"
        if any(x.type == OP_REG and (x.vas or NAME[x.reg][0] in "vbhq") for x in o) or m in VECTOR_ONLY or \
                (m in ("add", "sub", "neg", "abs") and NAME[o[0].reg][0] == "d") or \
                (m in ("scvtf", "ucvtf", *TOINT) and all(NAME[x.reg][0] in "sd" for x in o[:2])):
            return Vec(self, i, Unsupported).run()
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
        if m == "cls":
            return W(f"clz{w}({V(1)} ^ asr{w}({V(1)}, 1)) - 1")
        if m == "clz":
            return W(f"clz{w}({V(1)})")
        if m == "rev32":
            return W(f"ror64(rev_64({V(1)}), 32)")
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
        if m in ("scvtf", "ucvtf"):
            sw = self.reg(i, o[1].reg)[2]
            ft = "float" if w == 32 else "double"
            scale = f" * ({ft}){2.0 ** -o[2].imm!r}" if n == 3 else ""       # fixed point: #fbits
            return W(f"({ft})({'' if m[0] == 's' else 'u'}int{sw}_t){R(1)}{scale}")
        if m in ("fcvtzs", "fcvtzu") and not fpdst:
            scale = f" * {2.0 ** o[2].imm!r}" if n == 3 else ""
            return W(f"{m}{w}((double){R(1)}{scale})")
        if m in TOINT and not fpdst:
            return W(f"fcvtz{m[-1]}{w}(__builtin_{TOINT[m]}((double){R(1)}))")
        if m in ROUND:
            return W(f"__builtin_{ROUND[m]}{sfx}({R(1)})")
        if m in FMINMAX:
            return W(f"{FMINMAX[m]}{sfx}({R(1)}, {R(2)})")
        if m in ("fccmp", "fccmpe"):
            c = self.cond(i_cond(i))
            f = self.setf("fcmp", w, R(0), R(1))
            self.flag = None
            return f"if ({c}) {{ {f} }} else nzcv = {o[2].imm};"
        if m in ("adcs", "sbcs", "ngcs"):
            a, b = (V(1), V(2)) if m != "ngcs" else ("0", V(1))
            self.flag = None
            self.used |= FLAGS
            self.written |= FLAGS
            return (f"{{ {T} a_ = {a}, b_ = {'' if m == 'adcs' else '~'}{b}; uint32_t in_ = nzcv >> 1 & 1; "
                    f"nzcv = f_adc{w}(a_, b_, in_); {W('a_ + b_ + in_')} }}")
        if m in ("adc", "sbc", "ngc"):
            a, b = (V(1), V(2)) if m != "ngc" else ("0", V(1))
            self.used |= FLAGS
            return W(f"{a} + {'' if m == 'adc' else '~'}{b} + (nzcv >> 1 & 1)")
        if m == "fcvt":
            return W(f"({'float' if w == 32 else 'double'}){R(1)}")
        raise Unsupported(f"{m} {i.op_str}")

    # ---- registers across calls
    # Every function keeps its registers in C locals; the Ctx only carries what the ARM64 calling
    # convention passes: arguments, results and sp. x19-x28 and d8-d15 belong to whoever set them, so
    # they never travel, and the rest is dead at a call. Code that breaks the convention (half of a function
    # that was cut in two, hand-written assembly, fragments shared between functions) says so in self.rules.
    def sets_jump(self, i):
        return i.mnemonic == "bl" and self.lib.import_name(i.operands[0].imm) in SETJMP

    def setjmp(self, i):
        """Must happen in this very C function. What the guest expects to find again, x19 to x29, sp and
        d8 to d15, goes into its jmp_buf (256 bytes, enough), after what GCC needs for its own jump."""
        self.used |= 1 | SP
        self.written |= 1
        return ("{ volatile uint32_t jb_ = (uint32_t)x0; uint32_t j_ = jb_; @KEEP@ "
                "if (__builtin_setjmp(PTR(void *, j_))) { j_ = jb_; x0 = ldu32(j_ + 32); } else x0 = 0; "
                "j_ = jb_; @BACK@ c->x[0] = x0; }")

    def keep(self, used, back):
        out = []
        for k, n in bits(used):
            if k == "x" and (19 <= n <= 29 or n == 31):
                a = f"j_ + {40 + 8 * (n - 19 if n < 31 else 11)}"
                out.append(f"x{n} = ldu64({a});" if back else f"stu64({a}, x{n});")
            if k == "f" and 8 <= n <= 15:
                a, ty = f"j_ + {136 + 8 * (n - 8)}", self.fview(n)[0]
                if ty == "freg":
                    out.append(f"f{n}.raw = ldu64({a}); f{n}.q[1] = 0;" if back else f"stu64({a}, f{n}.raw);")
                else:
                    z = 32 if ty == "float" else 64
                    out.append(f"f{n} = ldf{z}({a});" if back else f"stf{z}({a}, f{n});")
        return " ".join(out)

    def dirty_sets(self, everything):
        """(per block, per loop's header): ARGS written since entry or the last call, so not in the
        Ctx yet; and those to store on the way into a loop. When every way back to a loop's header has
        gone through a call, only the way in carries unsaved values: storing them there, once, beats
        storing them at the call in every round."""
        first, ins, facts, change, calls = self.first, self.ins, self.facts, [], False
        if self.anywhere:                                            # a jump table: anything may lead anywhere
            return [everything & ARGS] * len(first), {}
        for k, end in zip(first, first[1:] + [len(ins)]):
            keep, w = -1, 0
            for k in range(k, end):
                if ins[k].way >= CALLS:
                    keep, w, calls = 0, 0, True
                else:
                    w |= facts[k][1]
            change.append((keep, w & ARGS))
        heads = [t for t, ps in enumerate(self.before) if ps and max(ps) >= t] if calls else []
        cut = {}
        while True:
            into, seen, work = [0] * len(first), bytearray(len(first)), [0]
            seen[0] = 1
            while work:
                b = work.pop()
                out = into[b] & change[b][0] | change[b][1]
                for t in self.after[b]:
                    new = out & ~cut.get(t, 0)
                    if not seen[t] or new & ~into[t]:
                        seen[t] = 1
                        into[t] |= new
                        work.append(t)
            grew = False
            for t in heads:
                back = 0
                for p in self.before[t]:
                    if p >= t:
                        back |= into[p] & change[p][0] | change[p][1]
                more = into[t] & ~back
                if more:
                    cut[t] = cut.get(t, 0) | more
                    grew = True
            if not grew:
                return into, {first[t]: r for t, r in cut.items()}

    def put(self, mask):
        out = []
        for k, n in bits(mask):
            out.append(f"c->x[{n}] = x{n};" if k == "x" else "c->nzcv = nzcv;" if k == "n" else f"c->f[{n}]{self.fview(n)[1]} = f{n}{self.fview(n)[2]};")
        return " ".join(out)

    def get(self, mask):
        out = []
        for k, n in bits(mask):
            out.append(f"x{n} = c->x[{n}];" if k == "x" else "nzcv = c->nzcv;" if k == "n" else f"f{n}{self.fview(n)[2]} = c->f[{n}]{self.fview(n)[1]};")
        return " ".join(out)

    def fview(self, n):
        """(C type, Ctx member, local member): a plain float or double when the function uses only that view"""
        kinds = self.fkind.get(n, set())
        if len(kinds) == 1 and 128 not in kinds:
            return ("float", ".s", "") if 32 in kinds else ("double", ".d", "")
        return ("freg", "", "") if 128 in kinds or not kinds else ("freg", ".raw", ".raw")

    def say(self, i):
        """(registers used, registers set, C, registers set only in part, views of the FP registers, last flag setter from
        here on or 0 if it is still the same) for an instruction"""
        kinds, self.fkind = self.fkind, {}
        self.used = self.written = self.partial = 0
        try:
            t = f"guest_trap({i.address:#x}u);" if i.mnemonic == ".word" else self.one(i)
        except Unsupported as e:                                     # matters only if the program gets there
            why = str(e).replace("\\", "").replace('"', "'")
            self.unknown.append(why)
            self.fkind = kinds
            return self.used, self.written, f'guest_stop("{i.address:#x}: {why}");', self.partial, (), self.flag if self.written & FLAGS else 0
        flag = self.flag if self.written & FLAGS else 0
        if i.way >= CALLS:
            flag = None
            self.written |= LR
        e = self.used, self.written, t, self.partial, tuple(self.fkind.items()), flag
        self.fkind = kinds
        return e

    def emit(self):
        led, anywhere, rules, ins = self.led | {0}, self.anywhere, self.rules, self.ins
        facts, everything, wrote, fkind, flag, n = [], 0, 0, self.fkind, None, len(ins)
        self.facts = facts
        for k, i in enumerate(ins):
            if anywhere or k in led:
                flag = None
            said = i.said
            e = said and (said.get(0) or said.get(flag))
            if not e:
                self.k, self.flag = k, flag
                bad = len(self.unknown)
                e = self.say(i)
                if said is not None and len(self.unknown) == bad:    # the same word means the same elsewhere, if the flags come from the same
                    said[flag if e[0] & FLAGS else 0] = e
            if e[5] != 0:
                flag = e[5]
            for r, w in e[4]:
                if r in fkind:
                    fkind[r] |= w
                else:
                    fkind[r] = set(w)
            if (i.way <= MAY_JUMP or i.way >= CALLS) and (k + 1 == n and self.loose or k + 1 < n and ins[k + 1].address != i.address + 4):
                on = i.address + 4                                   # it goes on where another function starts, or never gets there
                self.k = k
                e = (*e[:2], e[2] + " " + (self.tail(on) if on == self.stop and i.way < CALLS and self.lib.in_code(on) else f"guest_trap({on:#x}u);"), *e[3:])
            facts.append(e)
            everything |= e[0] | e[1]
            wrote |= e[1]
        if len(self.unknown) * 8 > n:                                # hardly code
            raise Unsupported(self.unknown[0])
        for m in (rules.start, rules.end, *rules.to.values(), *rules.back.values()):
            everything |= m
            for kind, r in bits(m):
                if kind == "f":                                      # all of it
                    fkind.setdefault(r, set()).add(128)
        self.wrote, used, sp = wrote, everything & ~FLAGS, everything & SP
        into, enter = self.dirty_sets(wrote)
        body, args, block, land, pads = [], ARGS, 0, self.land, {}
        for k, i in enumerate(ins):
            e = facts[k]
            t = e[2]
            if k in self.block:
                b = self.block[k]
                if k in enter and b and b - 1 in self.before[b]:
                    body.append("  " + self.put(block & enter[k]))   # falling into a loop
                block = into[b]
            if k in led or anywhere:
                body.append(f"L{i.address:x}:")
            if i.address in land and "@GET@" in t:                   # C++ does not let its try blocks be jumped into, so each call has one
                call, _, rest = t.partition("@GET@")
                if i.way == CALLS_FAR:                               # { ... }
                    call, rest = call[2:], rest[2:]
                t = f"try {{ {call}}} catch (...) {{ goto P{pads.setdefault(land[i.address], len(pads))}; }} @GET@{rest}"
            d = block                                                # what the Ctx lacks before this, and after
            block = 0 if i.way >= CALLS else block | e[1] & args
            if "@" in t:
                if "@INTO" in t:
                    t = re.sub(r"@INTO([0-9a-f]+)@", lambda m: self.put(block & enter.get(self.where[int(m[1], 16)], 0)), t)
                if "@CALL@" in t:
                    t = t.replace("@CALL@", self.put(d | sp))
                if rules.to:
                    t = re.sub(r"@TO([0-9a-f]+)@", lambda m: self.put(rules.to[int(m[1], 16)] & ~d), t)
                if rules.back:
                    t = re.sub(r"@BACK([0-9a-f]+)@", lambda m: self.get(rules.back[int(m[1], 16)]), t)
                if "@RET@" in t:
                    t = t.replace("@RET@", self.put(d & RESULTS | rules.end))
                if "@KEEP@" in t:
                    body.append("  " + t.replace("@KEEP@", self.keep(used, False)).replace("@BACK@", self.keep(used, True)))
                    continue
                if "@GET@" in t:
                    t = t.replace("@GET@", self.get(used & RESULTS))
            body.append("  " + (self.views(t) if (e[0] | e[1]) >> 32 & 0xffffffff else t))
        given = ARGS | SP | rules.start
        dec = [f"uint32_t nzcv = {'c->nzcv' if given & FLAGS else 0}, ga32 = 0, gb32 = 0; uint64_t ga64 = 0, gb64 = 0;",
               "float fa32 = 0, fb32 = 0; double fa64 = 0, fb64 = 0;",
               "uint32_t ex_a = 0; uint64_t ex_v = 0; (void)ex_a; (void)ex_v;",
               "(void)nzcv; (void)ga32; (void)gb32; (void)ga64; (void)gb64; (void)fa32; (void)fb32; (void)fa64; (void)fb64;"]
        for k, n in bits(used):
            here = given >> (n if k == "x" else 32 + n) & 1
            if k == "x":
                dec.append(f"uint64_t x{n} = {f'c->x[{n}]' if here else '0'};")
            else:
                ty = self.fview(n)[0]
                dec.append(f"{ty} f{n} = {f'c->f[{n}]' + {'float': '.s', 'double': '.d'}.get(ty, '') if here else '{0}' if ty == 'freg' else '0'};")
        if anywhere:
            dec.append("uint32_t t_br;")
        out = [f"void fn_{self.va:x}(Ctx *c) {{ /* {self.lib.names.get(self.va, '')} */"]
        if self.lib.can_hook(self.va):                               # one byte tells most functions that nobody replaced them
            out.append(f"  if (__builtin_expect(guest_hooks[{(self.va >> 2) & 0xffff:#x}], 0) && guest_hooked(c, {self.va:#x}u)) return;")
        out += ["  " + d for d in dec] + body
        if ins[-1].mnemonic not in ENDS and not self.loose:
            out.append(f"  guest_trap({self.end:#x}u);")
        for (to, ask), n in pads.items():                            # as after a call: what changes is in the Ctx, x0 and x1
            out.append(f"P{n}: guest_caught(c, {self.lib.table(self.va) if ask else 0:#x}u, {ask}); {self.get(used & 3)} goto L{to:x};")
        if anywhere:
            out += ["dispatch:", "  switch (t_br) {"]
            out += [f"    case {i.address:#x}u: goto L{i.address:x};" for i in ins]
            out += [f"    default: {self.put(everything)} guest_call(c, guest_base + t_br); return;", "  }"]
        return "\n".join(out + ["}", ""])

    def info(self):
        """(registers it expects at its start, what each thing it leads to can not count on, registers it reads after a
        call that loses them, registers it saves, what it only jumps to); None if it keeps to the calling convention"""
        if self.loose:
            return (*self.needs(), self.ends)
        if self.anywhere:
            return None
        start, to, back, own = self.needs()
        if own or self.wrote & SP:                                   # a whole function with a frame: what it reads unset is junk that it does not use
            start = 0
        return (start & ~LR, to, back, own, self.ends) if start or back or not own and not self.wrote & SP else None

    def views(self, t):
        """fN.s / fN.d / fN.raw -> fN where the local is a plain float or double. Where it is a whole
        register, writing the low part clears the rest, as on ARM64 (@Z..@)."""
        def clear(m):
            n, kinds = m[1], self.fkind.get(int(m[1]), set())
            if self.fview(int(n))[0] != "freg":
                return ""
            return (f" f{n}.hi_ = 0;" if m[2] == "s" else "") + (f" f{n}.q[1] = 0;" if 128 in kinds else "")
        t = re.sub(r"@Z(\d+)([sd])@", clear, t)
        def sub(m):
            n = int(m[1])
            return f"f{n}" if self.fview(n)[0] != "freg" else m[0]
        t = re.sub(r"\bf(\d+)\.raw = (\w+);", lambda m: m[0] if self.fview(int(m[1]))[0] == "freg" else
                   f"f{m[1]} = bits2f{min(self.fkind[int(m[1])])}((uint{min(self.fkind[int(m[1])])}_t){m[2]});", t)
        return re.sub(r"\bf(\d+)\.[sd]\b", sub, t)


def i_cond(i):
    return i.op_str.rsplit(",", 1)[1].strip()


def open_lib(paths, members):
    """The libraries at these paths or, from an APK, these members, one after another in memory"""
    files, libs, at = [], [], 0
    for path in paths.split(","):
        if not zipfile.is_zipfile(path):
            files.append((path, path))
            continue
        with zipfile.ZipFile(path) as z:
            for member in members.split(","):
                name = f"lib/arm64-v8a/{member}"
                if name not in z.namelist():
                    sys.exit(f"{path}: no {name}")
                files.append((io.BytesIO(z.read(name)), name))
    for f, name in files:
        libs.append(Lib(f, name, at, link=False))
        at = (libs[-1].image_end + 0xffff) & ~0xffff
    return Program(libs)


def worker_start(path, member, literals, refs, catch):
    global W_LIB
    W_LIB = open_lib(path, member)
    W_LIB.literals, W_LIB.refs, W_LIB.catch = literals, refs, catch


class Done:
    """What a worker says about a function"""
    __slots__ = "va size loose text calls why odd unknown info wrote spans long lands astray".split()


def one_function(va, size, loose=False, rules=None):
    d = Done()
    d.va, d.size, d.loose, d.calls, d.why, d.odd, d.unknown, d.info, d.wrote, d.spans, d.long, d.lands, d.astray = va, size, loose, (), None, 0, [], None, 0, [], 0, 0, 0
    try:
        f = Fn(W_LIB, va, size, loose, rules)
        d.text = f.emit()
        d.calls, d.odd, d.unknown, d.wrote, d.long, d.lands = tuple(f.calls), f.odd if f.anywhere else 0, f.unknown, f.wrote & LOST, len(f.ins), len(f.land)
        d.astray = f.astray
        d.info, d.spans = None if rules else f.info(), f.spans() if loose else []
    except Exception as e:                                           # not only Unsupported: data taken for code can say anything
        d.why = (str(e) if isinstance(e, Unsupported) else f"{type(e).__name__} {e}").replace("\\", "").replace('"', "'")
        d.text = f'void fn_{va:x}(Ctx *c) {{ (void)c; guest_stop("{W_LIB.names.get(va, hex(va))}: {d.why}"); }}\n'
    return d


def begins(lib, t, sure=()):
    """Whether t looks like the start of a function: after the end of another"""
    if t in lib.funcs or t in sure or t in (a for a, _ in lib.ranges) or t - 4 in lib.literals:
        return True
    w = int.from_bytes(lib.read(t - 4, 4), "little")
    if w >> 26 == 0x25:                                              # a call that never returns can end one without a ret
        v = w & 0x3ffffff
        return lib.import_name(t - 4 + ((v - ((v & 1 << 25) << 1)) << 2)) in NEVER_BACK
    return ended(w)


def sweep(at, end):
    """The functions in a stretch of code that nothing leads to"""
    out, word = [], lambda t: int.from_bytes(W_LIB.read(t, 4), "little")
    while at < end:
        w = word(at)
        if w == NOP or w >> 16 == 0 or at in W_LIB.literals and not saves(w) or not (begins(W_LIB, at) or saves(w)):       # padding, data
            at += 4
            continue
        d = one_function(at, end - at, True)
        if d.why or d.unknown or d.long > 50000 or not all(W_LIB.in_code(t) and t & 3 == 0 for t in d.calls):       # hardly code
            at += 4
            continue
        if d.odd and len(d.text) > 400000:                           # a jump to anywhere in it: hours for the compiler
            d.why, d.calls, d.odd = "a long one with a jump not recognised", (), 0
            d.text = f'void fn_{at:x}(Ctx *c) {{ (void)c; guest_stop("{at:#x}: a jump not recognised"); }}\n'
        out.append(d)
        at = d.spans[0][1]
    return out


def worker(job):
    kind, what = job
    return sweep(*what) if kind == "sweep" else [one_function(*x) for x in what]


def expectations(info, calls, wrote):
    """The rules for each piece of code that leaves the calling convention, and for those that lead to it"""
    users, need = collections.defaultdict(set), {f: i[0] for f, i in info.items() if i[0]}
    for f, ts in calls.items():
        for t in ts:
            if t in info:
                users[t].add(f)
    work = list(need)
    while work:                                                      # what one passes on without looking at, it needs too
        g = work.pop()
        for f in users[g]:
            if f in info and (g in info[f][4] or not info[f][3]):    # but a function that saves registers calls others by the rules
                m = need[g] & info[f][1].get(g, 0) & ~info[f][3] & ~(0 if g in info[f][4] else LR)
                if m & ~need.get(f, 0):
                    need[f] = need.get(f, 0) | m
                    work.append(f)

    def sets(g, seen):
        m = wrote.get(g, 0)
        for h in calls.get(g, ()):
            if h in info and h not in seen:
                seen.add(h)
                m |= sets(h, seen)
        return m
    give, take = collections.defaultdict(int), collections.defaultdict(dict)
    work = [(f, g, m) for f, i in info.items() for g, m in i[2].items()]
    while work:                                                      # f reads m after calling g
        f, g, m = work.pop()
        m &= sets(g, {g}) if g in info and not info[g][3] else 0     # one with a frame gives back what the rules say, if it comes back
        if m & ~take[f].get(g, 0):
            take[f][g] = take[f].get(g, 0) | m
            give[g] |= m
            work += [(g, h, m) for h in calls[g] if h in info]
    rules = {}
    for f in {*need, *give, *take} | {f for g in need for f in users[g]}:
        jumps = info[f][4] if f in info else calls[f]
        rules[f] = Odd(need.get(f, 0), give.get(f, 0), {t: need[t] for t in calls[f] if t in need}, {g: m for g, m in take.get(f, {}).items() if m and g not in jumps})
    return {f: r for f, r in rules.items() if r.start or r.end or r.to or r.back}


def translate(a):
    t0, lib = time.time(), open_lib(a.lib, a.member)
    whole, catch = not a.o.endswith((".c", ".cc")), not a.o.endswith(".c")
    named = by_number(lib)
    taken, lib.literals, lib.refs, sure, maybe = beside_code(lib)
    known, sure, maybe = sorted(lib.funcs), {t for t in sure if lib.in_code(t)} - lib.plt.keys(), maybe - lib.plt.keys()

    def inside(t):
        """Whether t is in a known function, past its start"""
        k = bisect.bisect_right(known, t) - 1
        return k >= 0 and known[k] < t < known[k] + lib.funcs[known[k]]

    def starts(t):
        """The same as begins(), but if the tables say that it is inside a function it must also save registers"""
        s = saves(int.from_bytes(lib.read(t, 4), "little"))
        return begins(lib, t, sure) and (s or not inside(t) or t in sure) or s and not inside(t)
    pointers = {t for _, t in lib.relocs if t < lib.image_end and lib.in_code(t) and t & 3 == 0}
    new = {t for t in named if t not in lib.funcs and t not in pointers and starts(t)}
    new |= {t for t, for_sure in taken.items() if t not in pointers and t not in lib.funcs and (starts(t) or for_sure and not inside(t))}
    fences = sorted({*known, *(t for t in sure if not inside(t)), *(t for t in maybe | pointers if lib.in_code(t) and not inside(t) and begins(lib, t))})

    def room(t):
        """How far code that starts at t could go: to the end of the function it is in, or to where another starts"""
        k = bisect.bisect_right(known, t) - 1
        if k >= 0 and t < known[k] + lib.funcs[known[k]]:
            return known[k] + lib.funcs[known[k]] - t
        k = bisect.bisect_right(fences, t)
        return min(lib.stretch(t)[1], fences[k] if k < len(fences) else 1 << 62) - t

    done, errs, wild, partly, info, calls, wrote, jobs, lands = {}, collections.Counter(), {}, {}, {}, {}, {}, {}, {}
    spans, swept, doubtful, middle, guessed = [], None, set(), set(), 0
    pool = multiprocessing.Pool(a.jobs, worker_start, (a.lib, a.member, lib.literals, lib.refs, catch)) if whole else None
    if not whole:
        worker_start(a.lib, a.member, lib.literals, lib.refs, catch)

    def run(todo):
        for n, res in enumerate(pool.imap_unordered(worker, todo) if pool else map(worker, todo)):
            for d in res:
                yield d
            if whole and sys.stderr.isatty():
                print(f"\r{len(done)} functions, {time.time() - t0:.0f} s ", end="", file=sys.stderr, flush=True)

    def keep(d):
        done[d.va] = d.text
        if d.odd:
            wild[d.va] = d.odd[0]
        if d.unknown:
            partly[d.va] = d.unknown[0]
        if d.why:
            errs[d.va] = d.why
        if d.lands or d.astray:
            lands[d.va] = d.lands, d.astray
    cut = lambda v, n: [("each", v[k:k + n]) for k in range(0, len(v), n)]
    todo = cut([(t, room(t), True) for t in sorted((sure | pointers | new) - set(known))], 40) + cut([(t, lib.funcs[t]) for t in known], 200)
    while todo:
        wanted = set()
        for d in run(todo):
            if d.va in done:
                continue
            keep(d)
            calls[d.va], wrote[d.va], jobs[d.va] = d.calls, d.wrote, (d.va, d.size, d.loose)
            if d.info:
                info[d.va] = d.info
            spans += d.spans
            if swept is not None:                                    # data taken for code can call the middle of a function
                swept += 1
                doubtful.add(d.va)
                middle |= {t for t in d.calls if t not in done and lib.in_code(t) and not begins(lib, t, sure)}
            wanted.update(d.calls)
        todo = []
        for t in sorted(wanted - set(done) - middle):
            if lib.in_code(t):
                todo.append((t, room(t), True))
            else:
                errs[t] = "a call outside the code"
                done[t] = f'void fn_{t:x}(Ctx *c) {{ (void)c; guest_stop("{t:#x}: not code"); }}\n'
        guessed, todo = guessed + len(todo), cut(todo, 40)
        if not todo and swept is None and (named or a.sweep):        # what the mod could still ask for in some other way
            swept, at = 0, 0
            covered = sorted(spans + [(t, t + lib.funcs[t]) for t in known])
            for lo, hi in sorted(lib.ranges):
                at = max(at, lo)
                for x, y in covered[bisect.bisect_left(covered, (lo, 0)):] + [(hi, hi)]:
                    if x >= hi:
                        x = y = hi
                    if x > at:
                        todo.append(("sweep", (at, x)))
                    at = max(at, y)
                    if x == hi:
                        break
    for t in sorted(middle - set(done)):
        done[t] = f'void fn_{t:x}(Ctx *c) {{ (void)c; guest_stop("{t:#x}: the middle of a function"); }}\n'
    rules = {f: r for f, r in expectations(info, calls, wrote).items() if f not in errs}
    for d in run(cut([(*jobs[f], r) for f, r in sorted(rules.items())], 20)):
        keep(d)
    if pool:
        pool.close()
    img = bytearray(max(v + fs for v, fs, _, _, _ in lib.segs))
    for v, fs, _, _, d in lib.segs:
        img[v:v + fs] = d[:fs]
    order, q = sorted(done), lambda s: '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'
    head = lambda protos, catch=False: ('/* generated by recomp.py; do not edit */\n' + (
        '#include <stdint.h>\n#include <string.h>\nextern "C" {\n#include "guest.h"\nvoid guest_caught(Ctx *c, uint32_t table, uint32_t ask);\n' + protos + "}\n" if catch else
        '#include "guest.h"\n' + protos))                             # only C++ can catch, and only what needs it is C++
    protos = "".join(f"void fn_{v:x}(Ctx *c);\n" for v in order) + "".join(f"void imp_{k}(Ctx *c);\n" for k in range(len(lib.imports)))
    tab = [f"\nconst uint32_t guest_image_size = {lib.image_end + 16 * len(lib.imports):#x}u, guest_image_bytes = {len(img):#x}u;\n"]
    if whole:
        tab.append('__asm__(".section .rodata\\n.balign 16\\n.globl guest_image\\nguest_image: .incbin \\"image.bin\\"\\n.previous");\n')
    else:
        tab.append(f"const uint8_t guest_image[] = {{{','.join(map(str, img))}}};\n")
    tab.append(f"const uint32_t guest_reloc_count = {len(lib.relocs)};\nconst GuestReloc guest_relocs[] = {{")
    tab.append(",".join(f"{{{x:#x}u,{y & 0xffffffff:#x}u}}" for x, y in lib.relocs) + ("" if lib.relocs else "{0,0}") + "};\n")
    tab.append(f"const uint32_t guest_fn_count = {len(order)};\nconst GuestFn guest_fns[] = {{\n")
    tab += [f"  {{{v:#x}u, fn_{v:x}, {q(lib.names[v]) if v in lib.names else 0}}},\n" for v in order]
    tab.append(f"}};\nconst uint32_t guest_import_count = {len(lib.imports)}, guest_import_base = {lib.image_end:#x}u;\n")
    tab += [f"void imp_{k}(Ctx *c) {{ guest_import(c, {k}); }}\n" for k in range(len(lib.imports))]
    tab.append("const GuestImport guest_imports[] = {\n" + "".join(f"  {{{q(n)}, imp_{k}, {kind}}},\n" for k, (n, kind) in enumerate(lib.imports)) + "  {0, 0, 0}};\n")
    tab.append(f"const uint32_t guest_lib_count = {len(lib.libs)};\nconst GuestLib guest_libs[] = {{     /* in the order their constructors run */\n")
    tab += [f"  {{{q(l.soname)}, {l.at:#x}u, {l.image_end:#x}u, {l.init[0]:#x}u, {l.init[1]}}},\n" for l in lib.order]
    data = [(n, v) for l in lib.libs for n, (v, code) in l.exports.items() if not code]
    tab.append(f"}};\nconst uint32_t guest_data_count = {len(data)};\nconst GuestData guest_exports[] = {{\n")
    tab += [f"  {{{q(n)}, {v:#x}u}},\n" for n, v in data] + ["  {0, 0}};\n"]
    if whole:
        os.makedirs(a.o, exist_ok=True)
        put = lambda name, data: open(os.path.join(a.o, name), "wb").write(data if isinstance(data, bytes) else data.encode())
        put("image.bin", bytes(img))
        put("tables.c", head(protos) + "".join(tab))
        parts = set()                                                # by address, so that a new function changes only its own part
        for p, vas in itertools.groupby(order, lambda v: v // (a.part << 10)):
            vas = list(vas)
            text, name = "\n".join(done[v] for v in vas), f"part{p:03}.c" + "c" * any(lands.get(v, (0,))[0] for v in vas)
            parts.add(name)
            used = sorted(set(re.findall(r"\b((?:fn|imp)_[0-9a-f]+)\(", text)))
            put(name, head("".join(f"void {u}(Ctx *c);\n" for u in used), name.endswith("cc")) + "\n" + text)
        put("named.txt", "".join(f"{t:#x}\n" for t in sorted(named)))
        for n in os.listdir(a.o):                                    # parts left by an earlier, longer translation would be linked too
            if re.fullmatch(r"part\d{3,}\.cc?", n) and n not in parts:
                os.remove(os.path.join(a.o, n))
        where = f"{a.o}{os.sep}: {len(parts)} parts"
    else:
        with open(a.o, "w") as o:
            o.write(head(protos, catch) + "\n" + "\n".join(done[v] for v in order) + "".join(tab))
        where = a.o
    print(f"{len(order)} functions ({len(jobs) - len(known) - (swept or 0)} found by following calls and pointers), {len(errs)} left as stubs -> {where}")
    print(f"{len(lib.imports)} imports, {len(lib.relocs)} relocations, {len(wild)} functions with an unrecognised jump, "
          f"{sum(map(len, done.values())) / 2**20:.1f} MiB of C, {time.time() - t0:.0f} s")
    if lands:
        lost = sum(n for _, n in lands.values())
        print(f"C++ exceptions: {len(lands)} functions go on after one, from {sum(n for n, _ in lands.values())} calls" + (f"; {lost} CALLS MORE do it in another function, and that is not done" if lost else ""))
        for l in lib.libs:
            named_ones = {v for v in l.climbers if l.names.get(v) in CLIMBERS}
            told = ", ".join(f"{v:#x} {n[8:]}" for v, n in sorted(l.climbers.items()) if v not in named_ones)
            if told or l.lsda and not l.climbers:
                print(f"  {l.soname}: " + (f"told by their code: {told}" if told else "it throws them with another library's functions" if l.needs("_Unwind_Resume") else "NOTHING FOUND THAT THROWS THEM"))
    if named:
        print(f"the mod names {len(named)} places of the game: {len(named & lib.funcs.keys())} known functions, {len(named & done.keys() - lib.funcs.keys())} new ones; {swept} more functions in code that nothing names")
    if rules:
        print(f"{sum(1 for r in rules.values() if r.start or r.end)} pieces of code that expect more than a call passes, and {sum(1 for r in rules.values() if not r.start and not r.end)} that lead to them")
    shapes = collections.defaultdict(list)
    for va, (why, near) in sorted(wild.items()):
        shapes[re.sub(r"0x[0-9a-f]+|\b\d+\b", "N", why)].append((va, near))
    for why, s in sorted(shapes.items(), key=lambda x: len(x[1]), reverse=True)[:6] if whole else ():
        print(f"  jump, {len(s)} like {s[0][0]:#x}: {why} | {s[0][1]}")
    if lib.odd_relocs:
        print("relocation types not handled:", dict(lib.odd_relocs))
    for va, why in sorted(errs.items())[:a.top if whole else None]:
        print(f"  stub {lib.names.get(va, hex(va))}: {why}", file=sys.stdout if whole else sys.stderr)
    if partly:
        print(f"  {len(partly)} functions with something not known, which stops the program if it gets there: " + "; ".join(f"{k:#x} {v}" for k, v in sorted(partly.items())[:6]))
    if (errs or partly) and a.strict:
        sys.exit(1)


def coverage(a, lib=None):
    lib = lib or Lib(a.lib)
    fast = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    fast.skipdata = True
    shapes, number = {}, re.compile(r"(?<=[ #\[{-])(0x[0-9a-f]+|\d+)|(?<=[ \[{][xwsdqbhv])\d+")

    def ok(va, m, ops, word):
        """Translate one example of every instruction shape, so this can not disagree with translate."""
        key = m, number.sub("0", " " + ops)
        if key not in shapes:
            shapes[key] = False
            i = decode(int.from_bytes(word, "little"), va)
            if i:
                f = Fn.__new__(Fn)
                f.lib, f.va, f.ins, f.where, f.flag, f.rules, f.k = lib, va, [i], {va: 0}, None, Odd(), 0
                f.used, f.written, f.partial, f.fkind, f.calls, f.ends, f.leaves, f.jumps = 0, 0, 0, {}, set(), set(), {}, {va: None}
                try:
                    f.one(i)
                    shapes[key] = True
                except Unsupported:
                    pass
        return shapes[key]

    tot, why, bad = 0, collections.Counter(), []
    for s in lib.code:
        data, step = s.data(), 4 << 20
        for off in range(0, len(data), step):
            for va, _, m, ops in fast.disasm_lite(data[off:off + step], s["sh_addr"] + off):
                tot += 1
                at = va - s["sh_addr"]
                if not ok(va, m, ops, data[at:at + 4]):
                    bad.append(va)
                    why[m] += 1
    text = sum(s["sh_size"] for s in lib.code)
    whole, inside = 0, 0
    for va, size in lib.funcs.items():
        k = bisect.bisect_left(bad, va)
        whole += k == len(bad) or bad[k] >= va + size
        inside += size
    print(f"code            {text / 2**20:8.1f} MiB   ({tot} instructions)")
    print(f"memory image    {sum(m for _, _, m, _, _ in lib.segs) / 2**20:8.1f} MiB")
    print(f"functions       {len(lib.funcs):8d}   ({lib.named} with a name), {100 * inside / max(text, 1):.1f} % of the code")
    print(f"translatable    {whole:8d}   ({100 * whole / max(len(lib.funcs), 1):.2f} % of the functions)")
    dyn = lib.elf.get_section_by_name(".dynsym")
    print(f"imports         {sum(1 for x in dyn.iter_symbols() if x['st_shndx'] == 'SHN_UNDEF' and x.name) if dyn else 0:8d}")
    print(f"known           {100 * (tot - len(bad)) / max(tot, 1):8.2f} %")
    for m, k in why.most_common(a.top):
        print(f"  missing {m:12} {k:9d}")


def apk(a):
    if not os.path.isfile(a.apk):
        sys.exit(f"No existe el archivo: {a.apk}")
    with zipfile.ZipFile(a.apk) as z:
        libs = [i for i in z.infolist() if i.filename.startswith("lib/") and i.filename.endswith(".so")]
        print("ABIs:", ", ".join(sorted({i.filename.split("/")[1] for i in libs})) or "none")
        for i in sorted(libs, key=lambda i: -i.file_size):
            print(f"\n{i.filename}  {i.file_size / 2**20:.1f} MiB", flush=True)
            if i.filename.split("/")[1] == "arm64-v8a":
                coverage(a, Lib(io.BytesIO(z.read(i)), i.filename))


def imports(a):
    """What the game's libraries need from Android, leaving out what they provide to each other"""
    with zipfile.ZipFile(a.apk) as z:
        libs = {n.split("/")[-1]: Lib(io.BytesIO(z.read(n)), n) for n in z.namelist() if n.startswith("lib/arm64-v8a/") and n.endswith(".so")}
    own = {s.name for l in libs.values() for s in l.elf.get_section_by_name(".dynsym").iter_symbols() if s["st_shndx"] != "SHN_UNDEF"}
    c, d = "", os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "runtime")
    for n in sorted(os.listdir(d)):
        if n.endswith((".c", ".cc")):
            with open(os.path.join(d, n), encoding="utf-8") as f:
                c += f.read()
    ready = set(re.findall(r'\{ "(\w+)", i_', c)) | set(re.findall(r"\bF\((\w+)\)", c)) | {n + x for n in re.findall(r"\bFF\((\w+)\)", c) for x in ("", "f")}
    ready |= {n + x for n in re.findall(r"\bL\((\w+)\)", c) for x in ("", "_l")} | {f"isw{n}{x}" for n in re.findall(r"\bWC\((\w+)\)", c) for x in ("", "_l")}
    ready |= set(re.findall(r"\b(?:X_|ZERO|DATA)\((\w+)", c))
    for name, l in sorted(libs.items()):
        if a.member and name not in a.member.split(","):
            continue
        need = sorted({n for n, _ in l.imports} - own)
        ready |= {n for n in need if n.startswith("SL_IID_")}
        print(f"\n{name}: {len(need)} from Android, {len(set(need) & ready)} ready; relocations not handled: {dict(l.odd_relocs) or 'none'}")
        print(" ".join(n for n in need if n not in ready))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = p.add_subparsers(required=True)
    q = sp.add_parser("translate"); q.add_argument("lib", help="an APK or a library; several, separated by commas, are linked together"); q.add_argument("-o", required=True)
    q.add_argument("--member", default="libc++_shared.so,libPVZ2.so,libRFLib.so,libNimble.so", help="which libraries of an APK")
    q.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 1)); q.add_argument("--part", type=int, default=64, help="KiB of the original's code per file")
    q.add_argument("--top", type=int, default=40); q.add_argument("--strict", action="store_true", help="fail if anything is left as a stub")
    q.add_argument("--sweep", action="store_true", help="also translate code that nothing leads to, as when there is a mod"); q.set_defaults(f=translate)
    q = sp.add_parser("coverage"); q.add_argument("lib"); q.add_argument("--top", type=int, default=25); q.set_defaults(f=coverage)
    q = sp.add_parser("apk"); q.add_argument("apk"); q.add_argument("--top", type=int, default=25); q.set_defaults(f=apk)
    q = sp.add_parser("imports"); q.add_argument("apk"); q.add_argument("--member", default="libPVZ2.so,libRFLib.so,libc++_shared.so,libNimble.so"); q.set_defaults(f=imports)
    a = p.parse_args()
    a.f(a)


if __name__ == "__main__":
    main()
