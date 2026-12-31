"""C++ exceptions, as the original's tables describe them: which calls of a function an exception can come back
from, where it goes on then, and which functions climb the stack to look for such a place. Those read the stack
and the return addresses of the original, which do not exist here: runtime/throw.cc has others.
"""
import bisect, collections, struct

SIZE = {0: 8, 2: 2, 3: 4, 4: 8, 10: 2, 11: 4, 12: 8}                 # of a pointer, by how a table says that it is written
CLIMBERS = {"_Unwind_RaiseException", "_Unwind_Resume", "_Unwind_Resume_or_Rethrow", "_Unwind_ForcedUnwind", "_Unwind_Backtrace"}
# what can throw among the functions that Android provides: these, and those that call the game back
THROWS = CLIMBERS | {"qsort", "pthread_once", "dl_iterate_phdr"}


def number(d, p):
    """(the LEB128 number at d[p], where the next thing is)"""
    v = shift = 0
    while True:
        x = d[p]
        p += 1
        v |= (x & 127) << shift
        shift += 7
        if x < 128:
            return v, p


def pointer(d, p, how, at):
    """(the pointer at d[p], or 0; where the next thing is); d starts at address at"""
    n = SIZE[how & 15]
    v = int.from_bytes(d[p:p + n], "little", signed=how & 8 != 0)
    return v + at + p if v and how & 0x70 == 0x10 else v, p + n


def functions(d, at):
    """[(start, size, its table for exceptions, or 0)] of the functions in .eh_frame, which starts at address at"""
    p, how, out = 0, {}, []
    u32 = lambda p: int.from_bytes(d[p:p + 4], "little")
    while p + 8 <= len(d) and u32(p):
        n, body = u32(p), p + 4
        if n == 0xffffffff:
            break                                                    # 64-bit records: not seen on Android
        back = u32(body)
        if back == 0:                                                # a CIE: how the records of its functions are written
            z = d.index(0, body + 5)
            extra, q, code, table = d[body + 5:z].decode("latin1"), z + 1, 0, 0xff
            for _ in range(4 if extra[:1] == "z" else 3):            # code align, data align, return register, how much is extra
                q = number(d, q)[1]
            for x in extra[1:] if extra[:1] == "z" else "":
                if x == "R":
                    code = d[q]; q += 1
                elif x == "L":
                    table = d[q]; q += 1
                elif x == "P":
                    q += 1 + SIZE.get(d[q] & 15, 8)
            how[p] = code, table
        else:
            code, table = how.get(body - back, (0, 0xff))
            if code & 15 in SIZE:
                start, q = pointer(d, body + 4, code, at)
                size = int.from_bytes(d[q:2 * q - body - 4], "little")
                if start and size and size % 4 == 0:
                    q, t = number(d, 2 * q - body - 4)[1] if table != 0xff else 0, 0
                    if q and table & 15 in SIZE:
                        t = pointer(d, q, table, at)[0]
                    out.append((start, size, t))
        p = body + n
    return out


def landings(d, p, at, start):
    """[(from, to, where an exception that comes out of a call there goes on, what that place asks of it: an action,
    0 if it is there for any)] of the function at start, whose table is at d[p]; d starts at address at"""
    first, how = start, d[p]
    p += 1
    if how != 0xff:
        first, p = pointer(d, p, how, at)
    how, p = d[p], p + 1
    if how != 0xff:
        p = number(d, p)[1]
    how = d[p]
    size, p = number(d, p + 1)
    one = (lambda p: number(d, p)) if how & 15 == 1 else lambda p: pointer(d, p, how & 15, 0)
    out, end = [], p + size
    while p < end:
        a, p = one(p)
        n, p = one(p)
        to, p = one(p)
        ask, p = number(d, p)
        if to:
            out.append((start + a, start + a + n, first + to, ask))
    return out


def climbers(lib):
    """{address: name} of the functions that climb the stack. When they have lost their names, LLVM's and GCC's can still be
    told by how they save every register of the machine, or put them back: nothing else does that."""
    out = {v: n for v, n in lib.names.items() if n in CLIMBERS}
    if {"_Unwind_RaiseException", "_Unwind_Resume"} <= set(out.values()) or not lib.lsda:
        return out
    starts = sorted(lib.funcs)

    def of(a):
        k = bisect.bisect_right(starts, a) - 1
        return starts[k] if k >= 0 and a < starts[k] + lib.funcs[starts[k]] else None
    for s in lib.code:
        at, d = s["sh_addr"], s.data()
        words = lambda a, b: struct.unpack_from(f"<{(b - a) // 4}I", d, a - at)

        def places(w):
            p, code = -4, w.to_bytes(4, "little")
            while True:
                p = d.find(code, p + 4 if p % 4 == 0 else p + 1)
                if p < 0:
                    return
                if p % 4 == 0:
                    yield at + p

        def calls(a, b):
            return [(a + 4 * n, a + 4 * (n + (w & 0x3ffffff) - ((w & 1 << 25) << 1))) for n, w in enumerate(words(a, b)) if w >> 26 == 0x25]
        save = set()
        for a in places(0xa9000400):                                 # LLVM's __unw_getcontext: stp x0, x1, [x0]; stp x2, x3, [x0, #16]...
            if at < a <= at + len(d) - 12 and words(a, a + 12)[1:] == (0xa9010c02, 0xa9021404):
                save.add(a - 4 if words(a - 4, a) == (0xd503245f,) else a)         # after bti c
        first = collections.Counter()
        for a in places(0x8b2463ff):                                 # GCC's __builtin_eh_return: add sp, sp, x4
            f = of(a)
            if f is not None:
                first.update([t for _, t in calls(f, f + lib.funcs[f])][:1])
        save |= {t for t, n in first.items() if n > 1}
        for t in save:
            near = 1 << 20                                           # they come from the same library
            for a, to in calls(max(at, t - near), min(at + (len(d) & ~3), t + near)):
                f = of(a) if to == t else None
                if f is None or f in out:
                    continue
                name = "_Unwind_Backtrace"
                for w in words(f, f + lib.funcs[f]):                 # what it does first with what the exception keeps for it, at 16
                    if w >> 5 & 31 in (29, 31):
                        continue
                    pair = w & 0xffff8000 == 0xa9010000
                    if pair or w & 0xfffffc00 == 0xf9000800:
                        name = "_Unwind_RaiseException" if w & 31 == 31 else "_Unwind_ForcedUnwind"
                    elif w & 0xfffffc00 == 0xf9400800:
                        name = "_Unwind_Resume"
                    else:
                        continue
                    break
                out[f] = name
    return out
