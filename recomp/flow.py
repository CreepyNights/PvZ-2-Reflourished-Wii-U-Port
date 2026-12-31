"""Where code goes when no table says it: the functions beside the known ones, the tables behind a switch,
and the registers that a piece of code expects beyond those that a call passes.

A piece of code may start anywhere: in the middle of a function that was cut in two, or in hand-written
assembly with rules of its own. So nothing here has to guess right for the program to be right: what a
piece expects is worked out from its instructions, and whoever jumps to it leaves it in the Ctx.
"""
import bisect, re, struct
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM, arm64_const as A

OP_REG, OP_IMM, OP_MEM = A.ARM64_OP_REG, A.ARM64_OP_IMM, A.ARM64_OP_MEM
ENDS = ("b", "br", "ret", "udf", "brk", ".word")
HOOKERS = {"A64HookFunction", "A64HookFunctionV"}                    # they overwrite ARM64 code: the runtime has its own
NEVER_BACK = {"abort", "exit", "_exit", "__stack_chk_fail", "__cxa_throw", "__cxa_rethrow", "__cxa_bad_cast", "__cxa_pure_virtual", "_Unwind_Resume",
              "__assert2", "__assert", "longjmp", "_longjmp", "siglongjmp", "pthread_exit", "_ZSt9terminatev", "__android_log_assert"}
NOP = 0xd503201f

# registers as bits: x0 to x30 and sp, v0 to v31, and the flags
regs = lambda at, *ns: sum(1 << at + n for n in ns)
SP, LR, FLAGS = 1 << 31, 1 << 30, 1 << 64
ARGS = regs(0, *range(9)) | regs(32, *range(8))                      # x8: hidden result pointer
RESULTS = regs(0, 0, 1) | regs(32, *range(4))
KEPT = regs(0, *range(19, 30)) | regs(32, *range(8, 16))             # a function gives them back as they were
LOST = regs(0, *range(2, 19)) | regs(32, *range(4, 8), *range(16, 32)) | FLAGS       # after a call
OPEN = (1 << 65) - 1 & ~(ARGS | SP)                                  # what a function should not read before writing it


def bits(mask):
    """[(kind, number)] of the registers in a mask"""
    out = []
    while mask:
        n = (mask & -mask).bit_length() - 1
        mask &= mask - 1
        out.append(("x", n) if n < 32 else ("f", n - 32) if n < 64 else ("n", 0))
    return out


CS = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
CS.detail = True


class Names(dict):
    """capstone's number of a register -> its name"""
    def __missing__(self, r):
        n = CS.reg_name(r) or ""
        self[r] = n = {"fp": "x29", "lr": "x30"}.get(n, n)
        return n


class Numbers(dict):
    """the same -> n, for xn and wn; None for anything else"""
    def __missing__(self, r):
        n = NAME[r]
        self[r] = n = int(n[1:]) if n[:1] in ("x", "w") and n[1:].isdigit() else None
        return n


NAME, NUMBER = Names(), Numbers()
GOES_ON, MAY_JUMP, JUMPS, JUMPS_FAR, STOPS, CALLS, CALLS_FAR = range(7)       # what an instruction does with the program's way


class Address:
    """An operand that says where something is"""
    __slots__ = ("imm",)
    type, vas, ext, vector_index = OP_IMM, 0, 0, None

    def __init__(self, imm):
        self.imm = imm


class Ins:
    """An instruction; as in capstone, but the same words are taken apart only once, wherever they are"""
    __slots__ = ("address", "mnemonic", "op_str", "operands", "writeback", "way", "said")
    known, reg_name = {}, staticmethod(NAME.__getitem__)

    def __init__(self, i, far):
        self.address, self.mnemonic, self.op_str, self.operands, self.writeback = i.address, i.mnemonic, i.op_str, i.operands, i.writeback
        m = self.mnemonic
        self.way = {"b": JUMPS, "br": JUMPS_FAR, "bl": CALLS, "blr": CALLS_FAR}.get(m, STOPS if m in ENDS else MAY_JUMP if is_branch(self) else GOES_ON)
        self.said = None if far or self.way in (JUMPS_FAR, STOPS) and m != "ret" else {}     # what Fn wrote for it, if it would be the same again


class Word:
    """Data between a function's instructions, or a word that is no instruction: the program must not get there"""
    mnemonic, operands, op_str, writeback, way, said = ".word", (), "", False, STOPS, None

    def __init__(self, va):
        self.address = va


def decode(w, va):
    """The instruction that word w is at va; None if it is none"""
    top, key, far = w >> 24, w, None
    if top & 0x7c == 0x14:                                           # b, bl
        far = w & 0x3ffffff
        far, key = va + (far - ((far & 1 << 25) << 1) << 2), w & 0xfc000000
    elif top & 0x1f == 0x10:                                         # adr, adrp
        far = (w >> 5 & 0x7ffff) << 2 | w >> 29 & 3
        far -= (far & 1 << 20) << 1
        far, key = (va & ~4095) + (far << 12) if w >> 31 else va + far, w & 0x9f00001f
    elif top & 0x3b == 0x18 or top & 0x7e == 0x34 or top == 0x54:    # ldr from beside the code, cbz, cbnz, b.cond
        far = w >> 5 & 0x7ffff
        far, key = va + (far - ((far & 1 << 18) << 1) << 2), w & 0xff00001f
    elif top & 0x7e == 0x36:                                         # tbz, tbnz
        far = w >> 5 & 0x3fff
        far, key = va + (far - ((far & 1 << 13) << 1) << 2), w & 0xfff8001f
    known = Ins.known
    i = known.get(key, 0)
    if i == 0:
        if len(known) > 50000:                                       # enough for most; all of them would not fit in memory
            known.clear()
        i = next(CS.disasm(key.to_bytes(4, "little"), 0), None)
        i = known[key] = i and Ins(i, far is not None)
    if i is None:
        return None
    new = Ins.__new__(Ins)
    new.address, new.mnemonic, new.op_str, new.writeback, new.way, new.said = va, i.mnemonic, i.op_str, i.writeback, i.way, i.said
    new.operands = i.operands if far is None else [*i.operands[:-1], Address(far)]
    return new


def is_branch(i):
    return i.mnemonic in ("b", "cbz", "cbnz", "tbz", "tbnz") or i.mnemonic.startswith("b.")


def literal(i):
    """The addresses of the words that an ldr reads from beside the code"""
    n = {"x": 8, "d": 8, "q": 16}.get(i.op_str[0], 4) if i.mnemonic == "ldr" else 4 if i.mnemonic == "ldrsw" else 0
    return range(i.operands[-1].imm, i.operands[-1].imm + n, 4)


def ended(word):
    """Whether code can not go on after this instruction: ret, br, b, udf, brk, or padding (nop)"""
    return word & 0xfffffc1f in (0xd65f0000, 0xd61f0000) or word >> 26 == 5 or word >> 16 == 0 or word & 0xffe0001f == 0xd4200000 or word in (NOP, 0xd65f0bff)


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
    """What the code itself says, read word by word: {address of code that it takes: whether by adrp and add, which
    is only done for functions}; the words that it reads as data; where its data starts, in order; and
    what it calls, apart from the words that belong to no known function, which may not be code"""
    taken, words, data, sure, maybe = {}, set(), set(), set(), set()
    known, k = sorted(lib.funcs.items()), 0
    for s in lib.code:
        at, page, d = s["sh_addr"] - 4, {}, s.data()                 # page: what adrp has left in each register
        all_ = struct.unpack(f"<{s['sh_size'] // 4}I", d[:s["sh_size"] & ~3])
        for n, w in enumerate(all_):
            at += 4
            top = w >> 24
            if top & 0x1f == 0x10:                                   # adr, adrp
                v = (w >> 5 & 0x7ffff) << 2 | w >> 29 & 3
                v -= (v & 1 << 20) << 1
                if w >> 31:
                    page[w & 31] = (at & ~4095) + (v << 12)
                    continue
                if NOP in all_[max(0, n - 1):n + 2]:                 # what a linker leaves of an adrp and an add
                    taken[at + v] = True
            elif w >> 22 == 0x244:                                   # add x, x, #n
                if w >> 5 & 31 in page:
                    v = page[w >> 5 & 31] + (w >> 10 & 0xfff)
                    if lib.in_code(v):
                        taken[v] = True
                    else:
                        data.add(v)
            elif top & 0xfc == 0x94:                                 # bl
                v = w & 0x3ffffff
                v = at + ((v - ((v & 1 << 25) << 1)) << 2)
                while k < len(known) and sum(known[k]) <= at:
                    k += 1
                (sure if k < len(known) and known[k][0] <= at else maybe).add(v)
                if page:
                    page = {r: v for r, v in page.items() if r > 18}
                continue
            elif top & 0x3b == 0x18 and w >> 30 != 3:                # ldr from beside the code
                v = w >> 5 & 0x7ffff
                v = at + ((v - ((v & 1 << 18) << 1)) << 2)
                words.update(range(v, v + (4 << (w >> 30) if top & 4 else 8 if w >> 30 == 1 else 4), 4))
            elif w & 0xfffffc1f in (0xd65f0000, 0xd61f0000) or w >> 26 == 5:
                page = {}
            if page and w & 31 in page:                              # most instructions set the register that they name there
                del page[w & 31]
    return {t: sure_ for t, sure_ in taken.items() if t & 3 == 0 and t not in words and lib.in_code(t)}, words, sorted(data), sure, maybe


def base_of(m):
    """x register, or "sp", that a memory operand starts from"""
    return "sp" if NAME[m.base] == "sp" else NUMBER[m.base]


READS_ONLY = ("st", "cmp", "cmn", "tst", "cb", "tb", "ccm", "b", "fcmp", "fccmp", "prf", "ret", "nop", "dmb", "msr")


class Flow:
    """The part of a function (recomp.Fn) that knows where its instructions lead"""
    land, astray = {}, 0                                             # address of a call -> (where an exception that comes out of it goes on, ...)

    # ---- which instructions
    def words(self, at, n):
        """The n words at an address: (address, word)"""
        return enumerate(struct.unpack(f"<{n}I", self.lib.read(at, 4 * n)), at >> 2)

    def all_of(self, size):
        """Everything from the start, size bytes: the tables say so"""
        ins, data, holes = [], set(), []
        for at, w in self.words(self.va, size >> 2):
            i = decode(w, at << 2)
            if i is None:
                holes.append(at << 2)
                i = Word(at << 2)
            elif w & 0x3b000000 == 0x18000000 and i.address not in data:
                data.update(literal(i))
            ins.append(i)
        self.ins, self.jumps = [Word(i.address) if i.address in data else i for i in ins] if data else ins, {}
        self.unknown += [f"undecodable word at {a:#x}" for a in holes if a not in data]
        self.stop = self.end = self.va + (size & ~3)
        self.land = self.lands()
        self.link()
        while self.unsettled():                                      # one table may be found by a way that goes through another
            self.link()

    def unsettled(self):
        """Look at every jump again, now that more is known; whether it changed something"""
        old, self.odd, self.consts, self.calls = dict(self.jumps), [], None, set()
        for k, i in enumerate(self.ins):
            if i.way == JUMPS_FAR:
                self.settle(k)
        self.looks += 1
        return self.jumps != old and self.looks < 9

    def reached(self, room):
        """Only what can be reached from the start, without going past room bytes: nothing says where it ends"""
        self.stop, self.jumps = self.va + (room & ~3), {}
        self.explore()
        while self.jumps and self.unsettled():                       # what a jump seemed to be when half of the code was missing
            self.explore()

    def explore(self):
        lib, va, at, data = self.lib, self.va, {}, set()
        self.end, self.unknown, todo = self.stop, [], [va]
        while todo:
            while todo:
                a = todo.pop()
                called, words = None, iter(())                       # called: a call with nothing after it so far
                while va <= a < self.stop and a not in at and a not in data:
                    _, w = next(words, (0, None))
                    if w is None:
                        words = self.words(a, min(64, self.stop - a >> 2))
                        continue
                    if called and saves(w):                          # after a call that never returns starts another function
                        break
                    i = at[a] = decode(w, a) or Word(a)
                    a += 4
                    if i.way == GOES_ON:
                        if w & 0x3b000000 == 0x18000000:
                            data.update(literal(i))
                        if w != NOP:
                            called = None
                    elif i.way in (MAY_JUMP, JUMPS):
                        todo.append(i.operands[-1].imm)
                        called = None
                        if i.way == JUMPS:
                            break
                    elif i.way >= CALLS:
                        called = i
                        if i.way == CALLS and lib.import_name(i.operands[0].imm) in NEVER_BACK:
                            break
                    else:
                        if i.mnemonic == ".word":
                            self.unknown.append(f"undecodable word at {i.address:#x}")
                        break
            self.ins = [at[a] for a in sorted(at)]
            self.link()
            for k, i in enumerate(self.ins):
                if i.way == JUMPS_FAR:
                    t = self.jumps.get(i.address, "?")
                    t = self.settle(k) if t == "?" else t
                    if isinstance(t, list):
                        todo += [x for x in t if va <= x < self.stop and x not in at]
        if "?" in self.jumps.values():                               # anything after it may be where it goes
            last = NOP
            for a, w in self.words(va, min(1 << 14, self.stop - va >> 2)):
                a <<= 2
                if a not in at:
                    if a not in data and saves(w) and ended(last):
                        break
                    at[a] = a not in data and decode(w, a) or Word(a)
                last = w
            self.ins = [at[a] for a in sorted(at)]
        if self.jumps:
            self.link()
        self.end = self.ins[-1].address + 4

    def spans(self):
        """[(start, end)] of the code in this function"""
        out = []
        for i in self.ins:
            if out and out[-1][1] == i.address:
                out[-1][1] += 4
            else:
                out.append([i.address, i.address + 4])
        return [tuple(x) for x in out]

    def link(self):
        """Cut it into blocks that run from the start to the end, and say which goes to which"""
        ins = self.ins
        where = self.where = {i.address: k for k, i in enumerate(ins)}
        led, first, ends, next_ = set(), {0}, [], self.va            # led: what something jumps to
        for k, i in enumerate(ins):
            if i.address != next_:
                first.add(k)
            next_ = i.address + 4
            if i.way:
                if i.way <= JUMPS_FAR:
                    to = [where[t] for t in self.targets(i) if t in where]
                    led.update(to)
                    first.add(k + 1)
                    ends.append((k, to))
                elif i.way == STOPS:
                    first.add(k + 1)
                elif i.address in self.land:
                    led.add(where[self.land[i.address][0]])
                    ends.append((k, [where[self.land[i.address][0]]]))
                    first.add(k + 1)
        first |= led
        first.discard(len(ins))
        self.led, self.first = led, sorted(first)
        self.block = {k: b for b, k in enumerate(self.first)}
        jumps, self.after, self.before = dict(ends), [], [[] for _ in self.first]
        for b, end in enumerate(self.first[1:] + [len(ins)]):
            i = ins[end - 1]
            to = [self.block[k] for k in jumps[end - 1]] if end - 1 in jumps else []
            if (i.way <= MAY_JUMP or i.way >= CALLS) and end < len(ins) and ins[end].address == i.address + 4:
                to.append(b + 1)
            self.after.append(to)
            for t in to:
                self.before[t].append(b)

    def targets(self, i):
        """Where i jumps to, as far as it is known"""
        if i.way == JUMPS_FAR:
            t = self.jumps.get(i.address)
            return t if isinstance(t, list) else []
        return [i.operands[-1].imm]

    def prev(self, k):
        """The instructions that can come right before instruction k"""
        b = self.block.get(k)
        return [k - 1] if b is None else [(self.first[p + 1] if p + 1 < len(self.first) else len(self.ins)) - 1 for p in self.before[b]]

    # ---- where a register comes from
    @staticmethod
    def sets(i, n):
        """Whether i sets general register n"""
        o = i.operands
        if i.writeback and any(x.type == OP_MEM and NUMBER[x.mem.base] == n for x in o):
            return True
        if not o or o[0].type != OP_REG or i.mnemonic.startswith(READS_ONLY):
            return False
        return NUMBER[o[0].reg] == n or i.mnemonic.startswith("ldp") and NUMBER[o[1].reg] == n

    def last(self, k, n):
        """The instructions that can have set general register n, or place (n,) of the stack, last before instruction k;
        None among them if it can also come from outside, or a call has lost it"""
        if isinstance(n, tuple):
            if self.kept is None:                                    # {instruction: {place of the stack: register put there}}
                self.kept = {}
                for j, i in enumerate(self.ins):
                    if i.mnemonic in ("str", "stp", "stur") and i.operands[-1].type == OP_MEM:
                        at = self.slot(i.operands[-1].mem)
                        if at is not None:
                            self.kept[j] = {at + 8 * r: NUMBER[o.reg] for r, o in enumerate(i.operands[:-1])}
            sets, lost = lambda j, i: n[0] in self.kept.get(j, ()), False
        else:
            sets, lost = lambda j, i: self.sets(i, n), n < 19 or n == 30
        out, seen, todo = set(), set(), self.prev(k)
        if not k:
            out.add(None)
        while todo:
            j = todo.pop()
            if j in seen:
                continue
            seen.add(j)
            i = self.ins[j]
            if sets(j, i):
                out.add(j)
            elif lost and i.way >= CALLS:
                out.add(None)
            else:
                if not j:
                    out.add(None)
                todo += self.prev(j)
        return out

    def slot(self, m):
        """The place in the stack that a memory operand names, as a distance from sp; None: not in the stack"""
        b = base_of(m)
        if m.index or b not in ("sp", 29):
            return None
        if b == 29:
            if self.frame is None:                                   # where the frame pointer points
                self.frame = next((x.operands[2].imm if len(x.operands) > 2 else 0 for x in self.ins[:200]
                                   if x.mnemonic in ("add", "mov") and x.op_str.startswith("x29, sp")), 1 << 30)
            return m.disp + self.frame
        return m.disp

    def values(self, k, n, deep=0, seen=None):
        """The constants that general register n can have before instruction k: addresses, mostly. Not all, if some
        way to get there is not understood."""
        seen = set() if seen is None else seen
        if n is None or deep > 12 or (k, n) in seen:
            return set()
        seen.add((k, n))
        out, got = set(), self.lib.got
        for d in self.last(k, n):
            if d is None:
                continue
            i = self.ins[d]
            m, o = i.mnemonic, i.operands
            back = lambda r: self.values(d, NUMBER[o[r].reg], deep + 1, seen)
            if m in ("adr", "adrp"):
                out.add(o[1].imm)
            elif m == "add" and o[2].type == OP_IMM:
                out |= {v + (o[2].imm << o[2].shift.value) for v in back(1)}
            elif m == "sub" and o[2].type == OP_IMM:
                out |= {v - (o[2].imm << o[2].shift.value) for v in back(1)}
            elif m == "mov" and o[1].type == OP_REG:
                out |= back(1)
            elif m in ("mov", "movz", "movn") and o[1].type == OP_IMM:
                v = o[1].imm << o[1].shift.value
                out.add((~v if m == "movn" else v) & ((1 << 32) - 1 if i.op_str[0] == "w" else (1 << 64) - 1))
            elif m == "movk":
                sh = o[1].shift.value
                out |= {v & ~(0xffff << sh) | o[1].imm << sh for v in back(0)}
            elif m == "ldr" and o[1].type == OP_IMM:
                out |= {got[o[1].imm]} if o[1].imm in got else set()
            elif m == "ldr" and o[1].type == OP_MEM and not o[1].mem.index and not i.writeback and len(o) == 2:
                at = self.slot(o[1].mem)
                if at is None:
                    out |= {got[v + o[1].mem.disp] for v in self.values(d, NUMBER[o[1].mem.base], deep + 1, seen) if v + o[1].mem.disp in got}
                    continue
                for j in self.last(d, (at,)):
                    if j is not None:
                        out |= self.values(j, self.kept[j][at], deep + 1, seen)
        return out

    # ---- br: a switch, or a tail call through a pointer
    def settle(self, k):
        i, self.why, self.frame, self.kept = self.ins[k], "", None, None
        t = self.jumps[i.address] = self.jump(k)
        if t == "?":
            near = self.ins[max(0, k - 9):k + 1]
            self.odd.append((self.why or " ".join(x.mnemonic for x in near), "; ".join(f"{x.mnemonic} {x.op_str}" for x in near)))
        return t

    def jump(self, k):
        """The targets of the br at k; None for a tail call; "?" when it looks like a switch but is not
        one of the shapes compilers make, and then every instruction must stay reachable."""
        ins = self.ins
        from_ = [d for d in self.last(k, NUMBER[ins[k].operands[0].reg]) if d is not None]
        adds = [d for d in from_ if ins[d].mnemonic == "add" and ins[d].operands[2].type == OP_REG]
        if not adds:
            out = set()
            for d in from_:                                          # goto *labels[n]
                x = ins[d]
                if x.mnemonic == "ldr" and x.operands[1].type == OP_MEM and x.operands[1].mem.index:
                    for t in self.values(d, NUMBER[x.operands[1].mem.base]):
                        while self.lib.got.get(t) is not None and self.va <= self.lib.got[t] < self.stop:
                            out.add(self.lib.got[t])
                            t += 8
            return sorted(out) or None
        out, hidden = set(), True
        for d in adds:
            t = self.switch(d)
            if t is None:
                t = self.disguised(d)
                self.calls.update(t)
            else:
                hidden = False
            if not t:
                return "?"
            out |= t
        if hidden and not all(self.va <= t < self.stop for t in out):
            return "?" if any(self.va < t < self.stop for t in out) else None
        return sorted(out)

    def copied(self, k, n):
        """The instructions that can have made what general register n holds before instruction k, seen through moves"""
        out, seen, todo = set(), set(), [(k, n)]
        while todo:
            at = todo.pop()
            for d in self.last(*at) if at not in seen else ():
                if d is not None:
                    o = self.ins[d].operands
                    if self.ins[d].mnemonic == "mov" and o[1].type == OP_REG and NUMBER[o[1].reg] is not None:
                        todo.append((d, NUMBER[o[1].reg]))
                    else:
                        out.add(d)
            seen.add(at)
        return out

    def disguised(self, j):
        """A jump through an encrypted pointer: a number is added to what is read from a table of addresses, all of
        them known. The mod's code is full of them."""
        a, out = self.ins[j], set()
        for x, y in ((1, 2), (2, 1)):
            keys, how = self.values(j, NUMBER[a.operands[y].reg]), a.operands[2]
            for e in self.copied(j, NUMBER[a.operands[x].reg]) if len(keys) == 1 else ():
                ld = self.ins[e]
                if ld.mnemonic != "ldr" or ld.operands[1].type != OP_MEM or ld.op_str[0] != "x":
                    continue
                key, mem = next(iter(keys)), ld.operands[1].mem
                if y == 2:
                    if how.ext in (A.ARM64_EXT_SXTW, A.ARM64_EXT_UXTW):
                        key = (key & (1 << 32) - 1) - ((key >> 31 & 1) << 32 if how.ext == A.ARM64_EXT_SXTW else 0)
                    key <<= how.shift.value
                for t in self.values(e, NUMBER[mem.base]):
                    t += mem.disp
                    v = self.lib.got.get(t)
                    while v is not None:
                        v = v + key & (1 << 64) - 1
                        if not self.lib.in_code(v) or v & 3 or mem.index and not self.va <= v < self.stop:
                            break
                        out.add(v)
                        if not mem.index:
                            break
                        t += 8
                        v = self.lib.got.get(t)
        return out

    def switch(self, j):
        """Where the add at j can lead, if it adds an entry of a table to an address; None: not that"""
        ins, sizes = self.ins, {"ldrb": 1, "ldrh": 2, "ldrsb": 1, "ldrsh": 2, "ldrsw": 4, "ldr": 4}
        a = ins[j].operands
        for x, y in ((1, 2), (2, 1)):
            loads = [e for e in self.last(j, NUMBER[a[y].reg]) if e is not None and ins[e].mnemonic in sizes and ins[e].operands[1].type == OP_MEM
                     and (ins[e].mnemonic != "ldr" or ins[e].op_str[0] == "w")]
            bases = self.values(j, NUMBER[a[x].reg]) if loads else ()
            if not bases:
                continue
            out, shift = set(), a[y].shift.value
            for e in loads:
                size, mem = sizes[ins[e].mnemonic], ins[e].operands[1].mem
                # the sign may come from the load or, in GCC's code, from the addition
                signed = ins[e].mnemonic.startswith("ldrs") or size == 4 or a[y].ext in (A.ARM64_EXT_SXTB, A.ARM64_EXT_SXTH, A.ARM64_EXT_SXTW)
                at, index, tables = e, NUMBER[mem.index] if mem.index else None, self.values(e, NUMBER[mem.base])
                if not mem.index:                                    # table + index is added up before
                    tables = set()
                    for d in self.last(e, NUMBER[mem.base]):
                        if d is not None and ins[d].mnemonic == "add" and ins[d].operands[2].type == OP_REG:
                            for p, q in ((1, 2), (2, 1)):
                                v = self.values(d, NUMBER[ins[d].operands[p].reg])
                                if v:
                                    tables, index, at = v, NUMBER[ins[d].operands[q].reg], d
                limit = self.bound(at, index)
                found = [self.entries(b, t + mem.disp, size, signed, shift, limit) for t in tables or self.tables() for b in bases]
                best = set().union(*(f for f, sure in found if sure))                        # of several, only those that make sense
                if not best and tables and len(found) == 1 and found[0][1] is None:
                    best = found[0][0]
                if not best:
                    return set()
                out |= best
            return out
        return None

    def entries(self, base, table, size, signed, shift, limit):
        """(where the entries of a table lead, whether they make sense: None if they do as long as it is the only one)"""
        refs = self.lib.refs                                         # another table can not start before this one ends
        k = bisect.bisect_right(refs, table)
        out, far, at = set(), set(), None
        for n in range(limit or min(4096, (refs[k] - table) // size if k < len(refs) else 4096)):
            try:
                t = base + (int.from_bytes(self.lib.read(table + n * size, size), "little", signed=signed) << shift)
            except ValueError:
                t = 1
            if self.va <= t < self.stop and not t & 3:
                (far if far else out).add(t)
            elif t != self.end or self.loose:                        # else a case the compiler knew impossible: nothing there
                if at is None:
                    at, self.why = n, f"entry {n} of {limit} leads to {t - self.va:+#x} in {self.stop - self.va:#x}"
                if not limit:
                    return out, bool(out)
                if t & 3 or not self.loose or not self.lib.in_code(t):
                    return out, None if at >= 8 else False           # the last ones are never used: the comparison is not all there is to know
                far.add(t)                                           # part of the function is beyond where it seemed to end
        return out | far, None if far else True

    def tables(self):
        """Every address of data that the function takes: when it can not be known which one is a switch's table,
        those that make sense for it are all considered. It only adds cases."""
        if self.consts is None:
            page, self.consts = {}, set()
            for i in self.ins:
                if i.mnemonic == "adrp":
                    page[NUMBER[i.operands[0].reg]] = i.operands[1].imm
                elif i.mnemonic == "add" and i.operands[2].type == OP_IMM and NUMBER[i.operands[1].reg] in page:
                    v = page[NUMBER[i.operands[1].reg]] + (i.operands[2].imm << i.operands[2].shift.value)
                    if not self.lib.in_code(v):
                        self.consts.add(v)
        return self.consts

    def bound(self, k, n):
        """How many entries a table read at k with index n has, from the comparison before it; None: not found"""
        conds = []
        for _ in range(100):
            ps = self.prev(k)
            if n is None or not ps or not k:
                return None
            p = k - 1 if k - 1 in ps else ps[0]
            i = self.ins[p]
            m, o = i.mnemonic, i.operands
            if m.startswith("b."):
                conds.append((m[2:], self.where.get(o[0].imm) == k))
            elif m in ("cmp", "subs") and o[-1].type == OP_IMM and NUMBER[o[-2].reg] == n:
                for c, taken in conds:
                    if (c, taken) in (("hi", 0), ("ls", 1), ("gt", 0), ("le", 1)):
                        return (o[-1].imm << o[-1].shift.value) + 1
                    if (c, taken) in (("hs", 0), ("lo", 1), ("cs", 0), ("cc", 1), ("ge", 0), ("lt", 1)):
                        return o[-1].imm << o[-1].shift.value
                conds = []
            elif self.sets(i, n):
                if m in ("mov", "uxtb", "uxth", "uxtw", "sxtb", "sxth", "sxtw") and o[1].type == OP_REG:
                    n = NUMBER[o[1].reg]
                elif m == "and" and o[2].type == OP_IMM and 0 < o[2].imm < 4096:
                    return o[2].imm + 1
                elif m == "ubfx" and o[3].imm < 12:
                    return 1 << o[3].imm
                else:
                    return None
            elif i.way >= CALLS and n < 19:
                return None
            k = p
        return None

    # ---- which registers it needs
    def reads(self, k):
        """The registers whose old value matters to instruction k, as bits, apart from those that it saves for their
        owner; and those"""
        used, wrote, text, partial = self.facts[k][:4]
        for kind, n in bits(used & wrote & ~partial & ~FLAGS):       # read, or only set? The C says it
            if not re.search(rf"\b{kind}{n}\b(?!(?:\.\w+(?:\[[^]]*\])?)? = )", text):
                used &= ~(1 << (n if kind == "x" else 32 + n))
        i, saved = self.ins[k], 0
        if i.mnemonic in ("str", "stp", "stur") and i.operands[2 if i.mnemonic == "stp" else 1].type == OP_MEM:
            m = i.operands[2 if i.mnemonic == "stp" else 1].mem
            if base_of(m) in ("sp", 29):
                for o in i.operands[:2 if i.mnemonic == "stp" else 1]:
                    name = NAME[o.reg]
                    if name[0] in "xd" and name[1:].isdigit():
                        saved |= 1 << (int(name[1:]) + (32 if name[0] == "d" else 0))
        saved &= used & (KEPT | LR)
        return used & ~saved, saved

    def needs(self):
        """What it reads without having set it: (registers it expects at the start, {call or jump elsewhere: what is
        not set by then}, {call: what is read after it, though calls lose it}, the registers it saves)"""
        ins, facts, first, after, leaves = self.ins, self.facts, self.first, self.after, self.leaves
        blocks = list(zip(first, first[1:] + [len(ins)]))
        if self.anywhere:                                            # it can go to any place that nothing falls into
            to = [b for b, k in enumerate(first) if k and (JUMPS <= ins[k - 1].way <= STOPS or ins[k - 1].address + 4 != ins[k].address)]
            after = [to if ins[end - 1].way == JUMPS_FAR and self.jumps[ins[end - 1].address] == "?" else t for t, (_, end) in zip(after, blocks)]
        lost, moved, change = LOST & ~RESULTS, 1 << 65, []           # moved: sp has not been changed, so there is no frame
        for k, end in blocks:                                        # what each block leaves set, and what it loses
            w = g = 0
            for k in range(k, end):
                x = facts[k][1]
                if x & SP:
                    x |= moved
                w |= x
                g = (g & ~x) | (lost if ins[k].way >= CALLS else 0)
            change.append((~w, g))
        open_, seen, work = [0] * len(first), bytearray(len(first)), [0]
        open_[0], seen[0] = OPEN | moved, 1
        while work:                                                  # what can be not set at the start of each
            b = work.pop()
            out = open_[b] & change[b][0] | change[b][1]
            for t in after[b]:
                if not seen[t] or out & ~open_[t]:
                    seen[t] = 1
                    open_[t] |= out
                    work.append(t)
        elsewhere, own, reads = {}, 0, {}
        for b, (k, end) in enumerate(blocks):
            o = open_[b]
            for k in range(k, end) if seen[b] else ():
                used, wrote = facts[k][:2]
                if used & o:
                    r, s = self.reads(k)
                    if s & o and (not o & moved or ins[k].writeback):
                        own |= s
                    else:
                        r |= s
                    if r & o:
                        reads[k] = r & o
                if wrote:
                    o &= ~(wrote | moved) if wrote & SP else ~wrote
                if k in leaves:
                    for t in leaves[k]:
                        elsewhere[t] = elsewhere.get(t, 0) | o & ~moved
                if ins[k].way >= CALLS:
                    o |= lost
        if not reads:
            return 0, elsewhere, {}, own
        before, live, uses, back = [[] for _ in first], [0] * len(first), [], {}
        for b, (k, end) in enumerate(blocks):
            for t in after[b]:
                before[t].append(b)
            u = 0
            for k in range(end - 1, k - 1, -1):
                u = u & ~facts[k][1] | reads.get(k, 0)
            uses.append(u)
        work = list(range(len(first)))
        while work:                                                  # and from where that can come: the start, or some calls
            b = work.pop()
            u = uses[b]
            for t in after[b]:
                u |= live[t] & change[b][0]
            if u & ~live[b]:
                live[b] |= u
                work += before[b]
        for b, (k, end) in enumerate(blocks):
            u = 0
            for t in after[b]:
                u |= live[t]
            if not (u | uses[b]) & LOST:
                continue
            for k in range(end - 1, k - 1, -1):
                if ins[k].way >= CALLS and u & LOST and k in leaves:
                    back[leaves[k][0]] = back.get(leaves[k][0], 0) | u & LOST
                u = u & ~facts[k][1] | reads.get(k, 0)
        return live[0] & OPEN & ~own, elsewhere, back, own           # what it saves was its caller's: if read, it was only junk
