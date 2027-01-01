#!/usr/bin/env python3
"""Makes the 64-bit sums of a program for the Wii U safe from interruptions.

Espresso is a 32-bit processor: it adds 64 bits in two instructions, and the first leaves in a register (XER) whether it
carried. On the console an interruption between the two can lose that, and then a list ends 4 GiB away from its end: see
"crash" in the README. Here the carry goes through a comparison instead, in cr5, which GCC is told to leave alone
(-ffixed-cr5), and not to share the end of two sums (-fno-crossjumping), which would part them. What is done to GCC's assembly:

    addic 8,8,24                  addic 8,8,24
    addze 9,9         ->          cmplwi 5,8,24          carried if the sum is smaller than what was added
                                  bf 20,.Lcarry1
                                  addic 9,9,1            (as addi, but it takes r0 too)
                              .Lcarry1:
"""
import re, sys
LT, GT = 20, 21                                              # bits of cr5
LINE = re.compile(r"^(?:([^\s#][^:\n]*):.*|[ \t]+([a-z][\w.]*)(?:[ \t]+([^\n#]*))?.*)$", re.M)
MAKE = {"addic", "addic.", "addc", "subfc", "subfic", "srawi"}
USE = {"addze", "addme", "adde", "subfe", "subfze", "subfme"}
OTHER = {"sraw", "sraw.", "srawi.", "addc.", "subfc.", "mcrxr", "mtxer"}   # they change it too, and are not expected to be used


def made(op, a):
    """(what to compare, True if before the instruction, None if in its place, the bit, its value when there is a carry), or None"""
    d, x, y = a
    if op in ("addic", "addic."):
        n = int(y, 0)
        return (f"cmplwi 5,{d},{n}", False, LT, 1) if n >= 0 else (f"cmplwi 5,{x},{-n}", True, LT, 0)
    if op == "addc":
        if d != x or d != y:
            return f"cmplw 5,{d},{x if d != x else y}", False, LT, 1
        return f"cmpwi 5,{x},0", True, LT, 1
    if op == "subfc":
        return f"cmplw 5,{y},{x}", True, LT, 0
    if op == "subfic":
        n = int(y, 0)
        if n >= 0:
            return f"cmplwi 5,{x},{n}", True, GT, 0
        # n - x borrows if x is one of the last -n - 1 numbers; the instruction itself becomes -1 - (x - n - 1)
        return f"addic {d},{x},{-n - 1}\n\tcmplwi 5,{d},{-n - 1}\n\tsubfic {d},{d},-1", None, LT, 0


def used(op, a, bit, value, label):
    d = a[0]
    first = {"addze": f"mr {d},{a[1]}" if d != a[1] else "", "addme": f"mr {d},{a[1]}" if d != a[1] else "", "subfze": f"not {d},{a[1]}", "subfme": f"not {d},{a[1]}",
             "adde": f"add {d},{','.join(a[1:])}", "subfe": f"subf {d},{','.join(a[1:])}"}[op]
    up = op in ("addze", "adde", "subfze")                           # + carry; the others: - 1 + carry
    skip = "bf" if (value == 1) == up else "bt"
    return (f"\t{first}\n" if first else "") + f"\t{skip} {bit},{label}\n\taddic {d},{d},{1 if up else -1}\n{label}:"


def safe(text):
    """(the assembly with safe carries, how many, how many were left as they were)"""
    out, at, last, before, done, left = [], 0, None, None, 0, []
    edits = []                                                       # (from, to, text)
    for m in LINE.finditer(text):
        label, op, rest = m.groups()
        if label is not None:
            last = None                                              # somebody may come from elsewhere: that carry is not followed
            continue
        if op in MAKE or op in USE or op in OTHER:
            a = re.split(r"\s*,\s*", (rest or "").strip())
            if op in USE:
                new = None
                if last and last[0] == "srawi":
                    (_, (d, x, n), s), e = last, a[0]
                    if a[1] == d == e and last[2] is before:         # a division by a power of two
                        edits.append((s.start(), m.end(), f"\tcmpwi 5,{x},0\n\tbt 20,.Lcarry{done}n\n\tsrawi {d},{x},{n}\n\tb .Lcarry{done}\n.Lcarry{done}n:\n"
                                      f"\tneg {d},{x}\n\tsrwi {d},{d},{n}\n\tneg {d},{d}\n.Lcarry{done}:"))
                        done += 1; last = None; before = m
                        continue
                elif last:
                    how = last[3]
                    if how:
                        new = used(op, a, how[2], how[3], f".Lcarry{done}")
                        s = last[2]
                        edits.append((s.start(), s.end(), f"\t{how[0]}") if how[1] is None else (s.start(), s.start(), f"\t{how[0]}\n") if how[1] else (s.end(), s.end(), f"\n\t{how[0]}"))
                if new:
                    edits.append((m.start(), m.end(), new))
                    done += 1
                else:
                    left.append(m[0].strip())
                last = None                                          # what this one leaves is not followed either
            elif op == "srawi":
                last = (op, a, m)
            elif op in MAKE and len(a) == 3:
                try:
                    last = (op, a, m, made(op, a))
                except ValueError:                                   # the low half of an address
                    last = None
            else:
                last = None
        elif op in ("bl", "bctrl", "blrl", "bla"):
            last = None
        before = m if not op.startswith(".") else before
    edits.sort(key=lambda e: (e[0], e[1]))
    for a, b, new in edits:
        out += [text[at:a], new]
        at = b
    return "".join(out) + text[at:], done, left


def far(text, said):
    """The same with longer jumps where the assembler said that one does not reach: a conditional one does 32 KiB. None if it said something else."""
    lines = {int(n) for n in re.findall(r":(\d+): Error: operand out of range", said)}
    if not lines or len(re.findall(r": Error: ", said)) != len(re.findall(r": Error: operand out of range", said)):
        return None
    all_, n = text.split("\n"), text.count(".Lfar")
    for k in lines:
        m = re.fullmatch(r"\s*(b[a-z]+[-+]?)\s+((?:[^,]+,)?)(\.L\w+)\s*", all_[k - 1])
        if not m or m[1] in ("b", "bl"):
            return None
        all_[k - 1] = f"\t{m[1]} {m[2]}.Lfar{n}_{k}\n\tb .Lfar{n}_{k}n\n.Lfar{n}_{k}:\n\tb {m[3]}\n.Lfar{n}_{k}n:"
    return "\n".join(all_)


if __name__ == "__main__":
    s, n, rest = safe(open(sys.argv[1]).read())
    open(sys.argv[2], "w", newline="\n").write(s)
    print(n, "carries safe,", len(rest), "left", rest[:5])
