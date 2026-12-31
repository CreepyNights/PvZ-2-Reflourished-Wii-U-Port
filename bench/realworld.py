#!/usr/bin/env python3
"""Two real, stripped ARM64 libraries from end to end: zstd compresses and decompresses, libwebp decodes
pictures, recompiled for PowerPC. The answers must equal, byte for byte, those of the same release for
this PC. Both come from Pillow's packages on PyPI (downloaded into build/realworld).
  realworld.py [zstd|webp]"""
import concurrent.futures as cf, ctypes as C, glob, os, random, subprocess, sys, time, zipfile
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


def build(name, lib):
    d = os.path.join(W, name)
    print(sh(sys.executable, f"{ROOT}/recomp/recomp.py", "translate", lib, "-o", d).strip())
    open(f"{d}/driver.c", "w").write(DRIVER)
    src = sorted(glob.glob(f"{d}/part*.c")) + [f"{d}/tables.c", f"{d}/driver.c", *(f"{ROOT}/runtime/{n}.c" for n in ("guest", "imports", "libc_text", "libc_file", "libc_sys", "libz", "threads"))]
    t = time.time()
    with cf.ThreadPoolExecutor(os.cpu_count()) as ex:
        objs = list(ex.map(lambda s: (sh("powerpc-linux-gnu-gcc", "-std=gnu11", "-O1", "-w", "-ffp-contract=off", "-DNO_ZLIB", f"-D{name.upper()}",
                                         f"-I{ROOT}/runtime", "-c", s, "-o", f"{d}/{os.path.basename(s)}.o", cwd=d), f"{d}/{os.path.basename(s)}.o")[1], src))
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
    pick = sys.argv[1:] or ["zstd", "webp"]
    sys.exit(not all([{"zstd": zstd, "webp": webp}[p](arm, pc) for p in pick]))
