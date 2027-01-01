#!/usr/bin/env python3
"""Do 64-bit sums survive an interruption that loses the carry? (recomp/carry.py)

Compiles sums for the processor of the console, makes them safe, and puts after every instruction another one that clears the
carry. Those must still be right, and the same without carry.py must be wrong, or the trial proves nothing.
Needs powerpc-linux-gnu-gcc and qemu-ppc."""
import os, re, subprocess, sys, tempfile
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "recomp"))
import carry
GCC = ["powerpc-linux-gnu-gcc", "-std=gnu11", "-mcpu=750", "-static"]
SUMS = """
a+b
a-b
a+24
a-24
-a
24-a
~0ull-a
a+(u32)b
a-(u32)b
a+(i64)(int)b
a<b
a>=b
(i64)a<(i64)b
(u32)a<(u32)b
(u32)a!=0
-(u64)((u32)a<(u32)b)
a*b
(u64)(u32)((int)a/8)
(i64)a/16
a+a
(u32)b-a
a*24+b
(a+b)>>1
a+0x8000
a-0x8000
a+0x100000000ull+1
(u32)a==0?0:b
a>b?a-b:b-a
a+b+((a+b)<a)
(i64)a<0?-a:a
(u32)a+(u64)(u32)b
a+0xffffffffffff8000ull
a-1
a+1
(i64)(a-b)>>3
a+0x7fffffff
-17-a
-16-(a+b)
-2-a
-32768-a
(u32)b-32768-a
""".split("\n")[1:-1]
VALUES = "0,1,2,8,23,24,25,0x7fff,0x8000,0x8001,0x7fffffff,0x80000000,0xffffffff,0xfffffff8,0x100000000ull,0x100000018ull,0xffffffff00000000ull,0xffffffffffffffffull,0xffffffffffffffe8ull,0x8000000000000000ull,0x7fffffffffffffffull,0x3ebaaf4000000010ull,0x1234567890abcdefull,0xfedcba9876543210ull"
MAIN = """
#include <stdio.h>
extern u64 (*const test[])(u64, u64), (*const good[])(u64, u64);
int main(void) {
    static const u64 v[] = { VALUES };
    int n = sizeof v / sizeof *v, bad = 0;
    for (int k = 0; k < COUNT; k++) for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) bad += test[k](v[i], v[j]) != good[k](v[i], v[j]);
    printf("%d", bad);
}""".replace("VALUES", VALUES).replace("COUNT", str(len(SUMS)))
TYPES = "typedef unsigned long long u64; typedef long long i64; typedef unsigned u32;\n"


def spoil(text):
    text = re.sub(r"^(\t(?!b|cmp)[a-z].*)$", r"\1\n\tmtxer 13", text, flags=re.M)
    return re.sub(r"^(test\d+:)$", r"\1\n\tli 13,0", text, flags=re.M)


def main():
    fails = 0
    with tempfile.TemporaryDirectory() as d:
        sh = lambda *c: subprocess.run(c, check=True, capture_output=True, text=True, cwd=d).stdout
        code = lambda n: TYPES + "".join(f"u64 {n}{k}(u64 a, u64 b) {{ return {e}; }}\n" for k, e in enumerate(SUMS)) + f"u64 (*const {n}[])(u64, u64) = {{ {', '.join(f'{n}{k}' for k in range(len(SUMS)))} }};\n"
        for name, text in (("test", code("test")), ("good", code("good")), ("main", TYPES + MAIN)):
            with open(f"{d}/{name}.c", "w") as f:
                f.write(text)
        sh(*GCC, "-O0", "-c", "good.c", "main.c")
        for o in ("-Os", "-O2", "-O3"):
            sh(*GCC, o, "-ffixed-cr5", "-fno-crossjumping", "-S", "test.c")
            plain = open(f"{d}/test.s").read()
            new, done, left = carry.safe(plain)
            for what, text, right in (("safe", new, True), ("safe, interrupted", spoil(new), True), ("plain, interrupted", spoil(plain), False)):
                with open(f"{d}/now.s", "w") as f:
                    f.write(text)
                sh(*GCC, "now.s", "good.o", "main.o", "-o", "now")
                bad = int(sh("qemu-ppc", "./now"))
                ok = (bad == 0) == right
                fails += not ok
                print(f"{'ok  ' if ok else 'FAIL'} {o} {what}: {bad} wrong")
            fails += bool(left) or done < 25
            print(f"     {done} carries made safe, {len(left)} left")
    print("all right" if not fails else f"{fails} failures")
    return fails != 0


if __name__ == "__main__":
    sys.exit(main())
