#!/usr/bin/env python3
"""Every instruction form on its own, with random registers: QEMU's ARM64 against the recompiled code
on PowerPC. Registers and memory go in and come out through one buffer.
  insn.py [filter]"""
import os, re, struct, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROUNDS, SIZE = 96, 224            # q0-q3, x1-x4, nzcv, 128 bytes of memory at x5

T = []
def add(form, **kw):
    """'op v0.{a}, v1.{a}' over every value of each keyword"""
    out = [form]
    for k, vs in kw.items():
        out = [o.replace("{" + k + "}", v) for o in out for v in vs.split()]
    T.extend(out)

INT, NARROW, BYTES = "16b 8b 8h 4h 4s 2s 2d", "16b 8b 8h 4h 4s 2s", "16b 8b"
FL = "4s 2s 2d"
add("{o} v0.{a}, v1.{a}, v2.{a}", o="add sub cmeq cmhi cmhs cmgt cmge cmtst ushl sshl addp zip1 zip2 uzp1 uzp2 trn1 trn2", a=INT)
add("{o} v0.{a}, v1.{a}, v2.{a}", o="mul mla mls umin umax smin smax umaxp uminp smaxp sminp", a=NARROW)
add("{o} v0.{a}, v1.{a}, v2.{a}", o="and orr eor bic orn bsl bit bif", a=BYTES)
add("{o} v0.{a}, v1.{a}", o="neg abs", a=INT)
add("{o} v0.{a}, v1.{a}", o="mvn cnt rev16 rev32 rev64 mov", a=BYTES)
add("rev32 v0.{a}, v1.{a}", a="8h 4h"); add("rev64 v0.{a}, v1.{a}", a="8h 4h 4s 2s")
add("clz v0.{a}, v1.{a}", a=NARROW)
add("{o} v0.{a}, v1.{a}, #0", o="cmeq cmgt cmge cmlt cmle", a=INT)
add("{s}{o} v0.{a}, v1.{a}, v2.{a}", s="u s", o="hadd rhadd hsub abd aba qadd qsub", a=NARROW)
add("{o} v0.{a}, v1.{a}, v2.{a}", o="sqdmulh sqrdmulh", a="8h 4h 4s 2s"); add("{o} v0.8h, v1.8h, v2.h[2]", o="sqdmulh sqrdmulh")
for a, b in (("16b", 8), ("8b", 8), ("8h", 16), ("4h", 16), ("4s", 32), ("2s", 32), ("2d", 64)):
    for n in (1, b // 2, b - 1):
        add(f"{{o}} v0.{a}, v1.{a}, #{n}", o="shl ushr sshr usra ssra sli sri")
    add(f"{{o}} v0.{a}, v1.{a}, #{b}", o="ushr sshr usra ssra sri")
    add(f"{{o}} v0.{a}, v1.{a}, #{{n}}", o="urshr srshr ursra srsra", n=f"1 {b // 2} {b}")
    add(f"dup v0.{a}, {'x' if b == 64 else 'w'}1")
    s = {8: "b", 16: "h", 32: "s", 64: "d"}[b]
    top = 128 // b - 1
    add(f"dup v0.{a}, v1.{s}[{top}]")
    if a[0] not in "842" or a in ("8h", "4s", "2d"):
        r = "x" if b == 64 else "w"
        T.extend([f"mov v0.{s}[{top}], {r}1", f"mov v0.{s}[0], {r}2", f"mov v0.{s}[{top}], v1.{s}[0]", f"mov {s}0, v1.{s}[{top}]",
                  f"umov {r}1, v1.{s}[{top}]", f"umov {r}1, v1.{s}[0]"])
        if b < 64:
            T.append(f"smov x1, v1.{s}[{top}]")
        if b < 32:
            T.append(f"smov w1, v1.{s}[1]")
add("{o} v0.2d, v1.2d, v2.2d", o="uqadd sqadd uqsub sqsub"); add("{o} {r}0, {r}1, {r}2", o="uqadd sqadd uqsub sqsub", r="b h s d"); add("{o} {r}0, {r}1, {r}2", o="sqdmulh sqrdmulh", r="h s")
add("{o} v0.4s, v1.4s, v2.4s; uqadd v0.4s, v0.4s, v0.4s", o="uqadd sqsub"); add("{o} {n}", o="sqxtn uqxtn sqxtun", n="b0,h1 h0,s1 s0,d1")
add("{o} {n}", o="uqshrn uqrshrn sqshrn sqrshrn sqshrun sqrshrun", n="b0,h1,#3 h0,s1,#16 s0,d1,#1 s0,d1,#20 v0.2s,v1.2d,#1 v0.2s,v1.2d,#32")
add("{o} d0, d1, #{n}", o="urshr srshr ursra srsra sli sri", n="1 33 63"); add("{o} s0, v1.4s", o="fmaxv fminv fmaxnmv fminnmv"); T.append("yield")
add("{o} v0.{a}, v1.{a}, v2.{a}", o="srshl urshl sqshl uqshl sqrshl uqrshl", a=INT); add("{o} d0, d1, d2", o="srshl urshl"); add("{o} {r}0, {r}1, {r}2", o="sqshl uqshl sqrshl uqrshl", r="b h s d")
add("{o} {r}, #{n}", o="sqshl uqshl sqshlu", r="v0.16b,v1.16b v0.4h,v1.4h v0.4s,v1.4s v0.2d,v1.2d b0,b1 d0,d1", n="0 1 7"); add("{o} v0.{a}, v1.{a}", o="sqabs sqneg suqadd usqadd", a=INT)
add("{o} {r}0, {r}1", o="sqabs sqneg suqadd usqadd", r="b h s d"); add("cls v0.{a}, v1.{a}", a=NARROW); add("rbit v0.{a}, v1.{a}", a=BYTES); add("pmul v0.{a}, v1.{a}, v2.{a}", a=BYTES)
add("{o} {r}", o="sqdmull sqdmlal sqdmlsl", r="v0.4s,v1.4h,v2.4h v0.2d,v1.2s,v2.2s v0.4s,v1.4h,v2.h[3] v0.2d,v1.2s,v2.s[3] s0,h1,h2 d0,s1,s2 s0,h1,v2.h[1] d0,s1,v2.s[1]")
add("{o}2 {r}", o="sqdmull sqdmlal sqdmlsl", r="v0.4s,v1.8h,v2.8h v0.2d,v1.4s,v2.4s v0.4s,v1.8h,v2.h[3]"); T.extend(["pmull v0.8h, v1.8b, v2.8b", "pmull2 v0.8h, v1.16b, v2.16b"])
add("tbx v0.{a}, {{v}}, v3.{a}", a=BYTES, v="v1.16b v1.16b-v2.16b v0.16b-v2.16b"); T.extend(["sev; wfe", "mrs x1, fpcr; msr fpcr, x1", "mrs x1, dczid_el0; mov x1, #0"])
add("{o} v0.{a}, v1.{a}, v2.{a}", o="facge facgt fmulx frecps frsqrts", a=FL); add("{o} {r}0, {r}1, {r}2", o="facge facgt fmulx frecps frsqrts", r="s d"); add("fmulx {r}", r="v0.4s,v1.4s,v2.s[3] s0,s1,v2.s[1]")
add("{o} v0.{a}, v1.{a}", o="frecpe frsqrte", a=FL); add("{o} {r}0, {r}1", o="frecpe frsqrte fcvtns fcvtnu fcvtas fcvtau fcvtps fcvtpu fcvtms fcvtmu", r="s d"); add("{o} v0.{a}, v1.{a}", o="urecpe ursqrte", a="4s 2s")
add("fmul v1.4s, v1.4s, v0.s[0]; {o}", o="frecpe,v0.4s,v1.4s frsqrte,v0.4s,v1.4s"); T[-2:] = ["ushr v1.4s, v1.4s, #9; frecpe v0.4s, v1.4s", "ushr v1.4s, v1.4s, #10; frsqrte v0.4s, v1.4s", "ushr v1.2d, v1.2d, #12; frecpe v0.2d, v1.2d", "ushr v1.2d, v1.2d, #13; frsqrte v0.2d, v1.2d", "fccmpe s0, s1, #3, ne; cset w1, hi"]
add("{o} d0, d1, d2", o="add sub cmeq cmhi cmgt cmge cmhs ushl sshl"); add("{o} d0, d1, #7", o="shl ushr sshr usra ssra")
add("cm{o} d0, d1, #0", o="eq gt ge lt le"); add("addp d0, v1.2d")
add("ext v0.16b, v1.16b, v2.16b, #{n}", n="1 4 8 15"); add("ext v0.8b, v1.8b, v2.8b, #{n}", n="1 4 7")
T.extend("""movi v0.16b, #0x5a|movi v0.8b, #0xff|movi v0.8h, #0x12, lsl #8|movi v0.4s, #0x7f|movi v0.4s, #0x43, lsl #24|movi v0.2s, #0x42, lsl #24
movi v0.4s, #0x12, msl #8|movi v0.2d, #0|movi v0.2d, #0xff00ff0000ffff00|movi d0, #0|movi d0, #0xffffffff00000000|mvni v0.4s, #0x80, lsl #24|mvni v0.8h, #0x7f
mvni v0.2s, #1, msl #16|orr v0.4s, #0x80, lsl #24|orr v0.8h, #3|bic v0.4s, #0x80, lsl #24|bic v0.4h, #0xf0, lsl #8|fmov v0.4s, #1.0|fmov v0.2d, #-0.5|fmov v0.2s, #2.5
tbl v0.16b, {v1.16b}, v2.16b|tbl v0.8b, {v1.16b}, v2.8b|tbl v0.16b, {v1.16b, v2.16b}, v3.16b
fmov s0, w1|fmov d0, x1|fmov w1, s1|fmov x1, d1|fmov s0, #1.5|fmov d0, #-3.0|fmov s0, s1|fmov d0, d1""".replace("\n", "|").split("|"))
for w, n, n2 in (("8h", "8b", "16b"), ("4s", "4h", "8h"), ("2d", "2s", "4s")):
    b = {"8h": 8, "4s": 16, "2d": 32}[w]
    add(f"{{o}} v0.{w}, v1.{n}, v2.{n}", o="uaddl saddl usubl ssubl umull smull umlal smlal umlsl smlsl uabdl sabdl uabal sabal")
    add(f"{{o}}2 v0.{w}, v1.{n2}, v2.{n2}", o="uaddl saddl usubl ssubl umull smull umlal smlal umlsl smlsl uabdl")
    add(f"{{o}} v0.{w}, v1.{w}, v2.{n}", o="uaddw saddw usubw ssubw"); add(f"{{o}}2 v0.{w}, v1.{w}, v2.{n2}", o="uaddw saddw usubw")
    for s in (0, 1, b - 1):
        T.extend([f"ushll v0.{w}, v1.{n}, #{s}", f"sshll v0.{w}, v1.{n}, #{s}", f"ushll2 v0.{w}, v1.{n2}, #{s}", f"sshll2 v0.{w}, v1.{n2}, #{s}"])
    add(f"{{o}} v0.{n}, v1.{w}", o="xtn sqxtn uqxtn sqxtun"); add(f"{{o}}2 v0.{n2}, v1.{w}", o="xtn sqxtn uqxtn sqxtun")
    T.extend([f"shrn v0.{n}, v1.{w}, #{b // 2}", f"shrn2 v0.{n2}, v1.{w}, #{b}"])
    add(f"{{o}} v0.{n}, v1.{w}, v2.{w}", o="addhn subhn raddhn rsubhn"); add(f"{{o}}2 v0.{n2}, v1.{w}, v2.{w}", o="addhn raddhn")
    add(f"{{o}} v0.{n}, v1.{w}, #{{s}}", o="rshrn uqshrn uqrshrn sqshrn sqrshrn sqshrun sqrshrun" if b < 32 else "rshrn", s=f"1 {b // 2} {b}")
    add(f"rshrn2 v0.{n2}, v1.{w}, #{b // 2}")
    T.extend([f"uaddlp v0.{w}, v1.{n2}", f"saddlp v0.{w}, v1.{n2}", f"uadalp v0.{w}, v1.{n2}", f"sadalp v0.{w}, v1.{n2}"])
for a, s, l in (("16b", "b", "h"), ("8b", "b", "h"), ("8h", "h", "s"), ("4h", "h", "s"), ("4s", "s", "d")):
    add(f"{{o}} {s}0, v1.{a}", o="addv umaxv uminv smaxv sminv"); add(f"{{o}} {l}0, v1.{a}", o="uaddlv saddlv")
add("{o} v0.{a}, v1.{a}, v2.{a}", o="fadd fsub fmul fdiv fmla fmls fmin fmax fminnm fmaxnm faddp fmaxp fminp fmaxnmp fminnmp fcmeq fcmgt fcmge fabd", a=FL)
add("{o} v0.{a}, v1.{a}", o="fneg fabs fsqrt frintm frintp frintz frinta frintn frintx frinti scvtf ucvtf fcvtzs fcvtzu fcvtms fcvtmu fcvtps fcvtpu fcvtas fcvtau fcvtns fcvtnu", a=FL)
add("fcm{o} v0.{a}, v1.{a}, #0.0", o="eq gt ge lt le", a=FL)
add("{o} v0.4s, v1.4s, v2.s[{n}]", o="fmul fmla fmls mul mla mls", n="0 3"); add("{o} v0.2s, v1.2s, v2.s[1]", o="fmul fmla fmls mul")
add("{o} v0.2d, v1.2d, v2.d[1]", o="fmul fmla fmls"); add("{o} v0.8h, v1.8h, v2.h[5]", o="mul mla")
add("{o} s0, s1, v2.s[2]", o="fmul fmla fmls"); add("{o} v0.4s, v1.4h, v2.h[3]", o="smull umull smlal umlal"); add("{o}2 v0.4s, v1.8h, v2.h[3]", o="smull umull")
T.extend(["fcvtl v0.2d, v1.2s", "fcvtl2 v0.2d, v1.4s", "fcvtn v0.2s, v1.2d", "fcvtn2 v0.4s, v1.2d", "faddp s0, v1.2s", "faddp d0, v1.2d", "fmaxnmp s0, v1.2s",
          "scvtf v0.4s, v1.4s, #8", "fcvtzs v0.4s, v1.4s, #8", "scvtf s0, s1", "ucvtf d0, d1", "scvtf d0, d1, #16", "fcvtzs s0, s1", "fcvtzu d0, d1"])
for f in "sd":
    add(f"{{o}} {f}0, {f}1, {f}2", o="fadd fsub fmul fdiv fnmul fmin fmax fminnm fmaxnm fabd fcmeq fcmgt fcmge")
    add(f"{{o}} {f}0, {f}1", o="fneg fabs fsqrt frintm frintp frintz frinta frintn frintx frinti")
    add(f"{{o}} {f}0, {f}1, {f}2, {f}3", o="fmadd fmsub fnmadd fnmsub")
    for r in "wx":
        add(f"{{o}} {r}1, {f}1", o="fcvtzs fcvtzu fcvtms fcvtmu fcvtps fcvtpu fcvtas fcvtau fcvtns fcvtnu")
        add(f"{{o}} {f}0, {r}1", o="scvtf ucvtf"); T.extend([f"scvtf {f}0, {r}1, #7", f"fcvtzs {r}1, {f}1, #7"])
    for c in "eq ne mi pl vs vc hi ls ge lt gt le hs lo".split():
        T.extend([f"fcmp {f}1, {f}2; cset w1, {c}", f"cmp x1, x2; fccmp {f}1, {f}2, #5, {c}; cset w1, {c}"])
    T.append(f"fcmp {f}1, #0.0; fcsel {f}0, {f}2, {f}3, gt")
T.extend(["fcvt d0, s1", "fcvt h0, s1", "fcvt d0, h1", "fcvtl v0.4s, v1.4h", "fcvtl2 v0.4s, v1.8h", "fcvtn v0.4h, v1.4s", "fcvtn2 v0.8h, v1.4s", "fcvt s0, h1", "fcvt h0, s1; mov x1, v0.d[0]; mov x2, v0.d[1]", "fcvt h2, s1; fcvt s0, h2", "fcvt s0, d1", "fcvt s0, d1; fmov x1, d0", "fmov s0, w1; mov x2, v0.d[1]"])
# loads and stores; x5 points at 128 bytes, x6 is a small index
T.extend("""adds x1, x1, x2; adcs x3, x3, x4; adc x1, x1, xzr|adcs w1, w2, w3; cset w2, vs|sbcs x1, x2, x3; cset w2, hi|subs w1, w1, w2; sbcs w3, w3, w4; cset w2, lt|ngcs x1, x2; cset w2, mi|fmov v0.d[1], x1|rev32 x1, x2|mrs x1, fpcr|mov x7, x30; mov x30, v1.d[1]; mov x1, x30; mov x30, x7|mov x7, x29; mov x29, v1.d[1]; mov x1, x29; mov x29, x7|mov x7, x30; mov x30, x1; mov v0.d[1], x30; mov x30, x7|fmov x1, v1.d[1]
ldr q0, [x5, #16]|str q1, [x5, #32]|ldur q0, [x5, #3]|stur q1, [x5, #7]|ldp q0, q1, [x5, #32]|stp q1, q2, [x5, #16]|ldr q0, [x5], #16; sub x1, x5, x0
str q1, [x5, #16]!; sub x1, x5, x0|ldr b0, [x5, #5]|ldr h0, [x5, #6]|str b1, [x5, #5]|str h1, [x5, #6]|ldr s0, [x5, #4]|ldr d0, [x5, x6, lsl #3]|ldr q0, [x5, x6, lsl #4]
ldp d0, d1, [x5], #16; sub x1, x5, x0|stp s1, s2, [x5, #8]|ldnp q0, q1, [x5]|stnp x1, x2, [x5]|ldp s0, s1, [x5, #4]|ldr s0, [x5, w6, uxtw #2]
ld1 {v0.16b}, [x5]|ld1 {v0.4s, v1.4s}, [x5]|ld1 {v0.8h, v1.8h, v2.8h}, [x5], #48; sub x1, x5, x0|ld1 {v0.2s}, [x5]|st1 {v1.8h}, [x5]|st1 {v0.2d, v1.2d, v2.2d, v3.2d}, [x5]|st1 {v1.8b}, [x5], #8; sub x1, x5, x0
ld2 {v0.4s, v1.4s}, [x5]|ld2 {v0.8b, v1.8b}, [x5]|st2 {v1.8h, v2.8h}, [x5]|ld3 {v0.16b, v1.16b, v2.16b}, [x5]|st3 {v0.4h, v1.4h, v2.4h}, [x5]|ld4 {v0.4s, v1.4s, v2.4s, v3.4s}, [x5]|st4 {v0.16b, v1.16b, v2.16b, v3.16b}, [x5]
ld1 {v0.s}[2], [x5]|ld1 {v0.b}[13], [x5]|ld1 {v0.d}[1], [x5], #8; sub x1, x5, x0|st1 {v1.s}[3], [x5]|st1 {v1.h}[5], [x5]|ld1r {v0.4s}, [x5]|ld1r {v0.8b}, [x5]|ld1r {v0.2d}, [x5]|ld2 {v0.s, v1.s}[1], [x5]|ld1 {v0.4s}, [x5], x6; sub x1, x5, x0
ldxr w1, [x5]; add w3, w1, #1; stxr w2, w3, [x5]|ldaxr x1, [x5]; add x3, x1, #1; stlxr w2, x3, [x5]|ldaxrb w1, [x5]; add w3, w1, #1; stlxrb w2, w3, [x5]|ldxrh w1, [x5]; mvn w3, w1; stxrh w2, w3, [x5]
add x5, x5, #3; ldaxrb w1, [x5]; mvn w3, w1; stlxrb w2, w3, [x5]|add x5, x5, #6; ldaxrh w1, [x5]; mvn w3, w1; stlxrh w2, w3, [x5]|ldxr w1, [x5]; clrex; stxr w2, w3, [x5]
ldar w1, [x5]|ldar x1, [x5]|ldarb w1, [x5]|ldarh w1, [x5]|stlr w1, [x5]|stlr x1, [x5]|stlrb w1, [x5]|stlrh w1, [x5]|dmb ish|msr fpsr, x1|ldaddal w2, w1, [x5]|ldadd x2, x1, [x5]|ldaddlb w2, w1, [x5]|ldaddah w2, w1, [x5]|ldclral w2, w1, [x5]|ldclr x2, x1, [x5]|ldclrlb w2, w1, [x5]|ldclrah w2, w1, [x5]|ldeoral w2, w1, [x5]|ldeor x2, x1, [x5]|ldeorlb w2, w1, [x5]|ldeorah w2, w1, [x5]|ldsetal w2, w1, [x5]|ldset x2, x1, [x5]|ldsetlb w2, w1, [x5]|ldsetah w2, w1, [x5]|swpal w2, w1, [x5]|swp x2, x1, [x5]|swplb w2, w1, [x5]|swpah w2, w1, [x5]|ldaddal w1, w1, [x5]|stadd w2, [x5]|stclr x2, [x5]|casal w1, w2, [x5]|cas x1, x2, [x5]|ldr w1, [x5]; casal w1, w2, [x5]|ldr x1, [x5]; casa x1, x2, [x5]|ldrb w1, [x5]; casalb w1, w2, [x5]|ldrh w1, [x5]; caslh w1, w2, [x5]
adds x1, x1, x2; adc x3, x3, x4|subs x1, x1, x2; sbc x3, x3, x4|cmp w1, w2; adc w3, w3, w4|cmp x1, x2; ngc x3, x4
umnegl x1, w1, w2|smnegl x1, w1, w2|extr x1, x2, x3, #17|ror w1, w2, #5|rbit x1, x2|rev16 w1, w2|bfi x1, x2, #7, #13|bfxil w1, w2, #7, #13|sbfiz x1, x2, #7, #13|ubfx w1, w2, #7, #13|ccmn w1, #3, #9, ge
smulh x1, x2, x3|umulh x1, x2, x3|sdiv w1, w2, w3|udiv x1, x2, x3|msub x1, x2, x3, x4|add x1, x2, w3, sxtb #2|sub x1, x2, x3, lsr #9|csneg x1, x2, x3, lt|cls w1, w2""".replace("\n", "|").split("|"))

FP = re.compile(r"\bf(add|sub|mul|div|ml|mi|ma|ms|cvt|sq|n|r|ab|ma|cs|mov)")


def main():
    pick = [t for t in dict.fromkeys(T) if len(sys.argv) < 2 or sys.argv[1] in t]
    if "INSN_PART" in os.environ:
        k, parts = map(int, os.environ["INSN_PART"].split("/"))
        pick = pick[k::parts]
    elif len(pick) >= 100:                                           # every processor takes some
        parts = min(os.cpu_count(), 8)
        runs = [subprocess.Popen([sys.executable, *sys.argv], env=dict(os.environ, INSN_PART=f"{k}/{parts}")) for k in range(parts)]
        return max([r.wait() for r in runs])
    with tempfile.TemporaryDirectory() as d:
        p = lambda n: os.path.join(d, n)
        sh = lambda *c, **k: subprocess.run(c, capture_output=True, timeout=100, **k)
        asm = [".arch armv8.1-a", ".text"]
        for k, t in enumerate(pick):
            asm += [f".globl t{k}", f".type t{k},%function", f"t{k}:", "ldp q0, q1, [x0]", "ldp q2, q3, [x0, #32]", "ldp x1, x2, [x0, #64]",
                    "ldp x3, x4, [x0, #80]", "add x5, x0, #96", "mov x6, #2", "cmp x1, x3", *t.split("; "),
                    "stp q0, q1, [x0]", "stp q2, q3, [x0, #32]", "stp x1, x2, [x0, #64]", "stp x3, x4, [x0, #80]", "ret", f".size t{k}, .-t{k}"]
        open(p("t.s"), "w").write("\n".join(asm) + "\n")
        r = sh("clang", "--target=aarch64-linux-android21", "-nostdlib", "-shared", "-fuse-ld=lld", p("t.s"), "-o", p("t.so"))
        if r.returncode:
            sys.exit(r.stderr.decode()[:2000])
        # which forms does the translator refuse?
        r = sh(sys.executable, f"{ROOT}/recomp/recomp.py", "translate", "--strict", p("t.so"), "-o", p("t.c"))
        refused = dict(re.findall(r"^  stub t(\d+): (.*)$", r.stderr.decode(), re.M))
        for k in refused:
            print(f"not translated: {pick[int(k)]}")
        if refused:
            keep = [x for k, x in enumerate(pick) if str(k) not in refused]
            if not keep:
                return 1
            text = "\n".join(asm)
            blocks = re.split(r"(?=^\.globl )", text, flags=re.M)
            open(p("t.s"), "w").write(blocks[0] + "".join(b for k, b in enumerate(blocks[1:]) if str(k) not in refused) + "\n")
            sh("clang", "--target=aarch64-linux-android21", "-nostdlib", "-shared", "-fuse-ld=lld", p("t.s"), "-o", p("t.so"))
            r = sh(sys.executable, f"{ROOT}/recomp/recomp.py", "translate", "--strict", p("t.so"), "-o", p("t.c"))
            ids = [k for k in range(len(pick)) if str(k) not in refused]
        else:
            ids = list(range(len(pick)))
        if r.returncode:
            sys.exit(r.stderr.decode()[:2000])
        common = """
static uint32_t rs = 12345;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static void put32(uint8_t *b, uint32_t v) { for (int i = 0; i < 4; i++) b[i] = (uint8_t)(v >> 8 * i); }
static void fill(uint8_t *b, int round) {
    static const uint32_t odd[] = { 0, 1, 0xffffffff, 0x80000000, 0x7fffffff, 0x7f7f7f7f, 0x80808080, 0x00ff00ff, 0x3f800000, 0xbfc00000, 0x7f800000, 0x4f000000, 0x80000001 };
    for (int i = 0; i < SIZE; i += 4) put32(b + i, rnd());
    if (round % 4 == 1) for (int i = 0; i < 64; i += 4) put32(b + i, (rnd() & 0x807fffff) | (120 + rnd() % 24) << 23);
    if (round % 4 == 2) for (int i = 0; i < 64; i += 8) { put32(b + i, rnd() & 0xfff00000); put32(b + i + 4, (rnd() & 0x800fffff) | (1015 + rnd() % 24) << 20); }
    if (round % 4 == 3) for (int i = 0; i < 96; i += 4) put32(b + i, odd[rnd() % (sizeof odd / 4)]);
}
"""
        externs = "".join(f"void t{k}(void*);" for k in ids)
        open(p("arm.c"), "w").write(f"#include <stdint.h>\n#define SIZE {SIZE}\n{externs}\nstatic void (*const f[])(void*) = {{{','.join(f't{k}' for k in ids)}}};" + common + f"""
static uint8_t b[SIZE] __attribute__((aligned(16)));
static long sys(long n, long a, long c, long e) {{ register long x8 __asm__("x8") = n, x0 __asm__("x0") = a, x1 __asm__("x1") = c, x2 __asm__("x2") = e;
  __asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory"); return x0; }}
void *memset(void *d, int v, unsigned long n) {{ volatile char *p = d; while (n--) *p++ = (char)v; return d; }}
void _start(void) {{ for (unsigned k = 0; k < {len(ids)}; k++) for (int r = 0; r < {ROUNDS}; r++) {{ fill(b, r); f[k](b); sys(64, 1, (long)b, SIZE); }} sys(94, 0, 0, 0); }}""")
        open(p("ppc.c"), "w").write(f'#include "guest.h"\n#include <stdio.h>\n#define SIZE {SIZE}\n' + common + f"""
int main(void) {{ if (!guest_load()) return 2; uint32_t m = guest_alloc(SIZE); uint8_t *b = PTR(uint8_t, m);
  static const char *const n[] = {{{','.join(f'"t{k}"' for k in ids)}}};
  for (unsigned k = 0; k < {len(ids)}; k++) for (int r = 0; r < {ROUNDS}; r++) {{ uint64_t a = m; fill(b, r); guest_run(n[k], 1, &a); fwrite(b, 1, SIZE, stdout); }} return 0; }}""")
        for c in (["clang", "--target=aarch64-linux-gnu", "-ffreestanding", "-O1", "-static", "-nostdlib", "-fuse-ld=lld", p("arm.c"), p("t.s"), "-o", p("arm")],
                  ["powerpc-linux-gnu-gcc", "-std=gnu11", "-O2", "-w", "-ffp-contract=off", f"-I{ROOT}/runtime", "-static", p("t.c"), p("ppc.c"),
                   *[f"{ROOT}/runtime/{n}.c" for n in ("guest", "imports", "libc_text", "libc_file", "libc_sys", "libz", "threads")], "-DNO_ZLIB", "-o", p("ppc"), "-lm"]):
            r = sh(*c)
            if r.returncode:
                sys.exit(r.stderr.decode()[:3000])
        x, y = sh("qemu-aarch64", p("arm")), sh("qemu-ppc", p("ppc"))
        want, got = x.stdout, y.stdout
        if len(want) != len(got) or len(want) != len(ids) * ROUNDS * SIZE:
            sys.exit(f"runs ended early: {len(want)} {len(got)} {x.stderr[-200:]} {y.stderr[-200:]}")
        bad = 0
        for j, k in enumerate(ids):
            for r in range(ROUNDS):
                at = (j * ROUNDS + r) * SIZE
                w, g = want[at:at + SIZE], got[at:at + SIZE]
                if w != g and not (FP.search(pick[k]) and same_but_nan(w, g)):
                    q = next(n for n in range(SIZE) if w[n] != g[n]) & ~15
                    print(f"DIFFERENT: {pick[k]}  round {r} offset {q}: want {w[q:q + 16].hex()} got {g[q:q + 16].hex()}")
                    bad += 1
                    break
        print(f"{len(ids) - bad} ok, {bad} different, {len(refused)} not translated, of {len(pick)} forms x {ROUNDS} inputs")
        return bad > 0


def same_but_nan(w, g):
    """The two CPUs choose different NaNs; everything else must match bit for bit."""
    for f, n in (("f", 4), ("d", 8)):
        if all(w[a:a + n] == g[a:a + n] or all(v != v for v in struct.unpack(f"<{f}{f}", w[a:a + n] + g[a:a + n])) for a in range(0, SIZE, n)):
            return True
    return False


sys.exit(main())
