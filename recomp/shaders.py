#!/usr/bin/env python3
"""What the game draws with, taken from its own files: the text of its shaders and its kinds of texture.

  shaders.py juego.apk H:/pvz2           the APK, and the .obb or a folder that has it somewhere inside

It writes out/shaders.txt, for working on the graphics. That text is part of the game: it is not to be published."""
import collections, mmap, os, re, struct, sys, zipfile, zlib
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TEXT = bytes(1 if c in b"\t\n\r" or 32 <= c < 127 else 0 for c in range(256))
found = collections.OrderedDict()                                    # text of a shader: where it is


def look(data, where):
    end = 0
    for m in re.finditer(rb"gl_Position|gl_Frag(?:Color|Data)", data):
        if m.start() < end:
            continue
        before = data[max(end, m.start() - (1 << 17)):m.start()]
        after = data[m.start():m.start() + (1 << 17)]
        size = after.translate(TEXT).find(b"\0")
        end = m.start() + (size if size >= 0 else len(after))
        s = (before[before.translate(TEXT).rfind(b"\0") + 1:] + data[m.start():end]).decode()
        if "main" in s:
            found.setdefault(s.replace("\r\n", "\n").strip(), []).append(where)


def bundle(path):
    """The resources: groups with a compressed part each, and a table of all the textures"""
    with open(path, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as d:
        look(d, os.path.basename(path))
        groups = 0
        for m in re.finditer(b"pgsr", d):
            at = m.start()
            if at + 0x5c > len(d):
                break
            start, size, full = struct.unpack_from("<3I", d, at + 0x18)
            if not size or at + start + size > len(d) or full > 1 << 30:
                continue
            part = d[at + start:at + start + size]
            if part[:1] == b"\x78":                                  # when it is not compressed it has been seen already
                try:
                    look(zlib.decompressobj().decompress(part), f"group {groups}")
                except zlib.error:
                    pass
            groups += 1
        kinds = {}
        if d[:4] == b"1bsr":
            count, start, each = struct.unpack_from("<3I", d, 0x54)
            if each in (16, 20, 24) and start + count * each <= len(d):
                for k in range(count):
                    w, h, pitch, kind = struct.unpack_from("<4I", d, start + k * each)
                    n = kinds.setdefault((kind, each > 16 and struct.unpack_from("<I", d, start + k * each + 16)[0] != 0), [0, 0, 0, 0, collections.Counter()])
                    n[0] += 1; n[1] += w * h; n[2] = max(n[2], w); n[3] = max(n[3], h); n[4][round(pitch / w, 2) if w else 0] += 1
        out = [f"{os.path.basename(path)}: {len(d) / 2**20:.0f} MiB, version {struct.unpack_from('<I', d, 4)[0] if len(d) > 8 else 0}, {groups} groups"]
        out += [f"  textures of kind {k}{' with something more' if more else ''}: {n}, {px / 1e6:.0f} million pixels, up to {w}x{h}, bytes across per pixel {dict(p.most_common(3))}" for (k, more), (n, px, w, h, p) in sorted(kinds.items())]
        return out


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    sys.stdout.reconfigure(errors="replace")
    report = []
    for a in sys.argv[1:]:
        files = [a] if os.path.isfile(a) else sorted(os.path.join(p, n) for p, _, names in os.walk(a) for n in names if n.lower().endswith(".obb"))
        if not files:
            sys.exit(f"No existe el archivo, o no hay ningún .obb dentro: {a}")
        for path in files:
            print(f"looking in {path}", flush=True)
            if zipfile.is_zipfile(path):
                with zipfile.ZipFile(path) as z:
                    for n in z.namelist():
                        look(z.read(n), n)
            else:
                report += bundle(path)
    for k, (s, where) in enumerate(found.items()):
        report.append(f"\n==== shader {k + 1}, in {', '.join(dict.fromkeys(where[:3]))}{f' and {len(where) - 3} more' if len(where) > 3 else ''}\n{s}")
    out = os.path.join(ROOT, "out", "shaders.txt")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(report) + "\n")
    print("\n".join(l for l in report if not l.startswith("\n")))
    print(f"{len(found)} shaders -> {out}")


if __name__ == "__main__":
    main()
