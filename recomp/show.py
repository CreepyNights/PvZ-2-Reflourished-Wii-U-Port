#!/usr/bin/env python3
"""Takes the translated text of some functions out of the folder that recomp.py made, to look at them.

  show.py out/pvz2 sub_1822a54 sub_1822f44        writes them in out/pvz2/show.txt
"""
import glob, re, sys


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    folder, want = sys.argv[1], {re.sub(r"^(sub_|fn_|0x)", "", a.lower()): a for a in sys.argv[2:]}
    found, name = {}, None
    for path in sorted(glob.glob(glob.escape(folder) + "/part*.c*")):
        name = None
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                m = re.match(r"void fn_([0-9a-f]+)\(Ctx \*c\) \{", line)
                if m:
                    name = m[1] if m[1] in want else None
                if name:
                    found.setdefault(name, []).append(line)
                    if line.startswith("}"):
                        name = None
    with open(folder + "/show.txt", "w", encoding="utf-8", newline="\n") as f:
        for k in want:
            f.write("".join(found.get(k, [f"/* {want[k]}: not here */\n"])) + "\n")
    print(f"{len(found)} of {len(want)} functions, {sum(map(len, found.values()))} lines: {folder}/show.txt")


if __name__ == "__main__":
    main()
