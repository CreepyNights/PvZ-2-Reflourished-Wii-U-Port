#!/usr/bin/env python3
"""Real, stripped ARM64 libraries from end to end: zstd compresses and decompresses, libwebp decodes
pictures, and five libraries linked together (FreeType, HarfBuzz, libpng and two of Brotli) draw letters
and read good and broken PNG files, recompiled for PowerPC. The answers must equal, byte for byte, those of the same release for
this PC. Both come from Pillow's packages on PyPI (downloaded into build/realworld).
  realworld.py [zstd|webp|text]"""
import concurrent.futures as cf, ctypes as C, glob, hashlib, os, random, struct, subprocess, sys, time, zipfile, zlib
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
W = os.path.join(ROOT, "build", "realworld")
PILLOW = "pillow==13.0.0"

DRIVER = r"""
#include "guest.h"
#include <stdio.h>
#include <stdlib.h>
static uint32_t slurp(const char *path, uint32_t *size) {
    FILE *f = fopen(path, "rb"); if (!f) exit(3);
    fseek(f, 0, SEEK_END); *size = (uint32_t)ftell(f); rewind(f);
    uint32_t a = guest_alloc(*size + 64); if (fread(PTR(void, a), 1, *size, f) != *size) exit(3); fclose(f); return a;
}
static void dump(const char *path, uint32_t a, uint32_t n) { FILE *f = fopen(path, "wb"); fwrite(PTR(void, a), 1, n, f); fclose(f); }
static void say(const char *n) { fprintf(stderr, "no import: %s\n", n); }
#define CALL(name, ...) guest_run(name, sizeof((uint64_t[]){__VA_ARGS__}) / 8, (uint64_t[]){__VA_ARGS__})
int main(int argc, char **argv) {
    uint32_t n; (void)argc;
    if (!guest_load()) return 2;
    if (getenv("MISSING")) guest_missing(say);
    uint32_t in = slurp(argv[1], &n);
#ifdef ZSTD
    uint32_t cap = n + n / 100 + 1000, out = guest_alloc(cap), back = guest_alloc(n + 64);
    uint32_t z = (uint32_t)CALL("ZSTD_compress", out, cap, in, n, (uint64_t)atoi(argv[3]));
    if (z > cap) return 4;
    dump(argv[2], out, z);
    uint32_t r = (uint32_t)CALL("ZSTD_decompress", back, n, out, z);
    return r == n && !memcmp(PTR(void, back), PTR(void, in), n) ? 0 : 5;
#elif defined TEXT
    FILE *o = fopen(argv[2], "wb");
    if (argv[3][0] == 'p') {                                     /* png_image: format 20, message 36 */
        uint32_t im = guest_alloc(104), px = guest_alloc(1 << 20);
        for (int round = 0; round < 3; round++) {                /* the jump out must leave everything usable */
            memset(PTR(void, im), 0, 104); stu32(im + 8, 1);
            uint32_t a = (uint32_t)CALL("png_image_begin_read_from_memory", im, in, n), b = 0;
            stu32(im + 20, 3);
            if (a) b = (uint32_t)CALL("png_image_finish_read", im, 0, px, 0, 0);
            fprintf(o, "%u %u %s\n", (unsigned)a, (unsigned)b, PTR(char, im + 36));
            CALL("png_image_free", im);
        }
        fwrite(PTR(void, px), 1, 1 << 16, o);
    } else {
        uint32_t p = guest_alloc(16), name = guest_alloc(1);
        (void)name;
        if (CALL("FT_Init_FreeType", p)) return 6;
        if (CALL("FT_New_Memory_Face", ldu32(p), in, n, 0, p + 8)) return 7;
        uint32_t face = ldu32(p + 8);
        for (int size = 9; size < 60; size += 17) for (uint32_t ch = 33; ch < 250; ch += 3) for (int hint = 0; hint < 2; hint++) {
            CALL("FT_Set_Pixel_Sizes", face, 0, size);
            uint32_t e = (uint32_t)CALL("FT_Load_Char", face, ch, 4 | hint << 5), g = ldu32(face + 152);
            uint32_t rows = ldu32(g + 152), width = ldu32(g + 156);
            fprintf(o, "%u %u %u\n", (unsigned)e, (unsigned)rows, (unsigned)width);
            for (uint32_t y = 0; y < rows; y++) fwrite(PTR(void, ldu32(g + 168) + y * ldu32(g + 160)), 1, width, o);
        }
    }
    fclose(o);
    return 0;
#else
    uint32_t wh = guest_alloc(8), px = (uint32_t)CALL("WebPDecodeRGBA", in, n, wh, wh + 4);
    if (!px) return 4;
    dump(argv[2], px, ldu32(wh) * ldu32(wh + 4) * 4);
    return 0;
#endif
}
"""


def sh(*c, **k):
    r = subprocess.run(c, capture_output=True, text=True, **k)
    if r.returncode:
        sys.exit(f"{' '.join(c)[:300]}\n{r.stdout[-1500:]}\n{r.stderr[-3000:]}")
    return r.stdout


def fetch(arch):
    d = os.path.join(W, arch)
    if not glob.glob(d + "/pillow.libs/*"):
        os.makedirs(d, exist_ok=True)
        sh(sys.executable, "-m", "pip", "download", "-q", "--no-deps", "--only-binary=:all:", "--python-version", "3.11",
           *(x for g in ("2014", "_2_17", "_2_27", "_2_28") for x in ("--platform", f"manylinux{g}_{arch}")), "-d", d, PILLOW)
        with zipfile.ZipFile(glob.glob(d + "/*.whl")[0]) as z:
            for n in z.namelist():
                if n.startswith("pillow.libs/") and "/" not in n[12:] and ".." not in n:
                    z.extract(n, d)
    return lambda lib: glob.glob(f"{d}/pillow.libs/lib{lib}-*")[0]


def build(name, lib, z=None):
    d = os.path.join(W, name)
    print(sh(sys.executable, f"{ROOT}/recomp/recomp.py", "translate", lib, "-o", d).strip())
    open(f"{d}/driver.c", "w").write(DRIVER)
    src = sorted(glob.glob(f"{d}/part*.c")) + [f"{d}/tables.c", f"{d}/driver.c", *(f"{ROOT}/runtime/{n}.c" for n in ("guest", "imports", "libc_text", "libc_file", "libc_sys", "libz", "threads"))]
    src += glob.glob(f"{z}/*.c") if z else []
    t = time.time()
    cc = ["powerpc-linux-gnu-gcc", "-std=gnu11", "-O1", "-w", "-ffp-contract=off", *([f"-I{z}"] if z else ["-DNO_ZLIB"]), "-DHAVE_UNISTD_H", f"-D{name.upper()}", f"-I{ROOT}/runtime"]
    heads = b"".join(open(h, "rb").read() for h in sorted(glob.glob(f"{ROOT}/runtime/*.h"))) + repr(cc).encode()

    def compile(s):                                              # again only when the source has changed
        extra = open(f"{d}/image.bin", "rb").read() if s.endswith("tables.c") else b""
        o = f"{d}/{os.path.basename(s)}.{hashlib.sha256(heads + extra + open(s, 'rb').read()).hexdigest()[:16]}.o"
        if not os.path.exists(o):
            sh(*cc, "-c", s, "-o", o + ".tmp", cwd=d)
            os.replace(o + ".tmp", o)
        return o
    with cf.ThreadPoolExecutor(os.cpu_count()) as ex:
        objs = list(ex.map(compile, src))
    sh("powerpc-linux-gnu-gcc", "-static", *objs, "-o", f"{d}/run", "-lm")
    print(f"{name}: compiled in {time.time() - t:.0f} s")
    return f"{d}/run"


def compare(label, run, *args, want):
    r = subprocess.run(["qemu-ppc", run, *args], capture_output=True, text=True, timeout=300)
    got = open(args[1], "rb").read() if r.returncode == 0 else b""
    ok = r.returncode == 0 and got == want
    print(f"  {label}: {'ok' if ok else f'DIFFERENT (exit {r.returncode}) {r.stderr[-300:]}'}  {len(got)} bytes")
    return ok


def zstd(arm, pc):
    run, z, R = build("zstd", arm("zstd")), C.CDLL(pc("zstd")), random.Random(1)
    words = [bytes(R.choices(range(97, 123), k=R.randrange(2, 9))) for _ in range(500)]
    data = b" ".join(R.choices(words, k=30000)) + R.randbytes(20000) + b"\0" * 50000
    src, ok = f"{W}/zstd/in", True
    open(src, "wb").write(data)
    z.ZSTD_compress.restype = C.c_size_t
    z.ZSTD_compress.argtypes = [C.c_char_p, C.c_size_t, C.c_char_p, C.c_size_t, C.c_int]
    def one(level):
        buf = C.create_string_buffer(len(data) * 2)
        n = z.ZSTD_compress(buf, len(buf), data, len(data), level)
        return compare(f"zstd level {level}, {len(data)} bytes there and back", run, src, f"{W}/zstd/out{level}", str(level), want=buf.raw[:n])
    with cf.ThreadPoolExecutor(4) as ex:
        return all(list(ex.map(one, (1, 3, 9, 19))))


def text(arm, pc):
    import libctest
    os.makedirs(libctest.W, exist_ok=True)
    names = ("freetype", "harfbuzz", "png16", "brotlidec", "brotlicommon")
    run, ok = build("text", ",".join(arm(n) for n in names), libctest.zlib()), []
    # letters: what this PC's FreeType draws from the same font
    font = next(iter(glob.glob("/usr/share/fonts/**/DejaVuSans.ttf", recursive=True) + glob.glob("/usr/share/fonts/**/*.ttf", recursive=True)), None)
    if not font:
        sys.exit("text: no .ttf font on this PC")
    ft, data, out, lib, face = C.CDLL(pc("freetype")), open(font, "rb").read(), b"", C.c_void_p(), C.c_void_p()
    assert ft.FT_Init_FreeType(C.byref(lib)) == 0 and ft.FT_New_Memory_Face(lib, data, C.c_long(len(data)), C.c_long(0), C.byref(face)) == 0
    at = lambda a, f: struct.unpack(f, C.string_at(a, struct.calcsize(f)))[0]
    for size in range(9, 60, 17):
        for ch in range(33, 250, 3):
            for hint in (0, 1):
                ft.FT_Set_Pixel_Sizes(face, 0, size)
                e, g = ft.FT_Load_Char(face, C.c_ulong(ch), 4 | hint << 5), at(face.value + 152, "Q")
                rows, width, pitch, px = at(g + 152, "I"), at(g + 156, "I"), at(g + 160, "i"), at(g + 168, "Q")
                out += b"%d %d %d\n" % (e, rows, width) + b"".join(C.string_at(px + y * pitch, width) for y in range(rows))
    ok.append(compare(f"FreeType + HarfBuzz, {os.path.basename(font)}, 584 letters", run, font, f"{W}/text/letters", "f", want=out))
    # pictures: good, cut short and damaged ones; libpng leaves an error with longjmp
    R, w, h = random.Random(3), 90, 70
    raw = b"".join(b"\2" + bytes((x * y // 9 + R.randrange(5) + k * 40) & 255 for x in range(w) for k in range(4)) for y in range(h))
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    packed = zlib.compress(raw)
    broken = packed[:400] + bytes(b ^ 0x5a for b in packed[400:440]) + packed[440:]
    make = lambda d, *more: b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + b"".join(more) + chunk(b"IDAT", d) + chunk(b"IEND", b"")
    png = C.CDLL(pc("png16"))
    for name, data in (("good", make(packed)), ("cut", make(packed)[:900]), ("damaged", make(broken)), ("wrong", make(packed)[:40] + b"zz"), ("empty", make(b""))):
        src, out, px = f"{W}/text/{name}.png", b"", C.create_string_buffer(1 << 20)
        open(src, "wb").write(data)
        for _ in range(3):
            im = C.create_string_buffer(struct.pack("QI92x", 0, 1), 104)
            a, b = png.png_image_begin_read_from_memory(im, data, C.c_size_t(len(data))), 0
            struct.pack_into("I", im, 20, 3)
            if a:
                b = png.png_image_finish_read(im, None, px, 0, None)
            out += b"%d %d %s\n" % (a, b, im.raw[36:100].split(b"\0")[0])
            png.png_image_free(im)
        ok.append(compare(f"libpng, {name}: {out.split(chr(10).encode())[0].decode()}", run, src, f"{W}/text/{name}.out", "p", want=out + px.raw[:1 << 16]))
    return all(ok)


def webp(arm, pc):
    run = build("webp", arm("webp"))
    C.CDLL(pc("sharpyuv"), mode=C.RTLD_GLOBAL)
    lib, w, h, R = C.CDLL(pc("webp")), 317, 203, random.Random(2)
    px = bytes(v & 255 for y in range(h) for x in range(w) for v in (x * y // 97 + R.randrange(9), x * 255 // w, (x ^ y) * 2, 255 if (x // 40 + y // 40) % 3 else x))
    lib.WebPDecodeRGBA.restype = C.c_void_p
    def one(quality):
        out = C.c_void_p()
        if quality is None:
            n = lib.WebPEncodeLosslessRGBA(px, w, h, w * 4, C.byref(out))
        else:
            n = lib.WebPEncodeRGBA(px, w, h, w * 4, C.c_float(quality), C.byref(out))
        data, src = C.string_at(out, n), f"{W}/webp/in{quality}"
        open(src, "wb").write(data)
        x, y = C.c_int(), C.c_int()
        want = C.string_at(lib.WebPDecodeRGBA(data, C.c_size_t(n), C.byref(x), C.byref(y)), w * h * 4)
        return compare(f"webp {'lossless' if quality is None else f'quality {quality}'}, {w}x{h}", run, src, f"{W}/webp/out{quality}", want=want)
    return all([one(q) for q in (None, 20, 75, 100)])


if __name__ == "__main__":
    arm, pc = fetch("aarch64"), fetch("x86_64")
    pick = sys.argv[1:] or ["zstd", "webp", "text"]
    sys.exit(not all([{"zstd": zstd, "webp": webp, "text": text}[p](arm, pc) for p in pick]))
