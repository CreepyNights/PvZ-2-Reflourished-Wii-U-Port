#!/usr/bin/env python3
"""Code that no table describes, as old compilers without unwind tables and obfuscators leave it: where the
functions start, where their switches lead and which registers their pieces share has to be found out.
The same library runs on QEMU's ARM64 and, translated, on QEMU's PowerPC."""
import os, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KEY = 0x5a17c3d9

FUNCS = {
    # a switch in a loop: the table's address is worked out once, before it, and the base is an adr
    "hoisted": """
 stp x29, x30, [sp, #-32]!
 mov x29, sp
 stp x19, x20, [sp, #16]
 adrp x19, 9f
 add x19, x19, :lo12:9f
 mov w20, w0
 mov w0, #7
1: and w3, w20, #7
 cmp w3, #5
 b.hi 6f
 ldrh w4, [x19, w3, uxtw #1]
 adr x5, 2f
 add x4, x5, w4, sxth #2
 br x4
2: add w0, w0, #3
 b 6f
3: lsl w0, w0, #1
 b 6f
4: eor w0, w0, w20
 b 6f
5: sub w0, w0, #11
6: lsr w20, w20, #3
 cbnz w20, 1b
 ldp x19, x20, [sp, #16]
 ldp x29, x30, [sp], #32
 ret
 .section .rodata
 .balign 8
9: .hword (2b-2b)/4, (3b-2b)/4, (4b-2b)/4, (5b-2b)/4, (3b-2b)/4, (2b-2b)/4
 .text""",
    # the same with the address kept in the stack, and calls between
    "spilled": """
 stp x29, x30, [sp, #-64]!
 mov x29, sp
 stp x19, x20, [sp, #16]
 adrp x1, 9f
 add x1, x1, :lo12:9f
 str x1, [sp, #40]
 mov w20, w0
 mov w19, #1
1: and w3, w20, #3
 ldr x1, [sp, #40]
 ldrb w4, [x1, w3, uxtw]
 adr x5, 2f
 add x4, x5, w4, sxtb #2
 br x4
 .balign 16
2: mov w0, w19
 bl 8f
 add w19, w0, #5
 b 6f
3: add w19, w19, w20
 b 6f
4: mvn w0, w19
 bl 8f
 mov w19, w0
 b 6f
5: ror w19, w19, #7
6: lsr w20, w20, #2
 cbnz w20, 1b
 mov w0, w19
 ldp x19, x20, [sp, #16]
 ldp x29, x30, [sp], #64
 ret
8: mov w1, #31
 mul w0, w0, w1
 mov w1, #0
 mov x5, #0
 ret
 .section .rodata
9: .byte (2b-2b)/4, (3b-2b)/4, (4b-2b)/4, (5b-2b)/4
 .text""",
    # half of the function is somewhere else, after other functions, and it uses the registers and the frame of the first
    "split": """
 stp x29, x30, [sp, #-32]!
 mov x29, sp
 str x19, [sp, #16]
 mov w19, w0
 mov w9, #1000
 mul w9, w9, w0
 cmp w0, #64
 b.hi 7f
 add w0, w19, #1
 ldr x19, [sp, #16]
 ldp x29, x30, [sp], #32
 ret
 .section .text.unlikely, "ax"
 .balign 16
 mov w0, #1
 ret
7: add w0, w9, w19
 bl 8f
 add w0, w0, w19
 ldr x19, [sp, #16]
 ldp x29, x30, [sp], #32
 ret
8: eor w0, w0, w0, lsr #5
 ret
 .text""",
    # a switch whose last cases are beyond the next function
    "scattered": """
 cmp w0, #6
 b.hi 5f
 adrp x1, 9f
 add x1, x1, :lo12:9f
 ldrsw x2, [x1, w0, uxtw #2]
 add x1, x1, x2
 br x1
2: mov w0, #20
 ret
3: mov w0, #30
 ret
5: and w0, w0, #15
 ret
 .section .text.unlikely, "ax"
 mov w0, #2
 ret
4: add w0, w0, #400
 ret
6: mov w0, #600
 ret
 .section .rodata
 .balign 4
9: .word 2b-9b, 3b-9b, 4b-9b, 2b-9b, 6b-9b, 5b-9b, 4b-9b
 .text""",
    # a fragment shared by several functions: bl with whatever registers are at hand, in and out
    "outlined": """
 str x30, [sp, #-16]!
 mov w9, w0
 mov w10, #17
 mov w18, #3
 bl 8f
 mov w14, w12
 add w9, w9, #1
 bl 8f
 add w0, w12, w14
 ldr x30, [sp], #16
 ret
8: mul w11, w9, w10
 add w12, w11, w18
 ret""",
    # constants right after the code
    "constants": """
 adr x1, 7f
 nop
 ldr q0, [x1]
 ldr s1, 8f
 dup v2.4s, w0
 add v0.4s, v0.4s, v2.4s
 addv s0, v0.4s
 fmov w0, s0
 fmov w1, s1
 eor w0, w0, w1
 ret
 .balign 16
7: .word 0xa9bf7bfd, 0x910003fd, 0xd65f03c0, 5
8: .word 0x3f800123""",
    # jumps and calls through pointers that are only right once a number is added
    "disguised": f"""
 cmp w0, #100
 cset w8, hi
 adrp x9, 9f
 add x9, x9, :lo12:9f
 mov w10, #{KEY & 0xffff}
 movk w10, #{KEY >> 16}, lsl #16
 ldr x8, [x9, w8, uxtw #3]
 add x8, x8, x10
 br x8
1: add w0, w0, #9
 adrp x8, 9f + 16
 ldr x8, [x8, :lo12:9f + 16]
 mov w9, #-{KEY & 0xffff}
 mov w1, #5
 add x8, x8, w9, sxtw
 br x8
2: adrp x8, 8f
 ldr x8, [x8, :lo12:8f]
 mov x9, #{KEY & 0xffff}
 movk x9, #{KEY >> 16}, lsl #16
 ldr x8, [x8, #24]
 mov x3, x8
 mov w1, #6
 add x3, x3, x9
 br x3
 .section .data.rel.ro, "aw"
 .balign 8
8: .quad 9f
9: .quad 1b - {KEY}, 2b - {KEY}, hid1 + {KEY & 0xffff}, hid2 - {KEY}
 .text
 .balign 16
hid2: sub w0, w0, w1
 ret
 .balign 16
hid1: lsl w0, w0, w1
 ret""",
}


def main():
    names = list(FUNCS)
    text = [".text", ".globl run", ".type run, %function", "run: adrp x9, table", " add x9, x9, :lo12:table", " ldr x9, [x9, w0, uxtw #3]", " mov w0, w1", " br x9", " .size run, .-run"]
    for n in names:                                                  # no type, no size, no name outside
        text += [" .balign 16", f"{n}:{FUNCS[n]}"]
    text += [' .section .data.rel.ro, "aw"', " .balign 8", "table: .quad " + ", ".join(names), ""]
    calls = "  for (unsigned k = 0; k < %d; k++) for (unsigned x = 0; x < 400; x++) put(k, x < 300 ? x : x * 2654435761u, run(k, x < 300 ? x : x * 2654435761u));" % len(names)
    with tempfile.TemporaryDirectory() as d:
        p = lambda n: os.path.join(d, n)

        def sh(*c):
            r = subprocess.run(c, capture_output=True, timeout=100)
            if r.returncode:
                sys.exit(f"{' '.join(c)[:200]}\n{(r.stdout + r.stderr).decode()[-3000:]}")
            return r.stdout.decode()
        open(p("t.s"), "w").write("\n".join(text))
        open(p("arm.c"), "w").write("""unsigned run(unsigned, unsigned);
static long sys(long n, long a, long c, long e) { register long x8 __asm__("x8") = n, x0 __asm__("x0") = a, x1 __asm__("x1") = c, x2 __asm__("x2") = e;
  __asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory"); return x0; }
static void put(unsigned k, unsigned x, unsigned y) { char b[28]; unsigned v[3] = { k, x, y }; int n = 0;
  for (int i = 0; i < 3; i++) { for (int s = 28; s >= 0; s -= 4) b[n++] = "0123456789abcdef"[v[i] >> s & 15]; b[n++] = i < 2 ? ' ' : '\\n'; } sys(64, 1, (long)b, n); }
void _start(void) {\n""" + calls + "\n  sys(94, 0, 0, 0); }\n")
        open(p("ppc.c"), "w").write("""#include "guest.h"
#include <stdio.h>
static unsigned run(unsigned k, unsigned x) { uint64_t a[2] = { k, x }; return (unsigned)guest_run("run", 2, a); }
static void put(unsigned k, unsigned x, unsigned y) { printf("%08x %08x %08x\\n", k, x, y); fflush(stdout); }
int main(void) { if (!guest_load()) return 2;\n""" + calls + "\n  return 0; }\n")
        sh("clang", "--target=aarch64-linux-android21", "-nostdlib", "-shared", "-fuse-ld=lld", p("t.s"), "-o", p("full.so"))
        sh("llvm-strip", "--strip-all", p("full.so"), "-o", p("t.so"))
        sh("clang", "--target=aarch64-linux-gnu", "-ffreestanding", "-O1", "-static", "-nostdlib", "-fuse-ld=lld", p("arm.c"), p("t.s"), "-o", p("arm"))
        said = sh(sys.executable, f"{ROOT}/recomp/recomp.py", "translate", p("t.so"), "-o", p("t.c"))
        sh("powerpc-linux-gnu-gcc", "-std=gnu11", "-O1", "-w", "-ffp-contract=off", f"-I{ROOT}/runtime", "-static", p("t.c"), p("ppc.c"),
           *[f"{ROOT}/runtime/{n}.c" for n in ("guest", "imports", "libc_text", "libc_file", "libc_sys", "libz", "threads")], "-DNO_ZLIB", "-o", p("ppc"), "-lm")
        want = sh("qemu-aarch64", p("arm")).split("\n")
        r = subprocess.run(["qemu-ppc", p("ppc")], capture_output=True, timeout=100)
        got = r.stdout.decode().split("\n")
    bad = 0
    for k, n in enumerate(names):
        w, g = ([x for x in y if x.startswith(f"{k:08x} ")] for y in (want, got))
        wrong = next((x for x in zip(w, g + ["nothing: it stopped"] * len(w)) if x[0] != x[1]), None)
        print(f"{n}: " + (f"ok, {len(w)} values" if not wrong else f"DIFFERENT: want {wrong[0]}, got {wrong[1]}"))
        bad += bool(wrong)
    if bad or "0 functions with an unrecognised jump" not in said:
        print(said + r.stderr.decode()[-1500:])
        return 1
    return 0


sys.exit(main())
