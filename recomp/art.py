#!/usr/bin/env python3
"""The pictures of the title, taken on your PC from your own copy of the game: the icon is that of the APK, and what is
seen while it loads, the game's first screen, from its .obb. Nothing of this is in the repository.

  art.py juego.apk game.obb      writes icon.tga and start.tga here, to look at them

Only Python's own library is used: the game's package is an .rsb, its parts are compressed with Zstandard, and the
pictures with ETC2."""
import mmap, struct, sys, zipfile, zlib
ICON = "res/mipmap-xxxhdpi/pvz2_icon.png"
GROUP, FILE, ATLAS, ART = "MainMenu_Background_1536", "ATLASES\\MAINMENU_BACKGROUND_1536_00.PTX", (4096, 2048), (2274, 1536)   # the picture is in a corner of its texture


# ---- Zstandard (RFC 8878), what it takes to read it
def counts(d, at, most):
    """how often each symbol comes, in parts of a power of two, and where that ends"""
    v, pos, out = int.from_bytes(d[at:at + 128], "little"), 4, []
    log = (v & 15) + 5
    left = 1 << log
    while left > 0 and len(out) <= most:
        bits = (left + 1).bit_length()
        x, low, spare = v >> pos & (1 << bits) - 1, (1 << bits - 1) - 1, (1 << bits) - 2 - left
        if x & low < spare:
            x &= low; pos += bits - 1
        else:
            x -= spare if x > low else 0; pos += bits
        out.append(x - 1)
        left -= abs(x - 1)
        while x == 1:                                                # how many more never come
            more = v >> pos & 3
            pos += 2; out += [0] * more
            if more != 3:
                break
    if left:
        raise ValueError("zstd: a table that does not add up")
    return out, log, at + (pos + 7) // 8


def states(count, log):
    """for each state: its symbol, how many bits come next, and what is added to them"""
    size = 1 << log
    table, high, nexts, pos = [0] * size, size - 1, [max(n, 1) for n in count], 0
    for s, n in enumerate(count):
        if n == -1:
            table[high] = s; high -= 1
    for s, n in enumerate(count):
        for _ in range(n):
            table[pos] = s
            pos = pos + (size >> 1) + (size >> 3) + 3 & size - 1
            while pos > high:
                pos = pos + (size >> 1) + (size >> 3) + 3 & size - 1
    out = []
    for s in table:
        n = nexts[s]; nexts[s] += 1
        bits = log - n.bit_length() + 1
        out.append((s, bits, (n << bits) - size))
    return out


class Back:
    """bits read from the end of some bytes towards their start"""
    def __init__(s, d):
        s.d, s.at, s.v = d, len(d), 0
        s.n = 0
        s.more()
        s.n = s.v.bit_length() - 1                                   # the highest one only says where they begin
        s.v ^= 1 << s.n

    def more(s):
        k = min(24, s.at)
        s.v = s.v << 8 * k | int.from_bytes(s.d[s.at - k:s.at], "little"); s.at -= k; s.n += 8 * k

    def get(s, n):
        if n > s.n:
            s.more()
        s.n -= n
        r = s.v >> s.n if s.n >= 0 else s.v << -s.n                  # past the start there are zeros
        s.v &= (1 << max(s.n, 0)) - 1
        return r


def weights(d, at):
    """the code of each byte: a table by its first bits, of what byte it is and how many bits it took"""
    n = d[at]; at += 1
    if n > 127:
        n -= 127
        w = [d[at + k // 2] >> (4 if k % 2 == 0 else 0) & 15 for k in range(n)]; at += (n + 1) // 2
    else:
        count, log, start = counts(d, at, 255)
        t, b, w = states(count, log), Back(d[start:at + n]), []
        at += n
        one, two = b.get(log), b.get(log)
        while True:                                                  # two that take turns, until there are no more bits
            s, bits, base = t[one]; w.append(s)
            if bits > b.n + 8 * b.at:
                w.append(t[two][0]); break
            one = base + b.get(bits)
            one, two = two, one
    whole = sum(1 << x - 1 for x in w if x)
    most = whole.bit_length()
    w.append(((1 << most) - whole).bit_length())                     # the last one is what is left
    byte, size = bytearray(), bytearray()
    for k in range(1, most + 1):
        for s, x in enumerate(w):
            if x == k:
                byte += bytes((s,)) * (1 << k - 1); size += bytes((most + 1 - k,)) * (1 << k - 1)
    return (byte, size, most), at


def letters(d, table, n):
    byte, size, most = table
    end, at, out = d[-1], len(d) - 1, bytearray()
    bits = end.bit_length() - 1
    v = end ^ 1 << bits
    mask = (1 << most) - 1
    for _ in range(n):
        if bits < most:
            k = min(4, at)
            if k:
                v = v << 8 * k | int.from_bytes(d[at - k:at], "little"); at -= k; bits += 8 * k
        x = v >> bits - most & mask if bits >= most else v << most - bits & mask
        out.append(byte[x]); bits -= size[x]
        v &= (1 << bits) - 1 if bits > 0 else 0
    return out


LONG = [(k, 0) for k in range(16)] + list(zip((16, 18, 20, 22, 24, 28, 32, 40, 48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536), (1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16)))
SAME = [(k + 3, 0) for k in range(32)] + list(zip((35, 37, 39, 41, 43, 47, 51, 59, 67, 83, 99, 131, 259, 515, 1027, 2051, 4099, 8195, 16387, 32771, 65539), (1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16)))
USUAL = (states([4, 3] + [2] * 6 + [2] * 5 + [1] * 3 + [2] * 9 + [3, 2] + [1] * 5 + [-1] * 4, 6), states([1] * 6 + [2] * 3 + [1] * 15 + [-1] * 5, 5), states([1, 4, 3, 2, 2, 2, 2, 2, 2] + [1] * 37 + [-1] * 7, 6))


def unzstd(d):
    d, out, at, last = memoryview(bytes(d)), bytearray(), 5, 0
    if bytes(d[:4]) != b"\x28\xb5\x2f\xfd":
        raise ValueError("zstd: it does not begin as it should")
    kind = d[4]
    at += (not kind >> 5 & 1) + (0, 1, 2, 4)[kind & 3] + (kind >> 5 & 1, 2, 4, 8)[kind >> 6]
    before, code, tables = [1, 4, 8], None, [None] * 3               # the last distances, and what may be used again
    while not last:
        head = int.from_bytes(d[at:at + 3], "little"); at += 3
        last, kind, size = head & 1, head >> 1 & 3, head >> 3
        end = at + (1 if kind == 1 else size)
        if kind == 0:
            out += d[at:end]
        elif kind == 1:
            out += bytes(d[at:end]) * size
        elif kind == 3:
            raise ValueError("zstd: an unknown block")
        else:                                                        # first the letters, and then what is copied between them
            kind, form = d[at] & 3, d[at] >> 2 & 3
            if kind < 2:
                long = (1, 2, 1, 3)[form]
                n = int.from_bytes(d[at:at + long], "little") >> (4 if form & 1 else 3); at += long
                text = bytes(d[at:at + n]) if kind == 0 else bytes(d[at:at + 1]) * n
                at += n if kind == 0 else 1
            else:
                long, bits = (3, 3, 4, 5)[form], (10, 10, 14, 18)[form]
                v = int.from_bytes(d[at:at + long], "little") >> 4; at += long
                n, stop = v & (1 << bits) - 1, at + (v >> bits & (1 << bits) - 1)
                if kind == 2:
                    code, at = weights(d, at)
                if form == 0:
                    text = letters(d[at:stop], code, n)
                else:
                    a, b, c = struct.unpack_from("<3H", d, at)
                    at += 6
                    each, text = (n + 3) // 4, bytearray()
                    for k, (p, q) in enumerate(((at, at + a), (at + a, at + a + b), (at + a + b, at + a + b + c), (at + a + b + c, stop))):
                        text += letters(d[p:q], code, each if k < 3 else n - 3 * each)
                at = stop
            n = d[at]; at += 1
            if n == 255:
                n = d[at] + (d[at + 1] << 8) + 0x7F00; at += 2
            elif n > 127:
                n = (n - 128 << 8) + d[at]; at += 1
            used = 0
            if n:
                how = d[at]; at += 1
                for k, (shift, most) in enumerate(((6, 35), (4, 31), (2, 52))):
                    kind = how >> shift & 3
                    if kind == 0:
                        tables[k] = USUAL[k]
                    elif kind == 1:
                        tables[k] = [(d[at], 0, 0)]; at += 1
                    elif kind == 2:
                        count, log, at = counts(d, at, most)
                        tables[k] = states(count, log)
                b = Back(d[at:end])
                get = b.get
                tl, to, tm = tables
                l, o, m = (get(len(t).bit_length() - 1) for t in (tl, to, tm))
                for left in range(n - 1, -1, -1):
                    (cl, nl, bl), (co, no, bo), (cm, nm, bm) = tl[l], to[o], tm[m]
                    far = (1 << co) + get(co)
                    same, x = SAME[cm]
                    if x:
                        same += get(x)
                    long, x = LONG[cl]
                    if x:
                        long += get(x)
                    if far > 3:
                        far -= 3
                        before = [far, before[0], before[1]]
                    else:
                        k = far - 1 + (long == 0)
                        far = before[k] if k < 3 else before[0] - 1
                        if k:
                            before = [far, before[0], before[2] if k == 1 else before[1]]
                    if left:
                        l, m, o = bl + get(nl), bm + get(nm), bo + get(no)
                    out += text[used:used + long]; used += long
                    start = len(out) - far
                    if start < 0:
                        raise ValueError("zstd: it copies from before the start")
                    if far >= same:
                        out += out[start:start + same]
                    else:
                        out += (out[start:] * (same // far + 1))[:same]
            out += text[used:]
        at = end
    return out


# ---- the package
def unpack(path, group, file):
    """a file of an .rsb"""
    with open(path, "rb") as f:
        m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        if m[:4] != b"1bsr":
            raise ValueError("it is not the game's package")
        n, at, each = struct.unpack_from("<3I", m, 0x28)
        for k in range(n):
            if m[at:at + len(group) + 1] == group.encode() + b"\0":
                break
            at += each
        else:
            raise ValueError(f"it has no {group}")
        top = struct.unpack_from("<I", m, at + 128)[0]
        if m[top:top + 4] != b"pgsr":
            raise ValueError(f"{group} is not where it should be")
        size, at = struct.unpack_from("<2I", m, top + 0x48)
        at += top
        start, later, name, p = at, {}, "", at
        while p < start + size:                                      # names share their beginnings: after a letter, where another one goes on
            name = later.pop((p - start) // 4, name)
            while True:
                word = struct.unpack_from("<I", m, p)[0]; p += 4
                if word >> 8:
                    later[word >> 8] = name
                if not word & 255:
                    break
                name += chr(word & 255)
            picture, pos, n = struct.unpack_from("<3I", m, p); p += 32 if picture else 12
            if name.upper() == file:
                a, packed, whole = struct.unpack_from("<3I", m, top + (0x28 if picture else 0x18))
                d = m[top + a:top + a + packed]
                d = unzstd(d) if d[:4] == b"\x28\xb5\x2f\xfd" else zlib.decompress(d) if packed != whole else d
                return d[pos:pos + n]
        raise ValueError(f"{group} has no {file}")


# ---- ETC2
NEAR = ((2, 8), (5, 17), (9, 29), (13, 42), (18, 60), (24, 80), (33, 106), (47, 183))
FAR = (3, 6, 11, 16, 23, 32, 41, 64)
CUT = bytes(512) + bytes(range(256)) + b"\xff" * 768                 # CUT[512 + v]: v, between 0 and 255


def block(a, b):
    """the 16 points of four by four, by columns, each in three bytes"""
    def moved(c, d):
        return bytes((CUT[512 + c[0] + d], CUT[512 + c[1] + d], CUT[512 + c[2] + d]))

    def chosen(p):
        return [p[b >> k + 16 & 1][b >> k & 1] for k in range(16)]
    if a & 2:
        c = [a >> 27, a >> 19 & 31, a >> 11 & 31]
        e = [v + ((a >> s & 7) ^ 4) - 4 for v, s in zip(c, (24, 16, 8))]
        if not 0 <= e[0] <= 31:                                      # two colours, and the second also lighter and darker
            c, e = [17 * v for v in ((a >> 27 & 3) << 2 | a >> 24 & 3, a >> 20 & 15, a >> 16 & 15)], [17 * (a >> s & 15) for s in (12, 8, 4)]
            d = FAR[(a >> 2 & 3) << 1 | a & 1]
            return chosen(((bytes(c), moved(e, d)), (bytes(e), moved(e, -d))))
        if not 0 <= e[1] <= 31:                                      # both lighter and darker
            c = [17 * v for v in (a >> 27 & 15, (a >> 24 & 7) << 1 | a >> 20 & 1, (a >> 19 & 1) << 3 | a >> 15 & 7)]
            e = [17 * (a >> s & 15) for s in (11, 7, 3)]
            d = FAR[(a >> 2 & 1) << 2 | (a & 1) << 1 | (c >= e)]
            return chosen(((moved(c, d), moved(c, -d)), (moved(e, d), moved(e, -d))))
        if not 0 <= e[2] <= 31:                                      # a slope between three corners
            six, seven = (lambda v: v << 2 | v >> 4), (lambda v: v << 1 | v >> 6)
            o = six(a >> 25 & 63), seven((a >> 24 & 1) << 6 | a >> 17 & 63), six((a >> 16 & 1) << 5 | (a >> 11 & 3) << 3 | a >> 7 & 7)
            h = six((a >> 2 & 31) << 1 | a & 1), seven(b >> 25), six(b >> 19 & 63)
            v = six(b >> 13 & 63), seven(b >> 6 & 127), six(b & 63)
            return [bytes(CUT[512 + (x * (h[k] - o[k]) + y * (v[k] - o[k]) + 4 * o[k] + 2 >> 2)] for k in range(3)) for x in range(4) for y in range(4)]
        c, e = [v << 3 | v >> 2 for v in c], [v << 3 | v >> 2 for v in e]
    else:
        c, e = [17 * (a >> s & 15) for s in (28, 20, 12)], [17 * (a >> s & 15) for s in (24, 16, 8)]
    p = [((moved(v, n), moved(v, m)), (moved(v, -n), moved(v, -m))) for v, (n, m) in ((c, NEAR[a >> 5 & 7]), (e, NEAR[a >> 2 & 7]))]
    half = 2 if a & 1 else 8                                         # which points are of the second colour: below, or on the right
    return [p[k & half != 0][b >> k + 16 & 1][b >> k & 1] for k in range(16)]


def texture(d, width, w, h):
    """rows of red, green and blue from the corner of a texture with transparency, which is left out"""
    rows, last = [], None
    for y in range((h + 3) // 4):
        lines, at = ([], [], [], []), y * (width // 4) * 16 + 8
        for x in range((w + 3) // 4):
            now = d[at:at + 8]; at += 16
            if now != last:
                last, points = now, block(*struct.unpack(">2I", now))
                quad = [b"".join(points[k::4]) for k in range(4)]
            for k in range(4):
                lines[k].append(quad[k])
        rows += [b"".join(l)[:3 * w] for l in lines]
    return rows[:h]


# ---- a PNG of eight bits, as the icons are
def png(d):
    if d[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("it is not a PNG")
    at, packed = 8, b""
    while at < len(d):
        n, kind = struct.unpack_from(">I4s", d, at)
        if kind == b"IHDR":
            w, h, depth, colour, _, _, woven = struct.unpack_from(">2I5B", d, at + 8)
        elif kind == b"IDAT":
            packed += d[at + 8:at + 8 + n]
        at += 12 + n
    if depth != 8 or colour not in (2, 6) or woven:
        raise ValueError("a PNG of a kind that is not read here")
    each, d = 3 if colour == 2 else 4, zlib.decompress(packed)
    rows, up = [], bytes(w * each)
    for y in range(h):
        how, row = d[y * (w * each + 1)], bytearray(d[y * (w * each + 1) + 1:(y + 1) * (w * each + 1)])
        for k in range(len(row)):
            a, b, c = row[k - each] if k >= each else 0, up[k], up[k - each] if k >= each else 0
            if how == 4:
                p = a + b - c
                a = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            row[k] = row[k] + (0, a, b, a + b >> 1, a)[how] & 255
        rows.append(row); up = row
    return [b"".join(r[k:k + 3] for k in range(0, len(r), each)) for r in rows]


# ---- another size
def sized(rows, w, h):
    """the middle of a picture, as large as its shape lets it be, in w x h: each point is the average of 16 of them"""
    wide, high = len(rows[0]) // 3, len(rows)
    step = min(wide / w, high / h)
    left, top, n = (wide - w * step) / 2, (high - h * step) / 2, 3 * w
    places = [[3 * int(left + (x + (k + .5) / 4) * step) for x in range(w)] for k in range(4)]
    low = int.from_bytes(b"\xfe" * n, "little")
    mean = lambda a, b: (a & b) + (((a ^ b) & low) >> 1)             # of all the bytes at once
    out = []
    for y in range(h):
        four = []
        for k in range(4):
            row = bytes(rows[int(top + (y + (k + .5) / 4) * step)])
            a, b, c, d = (int.from_bytes(b"".join([row[p:p + 3] for p in at]), "little") for at in places)
            four.append(mean(mean(a, b), mean(c, d)))
        out.append(mean(mean(four[0], four[1]), mean(four[2], four[3])).to_bytes(n, "little"))
    return out


def icon(apk):
    """192 x 192"""
    with zipfile.ZipFile(apk) as z:
        return png(z.read(ICON))


def start(obb):
    """the game's first screen, without its buttons"""
    return texture(unpack(obb, GROUP, FILE), ATLAS[0], *ART)


def tga(rows, depth, solid=255):
    """as the console's menu wants it; solid: how much it is seen, when it has 32 bits"""
    w, h = len(rows[0]) // 3, len(rows)
    solid = bytes((solid,)) if depth == 32 else b""
    body = b"".join(b"".join(r[k:k + 3][::-1] + solid for k in range(0, 3 * w, 3)) for r in reversed(rows))   # from the bottom up, and blue first
    return struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, w, h, depth, 8 if depth == 32 else 0) + body + bytes(8) + b"TRUEVISION-XFILE.\0"


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    for name, rows, depth in (("icon.tga", sized(icon(sys.argv[1]), 128, 128), 32), ("start.tga", sized(start(sys.argv[2]), 1280, 720), 24)):
        with open(name, "wb") as f:
            f.write(tga(rows, depth))
        print(name)
