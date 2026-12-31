#!/usr/bin/env python3
"""Static recompiler: AArch64 ELF shared object -> C for a 32-bit big-endian host.

  recomp.py translate lib.so -o out.c     translate a library into one file
  recomp.py translate game.apk --member libX.so -o folder
                                          a large library, split into many files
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
        "ic", "dc"}                                                  # there is no code to keep out of the cache
HOOKERS = {"A64HookFunction", "A64HookFunctionV"}                    # they overwrite ARM64 code: the runtime has its own
FP2 = {"fadd": "+", "fsub": "-", "fmul": "*", "fdiv": "/"}
VECTOR_ONLY = {"fabd", "faddp", "addp", "cmeq", "cmhi", "cmhs", "cmgt", "cmge", "cmlt", "cmle", "cmtst", "shl", "ushr", "sshr",
               "usra", "ssra", "ushl", "sshl", "fcmeq", "fcmgt", "fcmge", "fcmlt", "fcmle", "fmaxnmp", "fminnmp", "fmaxp", "fminp"}

ARGS = {("x", n) for n in range(9)} | {("f", n) for n in range(8)}      # x8: hidden result pointer
RESULTS = {("x", 0), ("x", 1)} | {("f", n) for n in range(4)}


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
        """Exception tables list every C++ function's start and size, named or not."""
        sec = self.elf.get_section_by_name(".eh_frame")
        if not sec:
            return
        d, base, p, enc = sec.data(), self.at + sec["sh_addr"], 0, {}
        u32 = lambda at: int.from_bytes(d[at:at + 4], "little")
        size = {0: 8, 2: 2, 3: 4, 4: 8, 10: 2, 11: 4, 12: 8}
        while p + 8 <= len(d) and u32(p):
            n, body = u32(p), p + 4
            if n == 0xffffffff:
                return                                               # 64-bit records: not seen on Android
            cie = u32(body)
            if cie == 0:                                             # a CIE: how its functions' addresses are written
                q = body + 5
                z = d.index(0, q)
                aug, q, e = d[q:z].decode("latin1"), z + 1, 0
                for _ in range(3):                                   # code align, data align, return register
                    while d[q] & 0x80:
                        q += 1
                    q += 1
                if aug.startswith("z"):
                    while d[q] & 0x80:
                        q += 1
                    q += 1
                    for ch in aug[1:]:
                        if ch == "R":
                            e = d[q]; q += 1
                        elif ch == "L":
                            q += 1
                        elif ch == "P":
                            q += 1 + size.get(d[q] & 15, 8)
                enc[p] = e
            else:
                e = enc.get(body - cie, 0)
                k = size.get(e & 15)
                if k:
                    raw = d[body + 4:body + 4 + k]
                    start = int.from_bytes(raw, "little", signed=bool(e & 8))
                    if e & 0x70 == 0x10:
                        start += base + body + 4
                    length = int.from_bytes(d[body + 4 + k:body + 4 + 2 * k], "little")
                    if start and length and length % 4 == 0:
                        self.funcs.setdefault(start, length)
                        self.names.setdefault(start, f"sub_{start:x}")
            p = body + n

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
        ours = {self.exports[n][0]: find(n, 0) for n in HOOKERS if n in self.exports}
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
        self.image_end = max(l.image_end for l in libs)              # imports get addresses after the image, 16 bytes each
        by_name = {l.soname: l for l in libs}
        self.order, seen, self.literals = [], set(), frozenset()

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
                    if name in x.exports and name not in HOOKERS:
                        return x.exports[name][0]
                if (name, kind) not in index:
                    index[name, kind] = len(self.imports)
                    self.imports.append((name, kind))
                return self.image_end + 16 * index[name, kind]
            l.link(find)
        merge = lambda k: {x: y for l in libs for x, y in getattr(l, k).items()}
        self.funcs, self.names, self.plt = merge("funcs"), merge("names"), merge("plt")
        self.segs, self.code, self.relocs = ([x for l in libs for x in getattr(l, k)] for k in ("segs", "code", "relocs"))
        self.odd_relocs = sum((l.odd_relocs for l in libs), collections.Counter())
        for l in libs:
            l.hookable = any(HOOKERS & x.exports.keys() for x in libs) and not HOOKERS & l.exports.keys() and l.soname != "libc++_shared.so"
            l.imports, l.callee, l.import_name = self.imports, self.callee, self.import_name

    def read(self, va, n):
        for l in self.libs:
            if l.at <= va < l.image_end:
                return l.read(va, n)
        raise ValueError(hex(va))

    def in_code(self, va):
        return any(s["sh_addr"] <= va < s["sh_addr"] + s["sh_size"] for s in self.code)

    def at_least(self, va):
        """Where the stretch of code that va is in starts"""
        return next((s["sh_addr"] for s in self.code if s["sh_addr"] <= va < s["sh_addr"] + s["sh_size"]), 1 << 62)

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


class Word:
    """Data between a function's instructions, or a word that is no instruction: the program must not get there"""
    mnemonic, operands, op_str = ".word", (), ""

    def __init__(self, va):
        self.address = va


def literal(i):
    """The addresses of the words that an ldr reads from beside the code"""
    if i.mnemonic not in ("ldr", "ldrsw") or i.operands[1].type != OP_IMM:
        return ()
    n = {"x": 8, "d": 8, "q": 16}.get(i.op_str[0], 4) if i.mnemonic == "ldr" else 4
    return range(i.operands[1].imm, i.operands[1].imm + n, 4)


class Fn:
    def __init__(self, lib, md, va, size):
        self.lib, self.va, self.end = lib, va, va + size
        self.ins, code, data, self.unknown = [], lib.read(va, size), set(), []
        while len(self.ins) * 4 < size:
            for i in md.disasm(code[len(self.ins) * 4:], va + len(self.ins) * 4):
                if i.address not in data:
                    data.update(literal(i))
                self.ins.append(i)
            if len(self.ins) * 4 < size:
                self.ins.append(Word(va + len(self.ins) * 4))
                if self.ins[-1].address not in data:
                    self.unknown.append(f"undecodable word at {self.ins[-1].address:#x}")
        if data:
            self.ins = [Word(i.address) if i.address in data else i for i in self.ins]
        self.used, self.fused, self.written = set(), set(), set()
        self.fkind = {}                       # FP register -> widths this function uses it with
        self.flag = None                      # (kind, width) of the last flag setter in this block
        self.calls = set()
        self.odd = []                         # why a jump was not recognised
        self.jumps = {i.address: self.jump(k) for k, i in enumerate(self.ins) if i.mnemonic == "br"}
        self.anywhere = "?" in self.jumps.values()

    # ---- br: a switch, or a tail call through a pointer
    def writer(self, k, n):
        """Index of the last instruction before k that sets general register n"""
        for j in range(k - 1, -1, -1):
            i = self.ins[j]
            if i.operands and i.operands[0].type == OP_REG and not i.mnemonic.startswith(("st", "cmp", "cmn", "tst", "cb", "tb", "ccm", "b")):
                regs = [i.operands[0].reg] + ([i.operands[1].reg] if i.mnemonic.startswith("ldp") else [])
                if any(self.num(i, r) == n for r in regs):
                    return j
        return None

    @staticmethod
    def num(i, r):
        n = {"fp": "x29", "lr": "x30"}.get(i.reg_name(r), i.reg_name(r) or "")
        return int(n[1:]) if n[:1] in ("x", "w") and n[1:].isdigit() else None

    def constant(self, k, n):
        """The address an adr, adrp or adrp + add leaves in register n before instruction k"""
        j = self.writer(k, n)
        if j is None:
            return None
        i = self.ins[j]
        if i.mnemonic in ("adr", "adrp"):
            return i.operands[1].imm
        if i.mnemonic == "add" and i.operands[2].type == OP_IMM:
            base = self.constant(j, self.num(i, i.operands[1].reg))
            return None if base is None else base + i.operands[2].imm
        return None

    def jump(self, k):
        """The targets of the br at k; None for a tail call; "?" when it looks like a switch but is not
        one of the shapes compilers make, and then every instruction must stay reachable."""
        i = self.ins[k]
        j = self.writer(k, self.num(i, i.operands[0].reg))
        if j is None or self.ins[j].mnemonic != "add" or self.ins[j].operands[2].type != OP_REG:
            return None
        a = self.ins[j]
        for x, y in ((1, 2), (2, 1)):
            e = self.writer(j, self.num(a, a.operands[y].reg))
            base = self.constant(j, self.num(a, a.operands[x].reg))
            if e is None or base is None or self.ins[e].operands[-1].type != OP_MEM or not self.ins[e].operands[-1].mem.index:
                continue
            ld = self.ins[e]
            size = {"ldrb": 1, "ldrh": 2, "ldrsb": 1, "ldrsh": 2, "ldrsw": 4, "ldr": 4}.get(ld.mnemonic)
            table = self.constant(e, self.num(ld, ld.operands[-1].mem.base))
            if not size or table is None:
                continue
            # the sign may come from the load or, in GCC's code, from the addition
            signed = ld.mnemonic.startswith("ldrs") or size == 4 or a.operands[y].ext in (A.ARM64_EXT_SXTB, A.ARM64_EXT_SXTH, A.ARM64_EXT_SXTW)
            shift = a.operands[y].shift.value
            idx, limit = self.num(ld, ld.operands[-1].mem.index), None
            for b in range(e - 1, max(e - 40, -1), -1):
                c = self.ins[b]
                if c.mnemonic == "cmp" and c.operands[1].type == OP_IMM and self.num(c, c.operands[0].reg) == idx and \
                        next((x.mnemonic for x in self.ins[b + 1:e + 1] if x.mnemonic.startswith("b.")), "") in ("b.hi", "b.ls", "b.hs", "b.lo"):
                    limit = c.operands[1].imm + 1                    # one more than there is after b.hs or b.lo
                    strict = next(x.mnemonic for x in self.ins[b + 1:] if x.mnemonic.startswith("b.")) in ("b.hi", "b.ls")
                    limit -= not strict
                    break
            out, whole = [], True
            for n in range(4096):                                    # past the limit, every entry that fits: it only adds cases
                try:
                    t = base + (int.from_bytes(self.lib.read(table + n * size, size), "little", signed=signed) << shift)
                except ValueError:
                    break
                if t == self.end:                                    # a case the compiler knew impossible: nothing there
                    continue
                if not self.va <= t < self.end or t & 3:
                    whole = n >= (limit or 0)
                    break
                out.append(t)
            if out and whole:                                        # else not the table it seemed: stay safe
                return sorted(set(out))
            self.odd.append(f"entry {n} of {limit} leads to {t - self.va:+#x} in {self.end - self.va:#x}")
        self.odd = self.odd or [" ".join(x.mnemonic for x in self.ins[max(0, k - 9):k + 1])]
        return "?"

    def targets(self, i):
        """Addresses inside this function that i can jump to"""
        if i.mnemonic == "br":
            t = self.jumps[i.address]
            t = t if isinstance(t, list) else []
        else:
            t = [i.operands[-1].imm] if is_branch(i) else []
        return [x for x in t if self.va <= x < self.end]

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
        if n[0] in "qbh":
            self.fused.add(int(n[1:]))
            self.fkind.setdefault(int(n[1:]), set()).add(128)
            return "f", int(n[1:]), {"q": 128, "h": 16, "b": 8}[n[0]]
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
            if w not in (32, 64):
                raise Unsupported(f"{i.mnemonic} {i.op_str}")
            return f"f{n}.s" if w == 32 else f"f{n}.d"
        return f"x{n}" if w == 64 else f"(uint32_t)x{n}"

    def wr(self, i, r, e):
        k, n, w = self.reg(i, r)
        if k == "z":
            return f"(void)({e});"
        self.written.add(("f" if k == "f" else "x", n))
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
            self.written.add(("f", n))
            return f"f{n}.q[0] = ldu64({addr}); f{n}.q[1] = ldu64({addr} + 8);"
        if k == "f" and w < 32:
            self.written.add(("f", n))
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
            return f"{{ @INTO{t:x}@ goto L{t:x}; }}"
        return self.tail(t)

    def tail(self, t):
        return f"{{ @CALL@ {self.direct(t)}(c); return; }}"

    def direct(self, t):
        name, t = self.lib.callee(t)
        if t is not None:
            self.calls.add(t)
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
            return f"@CALL@ {self.direct(o[0].imm)}(c); @GET@"
        if m == "blr":
            return f"{{ uint32_t t_ = (uint32_t){self.rd(i, o[0].reg)}; @CALL@ guest_call(c, t_); @GET@ }}"
        if m == "br":
            tgt, to = self.rd(i, o[0].reg), self.jumps[i.address]
            if to is None:
                return f"{{ uint32_t t_ = (uint32_t){tgt}; @CALL@ guest_call(c, t_); return; }}"
            if to != "?":
                cases = " ".join(f"case {t:#x}u: {self.goto(t)}" for t in to)
                return f"switch ((uint32_t){tgt} - guest_base) {{ {cases} default: guest_trap({i.address:#x}u); }}"
            return f"{{ t_br = (uint32_t){tgt} - guest_base; goto dispatch; }}"
        if m in ("adr", "adrp"):
            return self.wr(i, o[0].reg, f"GUEST({o[1].imm:#x}u)")

        if m in ("dmb", "dsb", "isb"):
            return "__atomic_thread_fence(__ATOMIC_SEQ_CST);"
        if m == "clrex":
            return "ex_a = 0;"
        if m == "msr" and i.op_str.startswith("fpsr"):              # nobody reads the exceptions
            return ";"
        if m == "mrs":
            if i.op_str.endswith(("fpcr", "fpsr")):                  # round to nearest, no exceptions; changing them (msr) is not known
                return self.wr(i, o[0].reg, "0")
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
            r, v = int(i.reg_name(o[0].reg)[1:]), o[1].imm << o[1].shift.value
            self.fused.add(r)
            self.written.add(("f", r))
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
            self.written.add(("f", d))
            return f"{{ uint32_t h_ = float_to_half({self.rd(i, o[1].reg)}); f{d}.q[0] = h_; f{d}.q[1] = 0; }}"
        if any(x.type == OP_REG and (x.vas or i.reg_name(x.reg)[0] in "vbhq") for x in o) or m in VECTOR_ONLY or \
                (m in ("add", "sub", "neg", "abs") and i.reg_name(o[0].reg)[0] == "d") or \
                (m in ("scvtf", "ucvtf", "fcvtzs", "fcvtzu") and all(i.reg_name(x.reg)[0] in "sd" for x in o[:2])):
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
        if m == "fccmp":
            c = self.cond(i_cond(i))
            f = self.setf("fcmp", w, R(0), R(1))
            self.flag = None
            return f"if ({c}) {{ {f} }} else nzcv = {o[2].imm};"
        if m in ("adcs", "sbcs", "ngcs"):
            a, b = (V(1), V(2)) if m != "ngcs" else ("0", V(1))
            self.flag = None
            return (f"{{ {T} a_ = {a}, b_ = {'' if m == 'adcs' else '~'}{b}; uint32_t in_ = nzcv >> 1 & 1; "
                    f"nzcv = f_adc{w}(a_, b_, in_); {W('a_ + b_ + in_')} }}")
        if m in ("adc", "sbc", "ngc"):
            a, b = (V(1), V(2)) if m != "ngc" else ("0", V(1))
            return W(f"{a} + {'' if m == 'adc' else '~'}{b} + (nzcv >> 1 & 1)")
        if m == "fcvt":
            return W(f"({'float' if w == 32 else 'double'}){R(1)}")
        raise Unsupported(f"{m} {i.op_str}")

    # ---- registers across calls
    # Every function keeps its registers in C locals; the Ctx only carries what the ARM64 calling
    # convention passes: arguments, results and sp. x19-x28 and d8-d15 belong to whoever set them, so
    # they never travel, and the rest is dead at a call. Code that breaks the convention (hand-written
    # assembly, compiler-outlined fragments) needs its own handling.
    def sets_jump(self, i):
        return i.mnemonic == "bl" and self.lib.import_name(i.operands[0].imm) in SETJMP

    def setjmp(self, i):
        """Must happen in this very C function. What the guest expects to find again, x19 to x29, sp and
        d8 to d15, goes into its jmp_buf (256 bytes, enough), after what GCC needs for its own jump."""
        self.kept = True
        self.used.update({0, 31})
        self.written.add(("x", 0))
        return ("{ volatile uint32_t jb_ = (uint32_t)x0; uint32_t j_ = jb_; @KEEP@ "
                "if (__builtin_setjmp(PTR(void *, j_))) { j_ = jb_; x0 = ldu32(j_ + 32); } else x0 = 0; "
                "j_ = jb_; @BACK@ c->x[0] = x0; }")

    def keep(self, used, back):
        out = []
        for k, n in sorted(used):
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
            for t in self.targets(i):
                preds[at[t]].append(k)
            if i.mnemonic not in ENDS and k + 1 < n:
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
            out.append(f"c->x[{n}] = x{n};" if k == "x" else f"c->f[{n}]{self.fview(n)[1]} = f{n}{self.fview(n)[2]};")
        return " ".join(out)

    def get(self, regs):
        out = []
        for k, n in sorted(regs):
            out.append(f"x{n} = c->x[{n}];" if k == "x" else f"f{n}{self.fview(n)[2]} = c->f[{n}]{self.fview(n)[1]};")
        return " ".join(out)

    def fview(self, n):
        """(C type, Ctx member, local member): a plain float or double when the function uses only that view"""
        kinds = self.fkind.get(n, set())
        if len(kinds) == 1 and 128 not in kinds:
            return ("float", ".s", "") if 32 in kinds else ("double", ".d", "")
        return ("freg", "", "") if 128 in kinds or not kinds else ("freg", ".raw", ".raw")

    def emit(self):
        starts = {self.va}
        has_br = self.anywhere
        for i in self.ins:
            starts.update(self.targets(i))
        text, writes = [], []
        for i in self.ins:
            if i.address in starts or has_br:
                self.flag = None
            self.written = set()
            try:
                text.append(f"guest_trap({i.address:#x}u);" if i.mnemonic == ".word" else self.one(i))
            except Unsupported as e:                                 # matters only if the program gets there
                why = str(e).replace("\\", "").replace('"', "'")
                self.unknown.append(why)
                text.append(f'guest_stop("{i.address:#x}: {why}");')
            writes.append(self.written)
            if i.mnemonic in ("bl", "blr"):
                self.flag = None
        if len(self.unknown) * 8 > len(self.ins):                    # hardly code
            raise Unsupported(self.unknown[0])
        used = {("x", r) for r in self.used} | {("f", r) for r in self.fused}
        sp = used & {("x", 31)}
        dirty, enter = self.dirty_sets(writes, has_br)
        body = []
        for k, (i, t, d) in enumerate(zip(self.ins, text, dirty)):
            if k and i.address in enter and self.ins[k - 1].mnemonic not in ENDS:
                body.append("  " + self.put(enter[i.address][1](k - 1)))          # falling into a loop
            t = re.sub(r"@INTO([0-9a-f]+)@", lambda m: self.put(enter[int(m[1], 16)][1](k)) if int(m[1], 16) in enter else "", t)
            if i.address in starts or has_br:
                body.append(f"L{i.address:x}:")
            t = t.replace("@CALL@", self.put(d | sp)).replace("@RET@", self.put(d & RESULTS))
            if "@KEEP@" in t:
                body.append("  " + t.replace("@KEEP@", self.keep(used, False)).replace("@BACK@", self.keep(used, True)))
                continue
            body.append("  " + t.replace("@GET@", self.get(used & RESULTS)))
        dec = ["uint32_t nzcv = 0, ga32 = 0, gb32 = 0; uint64_t ga64 = 0, gb64 = 0;",
               "float fa32 = 0, fb32 = 0; double fa64 = 0, fb64 = 0;",
               "uint32_t ex_a = 0; uint64_t ex_v = 0; (void)ex_a; (void)ex_v;",
               "(void)nzcv; (void)ga32; (void)gb32; (void)ga64; (void)gb64; (void)fa32; (void)fb32; (void)fa64; (void)fb64;"]
        for k, n in sorted(used):
            given = (k, n) in ARGS | sp
            if k == "x":
                dec.append(f"uint64_t x{n} = {f'c->x[{n}]' if given else '0'};")
            else:
                ty = self.fview(n)[0]
                dec.append(f"{ty} f{n} = {f'c->f[{n}]' + {'float': '.s', 'double': '.d'}.get(ty, '') if given else '{0}' if ty == 'freg' else '0'};")
        if has_br:
            dec.append("uint32_t t_br;")
        out = [f"void fn_{self.va:x}(Ctx *c) {{ /* {self.lib.names.get(self.va, '')} */"]
        if self.lib.can_hook(self.va):                               # one byte tells most functions that nobody replaced them
            out.append(f"  if (__builtin_expect(guest_hooks[{(self.va >> 2) & 0xffff:#x}], 0) && guest_hooked(c, {self.va:#x}u)) return;")
        out += ["  " + d for d in dec] + [self.views(b) for b in body]
        out.append(f"  guest_trap({self.end:#x}u);")
        if has_br:
            out += ["dispatch:", "  switch (t_br) {"]
            out += [f"    case {i.address:#x}u: goto L{i.address:x};" for i in self.ins]
            out += [f"    default: {self.put(dirty[0] | sp)} guest_call(c, guest_base + t_br); return;", "  }"]
        return "\n".join(out + ["}", ""])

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


ENDS = ("b", "br", "ret", "udf", "brk", ".word")
SETJMP = {"setjmp", "_setjmp", "sigsetjmp", "__sigsetjmp"}


def is_branch(i):
    return i.mnemonic in ("b", "cbz", "cbnz", "tbz", "tbnz") or i.mnemonic.startswith("b.")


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


def worker_start(path, member):
    global W_LIB, W_MD
    W_LIB, W_MD = open_lib(path, member), Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    W_MD.detail = True


def worker(jobs):
    out = []
    for va, size in jobs:
        try:
            f = Fn(W_LIB, W_MD, va, size)
            text = f.emit()
            out.append((va, text, f.calls, None, f.odd if f.anywhere else 0, f.unknown))
        except Exception as e:                                       # not only Unsupported: data taken for code can say anything
            why = (str(e) if isinstance(e, Unsupported) else f"{type(e).__name__} {e}").replace("\\", "").replace('"', "'")
            out.append((va, f'void fn_{va:x}(Ctx *c) {{ (void)c; guest_stop("{W_LIB.names.get(va, hex(va))}: {why}"); }}\n', set(), why, False, []))
    return out


def extent(lib, md, t, starts, funcs=None):
    """Where code reached at t ends: hand-written assembly and shared tails are in no table."""
    funcs = lib.funcs if funcs is None else funcs
    k = bisect.bisect_right(starts, t) - 1
    end = next((s["sh_addr"] + s["sh_size"] for s in lib.code if s["sh_addr"] <= t < s["sh_addr"] + s["sh_size"]), None)
    if end is None:
        return None
    if k >= 0 and t < starts[k] + funcs.get(starts[k], 0):
        return starts[k] + funcs[starts[k]] - t                  # inside a known function: to its end
    if k + 1 < len(starts):
        end = min(end, starts[k + 1])
    far, va = t, t
    while va < end:
        if va in lib.literals and va != t:
            if va > far:
                break
            va += 4
            continue
        i = next(md.disasm(lib.read(va, 4), va), None)
        if i is None:
            break
        if is_branch(i) and t <= i.operands[-1].imm < end:
            far = max(far, i.operands[-1].imm)
        va += 4
        if i.mnemonic in ENDS and va > far:
            break
    return va - t


def ended(word):
    """Whether code can not go on after this instruction: ret, br, b, udf, brk, or padding (nop)"""
    return word & 0xfffffc1f in (0xd65f0000, 0xd61f0000) or word >> 26 == 5 or word >> 16 == 0 or word & 0xffe0001f == 0xd4200000 or word in (0xd503201f, 0xd65f0bff)


def saves(word):
    """Whether this is how functions usually begin: stp ..., [sp, #-n]! or sub sp, sp, #n"""
    return word & 0xffc003e0 == 0xa98003e0 or word & 0xffc003ff == 0xd10003ff


def by_number(lib):
    """Places of the game that the mod names by their distance from its start, as numbers in its code and
    data: it calls and replaces functions that way, and nothing else says that they are functions."""
    mods, games = [l for l in lib.libs if HOOKERS & l.exports.keys()], [l for l in lib.libs if l.hookable]
    if not mods or not games:
        return set()
    game, found = max(games, key=lambda l: l.image_end - l.at), set()
    for mod in mods:
        for s in mod.code:
            const, far = {}, {}                                      # register -> a number; -> how far from some address
            for (w,) in struct.iter_unpack("<I", s.data()[:s["sh_size"] & ~3]):
                kind, rd, rn = w & 0x7f800000, w & 31, w >> 5 & 31
                if kind == 0x52800000:                               # movz
                    v = const[rd] = (w >> 5 & 0xffff) << 16 * (w >> 21 & 3)
                elif kind == 0x72800000 and rd in const:             # movk
                    sh = 16 * (w >> 21 & 3)
                    v = const[rd] = const[rd] & ~(0xffff << sh) | (w >> 5 & 0xffff) << sh
                elif kind == 0x11000000:                             # add, in one or two steps
                    v = (w >> 10 & 0xfff) << 12 * (w >> 22 & 1)
                    if rn in const:
                        found.add(const[rn] + v)
                    v = far[rd] = v + (0 if w >> 22 & 1 else far.get(rn, 0))
                else:
                    if w & 0xfffffc1f == 0xd65f0000:
                        const, far = {}, {}
                    continue
                found.add(v)
        for v, _, _, flags, d in mod.segs:
            if not flags & 1:
                found.update(x for (x,) in struct.iter_unpack("<I", d[:len(d) & ~3]))
    return {game.at + v for v in found if v & 3 == 0 and game.in_code(game.at + v)}


def beside_code(lib):
    """What the code itself says: {address of code that it takes: whether by adrp and add, which is only done for
    functions}, and the words that it reads as data"""
    taken, words = {}, set()
    for s in lib.code:
        at, page = s["sh_addr"] - 4, {}
        for (w,) in struct.iter_unpack("<I", s.data()[:s["sh_size"] & ~3]):
            at += 4
            top = w >> 24
            if top & 0x1f == 0x10:                                   # adr, adrp
                v = (w >> 5 & 0x7ffff) << 2 | w >> 29 & 3
                v -= (v & 1 << 20) << 1
                if w >> 31:
                    page[w & 31] = (at & ~4095) + (v << 12)
                else:
                    taken.setdefault(at + v, False)
            elif w >> 22 == 0x244:                                   # add x, x, #n
                if w >> 5 & 31 in page:
                    taken[page[w >> 5 & 31] + (w >> 10 & 0xfff)] = True
            elif top & 0x3b == 0x18 and w >> 30 != 3:                # ldr from beside the code
                v = w >> 5 & 0x7ffff
                v = at + ((v - ((v & 1 << 18) << 1)) << 2)
                n = 4 << (w >> 30) if top & 4 else 8 if w >> 30 == 1 else 4
                words.update(range(v, v + n, 4))
            elif w & 0xfffffc1f == 0xd65f0000:
                page = {}
    return {t: sure for t, sure in taken.items() if t & 3 == 0 and lib.in_code(t) and t not in words}, words


def gaps(lib, md, funcs):
    """Functions in the stretches of code that belong to none of the known ones: {start: size}"""
    out, known = {}, sorted(funcs.items())
    for s in lib.code:
        at, stop = s["sh_addr"], s["sh_addr"] + s["sh_size"]
        k = bisect.bisect_left(known, (at, 0))
        while at < stop:
            end = min(known[k][0], stop) if k < len(known) else stop
            while at < end:
                w = int.from_bytes(lib.read(at, 4), "little") if at + 4 <= end else 0
                if w == 0xd503201f or w >> 16 == 0 or at in lib.literals and not saves(w):   # padding, data
                    at += 4
                    continue
                size = min(extent(lib, md, at, [end], {}), end - at)
                if not size:                                         # not an instruction
                    at += 4
                    continue
                first = at
                words = struct.unpack(f"<{size // 4}I", lib.read(at, size // 4 * 4))
                last = words[0]                                      # before any padding
                for n in range(1, len(words)):                       # a call that never returns can end a function without a ret
                    w = words[n]
                    if w == 0xd503201f or at + 4 * n in lib.literals and not saves(w):
                        continue
                    if (last >> 26 == 0x25 or ended(last)) and (saves(w) or words[n - 1] == 0xd503201f and (at + 4 * n) % 16 == 0 or at + 4 * n - 4 in lib.literals):
                        t = at + 4 * n                               # to its own end: the rest may be many functions
                        out[t] = min(extent(lib, md, t, [end], {}) or 4, size - 4 * n)
                        if first == at:
                            first = t
                    last = w
                if last >> 26 == 0x25 or ended(last):                # code that runs into something else is data
                    out[at] = first - at if first > at and size > 16384 else size
                at += size
            if k < len(known):
                at = max(at, sum(known[k]))
                k += 1
    return out


def translate(a):
    t0, lib = time.time(), open_lib(a.lib, a.member)
    whole = not a.o.endswith(".c")
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    md.detail = True
    done, errs, guessed, wild, swept, sizes, partly = {}, collections.Counter(), 0, [], None, {}, {}
    pointers = {t for _, t in lib.relocs if t < lib.image_end and lib.in_code(t) and t & 3 == 0}
    named, taken, lib.literals = by_number(lib), *beside_code(lib)
    starts = sorted(lib.funcs)
    word = lambda t: int.from_bytes(lib.read(t, 4), "little")

    def inside(t):
        """Whether t is in a known function, past its start"""
        k = bisect.bisect_right(starts, t) - 1
        return k >= 0 and starts[k] < t < starts[k] + lib.funcs[starts[k]]

    def begins(t):
        """Whether t looks like the start of a function: after the end of another and, if tables say it is inside one, saving registers"""
        after = t - 4 < lib.at_least(t) or t - 4 in lib.literals or ended(word(t - 4))
        return t in lib.funcs or (after and saves(word(t)) if inside(t) else after or saves(word(t)))
    known = named & set(starts)
    new = {t for t in named - known - pointers if begins(t)} | {t for t, sure in taken.items() if t not in pointers and t not in lib.funcs and (begins(t) or sure and not inside(t))}
    pointers |= new
    # Data taken for code can call the middle of a function, whose jumps back would then ask for more and
    # more of its middle: what such code wants must look like a function
    doubtful, middle = set(), set()
    todo = dict(lib.funcs)
    pool = multiprocessing.Pool(a.jobs, worker_start, (a.lib, a.member)) if whole else None
    if not whole:
        worker_start(a.lib, a.member)
    while todo:
        jobs, wanted = sorted(todo.items()), set()
        chunks = [jobs[k:k + 200] for k in range(0, len(jobs), 200)]
        for n, res in enumerate(pool.imap_unordered(worker, chunks) if pool else map(worker, chunks)):
            for va, text, calls, why, any_, unknown in res:
                if unknown:
                    partly[va] = unknown[0]
                if any_ and va in doubtful and len(text) > 400000:   # a jump to anywhere in it: hours for the compiler
                    text, calls, why, any_ = f'void fn_{va:x}(Ctx *c) {{ (void)c; guest_stop("{va:#x}: a jump not recognised"); }}\n', set(), "a long one with a jump not recognised", 0
                done[va] = text
                if va in doubtful:
                    middle |= {t for t in calls if lib.in_code(t) and not begins(t)}
                    calls = calls - middle
                wanted |= calls
                if any_:
                    wild.append((va, any_[0]))
                if why:
                    errs[va] = why
            if whole and sys.stderr.isatty():
                print(f"\r{len(done)} functions, {time.time() - t0:.0f} s ", end="", file=sys.stderr, flush=True)
        starts, todo = sorted(lib.funcs), {}
        for t in sorted((wanted | pointers) - set(done)):
            size = extent(lib, md, t, starts)
            if size:
                todo[t] = size
            elif t in wanted:
                errs[t] = "a call outside the code"
                done[t] = f'void fn_{t:x}(Ctx *c) {{ (void)c; guest_stop("{t:#x}: not code"); }}\n'
        guessed += len(todo)
        doubtful |= {t for t in todo if t in new or inside(t)}
        sizes.update(todo)
        if not todo and swept is None and named:                     # what the mod could still ask for in some other way
            todo = {t: n for t, n in gaps(lib, md, {**lib.funcs, **sizes}).items() if t not in done and lib.can_hook(t)}
            swept = len(todo)
            doubtful |= set(todo)
        for t in [t for t in todo if t in doubtful and todo[t] > 65536]:
            errs[t] = "too long to be a function"
            done[t] = f'void fn_{t:x}(Ctx *c) {{ (void)c; guest_stop("{t:#x}: too long to be a function"); }}\n'
            del todo[t]
    for t in sorted(middle - set(done)):
        done[t] = f'void fn_{t:x}(Ctx *c) {{ (void)c; guest_stop("{t:#x}: the middle of a function"); }}\n'
    if pool:
        pool.close()
    img = bytearray(max(v + fs for v, fs, _, _, _ in lib.segs))
    for v, fs, _, _, d in lib.segs:
        img[v:v + fs] = d[:fs]
    order, q = sorted(done), lambda s: '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'
    head = '/* generated by recomp.py; do not edit */\n#include "guest.h"\n'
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
        put("tables.c", head + protos + "".join(tab))
        parts = set()                                                # by address, so that a new function changes only its own part
        for p, vas in itertools.groupby(order, lambda v: v // (a.part << 10)):
            parts.add(p)
            text = "\n".join(done[v] for v in vas)
            used = sorted(set(re.findall(r"\b((?:fn|imp)_[0-9a-f]+)\(", text)))
            put(f"part{p:03}.c", head + "".join(f"void {u}(Ctx *c);\n" for u in used) + "\n" + text)
        put("named.txt", "".join(f"{t:#x}\n" for t in sorted(named)))
        for n in os.listdir(a.o):                                    # parts left by an earlier, longer translation would be linked too
            if re.fullmatch(r"part\d{3,}\.c", n) and int(n[4:-2]) not in parts:
                os.remove(os.path.join(a.o, n))
        where = f"{a.o}{os.sep}: {len(parts)} parts"
    else:
        with open(a.o, "w") as o:
            o.write(head + "\n" + protos + "\n" + "\n".join(done[v] for v in order) + "".join(tab))
        where = a.o
    print(f"{len(order)} functions ({guessed} found by following calls and pointers), {len(errs)} left as stubs -> {where}")
    print(f"{len(lib.imports)} imports, {len(lib.relocs)} relocations, {len(wild)} functions with an unrecognised jump, "
          f"{sum(map(len, done.values())) / 2**20:.1f} MiB of C, {time.time() - t0:.0f} s")
    if named:
        print(f"the mod names {len(named)} places of the game: {len(known)} known functions, {len((named - known) & set(done))} new ones; {swept} more functions in code that nothing names")
    shapes = collections.defaultdict(list)
    for va, why in wild:
        shapes[re.sub(r"0x[0-9a-f]+|\b\d+\b", "N", why)].append((va, why))
    for s in sorted(shapes.values(), key=len, reverse=True)[:6] if whole else ():
        print(f"  jump, {len(s)} like {s[0][0]:#x}: {s[0][1]}")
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
    fast, slow = Cs(CS_ARCH_ARM64, CS_MODE_ARM), Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    fast.skipdata = slow.detail = True
    shapes, number = {}, re.compile(r"(?<=[ #\[{-])(0x[0-9a-f]+|\d+)|(?<=[ \[{][xwsdqbhv])\d+")

    def ok(va, m, ops, word):
        """Translate one example of every instruction shape, so this can not disagree with translate."""
        key = m, number.sub("0", " " + ops)
        if key not in shapes:
            shapes[key] = False
            for i in slow.disasm(word, va):
                f = Fn.__new__(Fn)
                f.lib, f.va, f.end, f.ins, f.flag = lib, va, va + 4, [i], None
                f.used, f.fused, f.written, f.fkind, f.calls, f.jumps = set(), set(), set(), {}, set(), {va: None}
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
        if n.endswith(".c"):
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
    q.add_argument("--top", type=int, default=40); q.add_argument("--strict", action="store_true", help="fail if anything is left as a stub"); q.set_defaults(f=translate)
    q = sp.add_parser("coverage"); q.add_argument("lib"); q.add_argument("--top", type=int, default=25); q.set_defaults(f=coverage)
    q = sp.add_parser("apk"); q.add_argument("apk"); q.add_argument("--top", type=int, default=25); q.set_defaults(f=apk)
    q = sp.add_parser("imports"); q.add_argument("apk"); q.add_argument("--member", default="libPVZ2.so,libRFLib.so,libc++_shared.so,libNimble.so"); q.set_defaults(f=imports)
    a = p.parse_args()
    a.f(a)


if __name__ == "__main__":
    main()
