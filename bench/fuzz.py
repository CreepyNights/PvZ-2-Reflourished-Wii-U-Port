#!/usr/bin/env python3
"""Random programs full of loops, branches and calls, native against recompiled on PowerPC.
  fuzz.py [programs] [first seed]"""
import concurrent.futures as cf, os, random, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TY = {"u": "uint32_t", "l": "uint64_t", "f": "float", "d": "double"}


def program(seed):
    R = random.Random(seed)
    fns, out = [], ["#include <stdint.h>", "#define N __attribute__((noinline))"]

    def expr(vs, t, depth=0):
        same = [v for v, k in vs if k == t]
        if t in "fd":
            pick = R.randrange(4)
            if pick == 0 or not same:
                ints = [v for v, k in vs if k in "ul"]
                return f"({TY[t]})(int32_t)({R.choice(ints)} & 1023)" if ints else "1.5f"
            a = R.choice(same)
            return a if depth > 1 or pick == 1 else f"({a} * 0.5f {R.choice('+-')} {expr(vs, t, depth + 1)} * 0.25f)"
        if depth > 2 or R.random() < .3:
            return R.choice(same) if same and R.random() < .8 else f"{R.randrange(1 << 16)}u"
        fl = [v for v, k in vs if k in "fd"]
        if fl and R.random() < .15:
            return f"(uint32_t)(int32_t)({R.choice(fl)})"
        if R.random() < .2:
            return f"(uint32_t)({R.choice([v for v, _ in vs if _ in 'ul'] or ['3'])} >> {R.randrange(1, 31)})"
        a, b = expr(vs, t, depth + 1), expr(vs, t, depth + 1)
        op = R.choice(["+", "-", "*", "^", "&", "|", "<", "==", "/"])
        return f"({a} / ({b} | 1u))" if op == "/" else f"({a} {op} {b})"

    def call(vs, me):
        r, ps, ptr = R.choice(fns[:me])
        name = f"p{fns.index((r, ps, ptr))}" if ptr else f"g{fns.index((r, ps, ptr))}"
        return r, f"{name}({', '.join(expr(vs, p) for p in ps)})"

    def block(vs, me, depth):
        code = []
        for _ in range(R.randrange(2, 5)):
            k = R.random()
            v, t = R.choice([x for x in vs if not x[0].startswith("i")])
            chain = [f for f in range(me) if fns[f][:2] == (t, [t])]
            if k < .3 and chain:
                # the result of one round is the argument of the next, straight from register to register
                g, c = R.choice(chain), f"c{depth}"
                code.append(f"{{ uint32_t {c} = {R.randrange(1, 5)}; do {v} = g{g}({v}); while (--{c}); }}")
            elif k < .35 and me:
                r, c = call(vs, me)
                if r in "fd" and t in "ul":
                    c = f"(int32_t)({c})"
                elif r in "ul" and t in "fd":
                    c = f"(int32_t)({c} & 1023)"
                code.append(f"{v} = {c};" if t in "fd" or R.random() < .5 else f"{v} += {c};")
            elif k < .5 and depth < 2:
                i = f"i{depth}"
                code.append(f"for (uint32_t {i} = 0; {i} < {R.randrange(1, 4)}u; {i}++) {{ {block(vs + [(i, 'u')], me, depth + 1)} }}")
            elif k < .65 and depth < 3:
                code.append(f"if ({expr(vs, 'u')} & {1 << R.randrange(4)}) {{ {block(vs, me, depth + 1)} }}"
                            + (f" else {{ {block(vs, me, depth + 1)} }}" if R.random() < .5 else ""))
            else:
                code.append(f"{v} = {expr(vs, t)};")
        return " ".join(code)

    for n in range(7):
        r, ps = R.choice("ullufd"), [R.choice("uullfd") for _ in range(R.randrange(1, 11))]
        if n < 3:                                                    # one-argument functions that chain
            r = R.choice("ulfd")
            ps = [r]
        vs = [(f"a{k}", p) for k, p in enumerate(ps)] + [("x", "u"), ("y", "l"), ("z", "f")]
        body = "uint32_t x = 1; uint64_t y = 2; float z = 3; " + block(vs, n, 0)
        tail = [f for f in range(n) if fns[f][0] == r]
        ret = expr(vs, r)
        if tail and R.random() < .4:
            f = R.choice(tail)
            ret = f"g{f}({', '.join(expr(vs, p) for p in fns[f][1])})"
        mix = " + ".join(f"({TY[r]}){v}" for v, k in vs if (k in "fd") == (r in "fd")) or "0"
        out.append(f"static N {TY[r]} g{n}({', '.join(f'{TY[p]} a{k}' for k, p in enumerate(ps))}) {{ {body} "
                   + (f"if (x & 1) return {ret}; return {mix}; }}"))
        ptr = R.random() < .4
        if ptr:
            out.append(f"static {TY[r]} (*volatile p{n})({', '.join(TY[p] for p in ps)}) = g{n};")
        fns.append((r, ps, ptr))
    args = lambda ps: ", ".join("h & 1023" if p in "fd" else "h + i" for p in ps)
    calls = " ".join(f"h = h * 31 + (uint32_t){'(int32_t)' if r in 'fd' else ''}g{k}({args(ps)});" for k, (r, ps, _) in enumerate(fns))
    out.append('__attribute__((visibility("default"))) uint32_t k_fuzz(uint32_t h) { '
               f"for (uint32_t i = 0; i < 3; i++) {{ {calls} }} return h; }}")
    return "\n".join(out) + "\n"


MAIN = """#include "guest.h"
#include <stdio.h>
uint32_t k_fuzz(uint32_t);
int main(void) { if (!guest_load()) return 2;
  for (uint32_t i = 1; i < 40; i++) { uint64_t a = i * 77777u; uint32_t w = k_fuzz((uint32_t)a), g = (uint32_t)guest_run("k_fuzz", 1, &a);
    if (w != g) { printf("input %u: %08x %08x\\n", (unsigned)a, (unsigned)w, (unsigned)g); return 1; } } return 0; }
"""


def run(seed):
    with tempfile.TemporaryDirectory() as d:
        p = lambda n: os.path.join(d, n)
        open(p("f.c"), "w").write(program(seed)); open(p("m.c"), "w").write(MAIN)
        sh = lambda *c: subprocess.run(c, capture_output=True, text=True, timeout=60)
        o = R = random.Random(seed).choice(["-O1", "-O2", "-Os"])
        r = sh("clang", "--target=aarch64-linux-android21", "-ffreestanding", o, "-w", "-ffp-contract=off", "-fPIC", "-fvisibility=hidden", "-nostdlib", "-shared", "-fuse-ld=lld", p("f.c"), "-o", p("f.so"))
        if r.returncode:
            return seed, "BUILD " + r.stderr[-300:]
        r = sh(sys.executable, f"{ROOT}/recomp/recomp.py", "translate", "--strict", p("f.so"), "-o", p("g.c"))
        if r.returncode:
            return seed, "skip " + r.stderr.splitlines()[0]
        r = sh("powerpc-linux-gnu-gcc", "-std=gnu11", "-O2", "-w", "-ffp-contract=off", f"-I{ROOT}/runtime", "-static",
               p("g.c"), p("f.c"), p("m.c"), *[f"{ROOT}/runtime/{n}.c" for n in ("guest", "imports", "libc_text", "libc_file", "libc_sys", "libz", "threads")], "-DNO_ZLIB", "-o", p("t"), "-lm")
        if r.returncode:
            return seed, "BUILD " + r.stderr[-300:]
        r = sh("qemu-ppc", p("t"))
        return seed, "ok" if r.returncode == 0 else f"DIFFERENT {o} {r.stdout.strip()} {r.stderr.strip()[-100:]}"


n, first = int((sys.argv + ["60"])[1]), int((sys.argv + ["60", "1"])[2]) if len(sys.argv) > 2 else 1
with cf.ThreadPoolExecutor(os.cpu_count()) as ex:
    res = list(ex.map(run, range(first, first + n)))
for s, r in res:
    if r != "ok":
        print(f"seed {s}: {r}")
print(f"{sum(r == 'ok' for _, r in res)} ok, {sum(r.startswith('skip') for _, r in res)} skipped, "
      f"{sum(r[0] in 'BD' for _, r in res)} failed, of {n}")
sys.exit(any(r[0] in "BD" for _, r in res))
