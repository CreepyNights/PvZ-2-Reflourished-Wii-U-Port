#!/usr/bin/env python3
"""C++ exceptions against the real thing: bench/throw_guest.cc runs on this PC, and recompiled for PowerPC after being built for
Android in the two ways that matter: with the C++ library of an old NDK apart and GCC's unwinder (r16b, as the game), and with
those of a new one inside and LLVM's (r25c, as the mod). What they write must be the same.
The few files needed of each NDK come from Google's packages, into build/ndk."""
import concurrent.futures as cf, glob, hashlib, itertools, os, re, struct, subprocess, sys, urllib.request, zlib
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
W, NDK = f"{ROOT}/build/throw", f"{ROOT}/build/ndk"
RUNTIME = ["guest", "imports", "libc_text", "libc_file", "libc_sys", "libz", "threads", "throw"]
LLVM = "toolchains/llvm/prebuilt/linux-x86_64"
OLD, OLD_SHA = "android-ndk-r16b", "d61d1a167c8bbd6dce31d5c968e818f01824d1dc5591fdd2f79483f125bad415"
OLD_SO, OLD_GCC = "sources/cxx-stl/llvm-libc++/libs/arm64-v8a/libc++_shared.so", "toolchains/aarch64-linux-android-4.9/prebuilt/linux-x86_64/lib/gcc/aarch64-linux-android/4.9.x/libgcc.a"
NEW, NEW_SHA = "android-ndk-r25c", "60a069831edf643b801f6080789a57e421454fce06d72e3d7cc39e46b9260036"
NEW_A = [f"{LLVM}/sysroot/usr/lib/aarch64-linux-android/libc++_static.a", f"{LLVM}/sysroot/usr/lib/aarch64-linux-android/libc++abi.a",
         f"{LLVM}/lib64/clang/14.0.7/lib/linux/aarch64/libunwind.a", f"{LLVM}/lib64/clang/14.0.7/lib/linux/libclang_rt.builtins-aarch64-android.a"]
DRIVER = r"""
extern "C" {
#include "guest.h"
}
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    if (!guest_load()) return 2;
    if (argc > 1) { uint64_t a[] = { (uint64_t)atoi(argv[1]) }; guest_run("throw_end", 1, a); return 0; }
    fputs(PTR(char, guest_run("throw_test", 0, 0)), stdout);
}
"""
ENDS = [r"nobody catches this C\+\+ exception: St13runtime_error: nobody wants me", r"terminating with uncaught exception of type C\b", r"the guest called abort"]


def sh(*c, **k):
    r = subprocess.run(c, capture_output=True, text=True, **k)
    if r.returncode:
        sys.exit(f"{' '.join(c)[:300]}\n{r.stdout[-1500:]}\n{r.stderr[-3000:]}")
    return r.stdout


def pieces(name, url, want, sha):
    """Some files of a zip of a gigabyte, without the rest"""
    to, h = f"{NDK}/{name}", hashlib.sha256()
    if os.path.exists(f"{to}/.whole"):
        return to

    def get(a, b):
        with urllib.request.urlopen(urllib.request.Request(url, headers={"Range": f"bytes={a}-{b - 1}"}), timeout=60) as r:
            return r.read()
    with urllib.request.urlopen(urllib.request.Request(url, method="HEAD"), timeout=30) as r:
        size = int(r.headers["Content-Length"])
    tail = get(size - 70000, size)
    n, at = struct.unpack("<II", tail[tail.rfind(b"PK\5\6") + 12:][:8])
    d, p, files = get(at, at + n), 0, []
    while d[p:p + 4] == b"PK\1\2":
        how, packed, a, b, c, off = *struct.unpack("<H8xI4x3H", d[p + 10:p + 34]), *struct.unpack("<I", d[p + 42:p + 46])
        f = d[p + 46:p + 46 + a].decode()
        p += 46 + a + b + c
        if not f.endswith("/") and re.fullmatch(want, f[len(name) + 1:]):
            files.append((off, packed, how, f[len(name) + 1:]))
    files.sort()
    groups = [[files[0]]]
    for f in files[1:]:                                              # neighbours, in one go
        last = groups[-1][-1]
        if f[0] - last[0] - last[1] < 1 << 20:
            groups[-1].append(f)
        else:
            groups.append([f])

    def fetch(g):
        first, out = g[0][0], []
        b = get(first, min(size, g[-1][0] + g[-1][1] + 1000))
        for off, packed, how, f in g:
            q = off - first
            q += 30 + sum(struct.unpack("<HH", b[q + 26:q + 30]))
            out.append((f, zlib.decompress(b[q:q + packed], -15) if how else b[q:q + packed]))
        return out
    with cf.ThreadPoolExecutor(8) as ex:
        got = sorted(itertools.chain(*ex.map(fetch, groups)))
    for f, data in got:
        h.update(f.encode() + b"\0" + hashlib.sha256(data).digest())
    if h.hexdigest() != sha:
        sys.exit(f"{url}: not the files expected ({h.hexdigest()})")
    for f, data in got:
        os.makedirs(os.path.dirname(f"{to}/{f}"), exist_ok=True)
        with open(f"{to}/{f}", "wb") as o:
            o.write(data)
    open(f"{to}/.whole", "w").close()
    return to


def translate(kind, opt, old, new):
    """Builds the guest and recompiles it: (the files that came out, what it said)"""
    d = f"{W}/{kind}{opt}"
    os.makedirs(d, exist_ok=True)
    arm = ["--target=aarch64-linux-android21", "-fPIC", "-fvisibility=hidden"]
    sh("clang++", *arm, "-std=c++14", "-w", opt, f"--sysroot={new}/{LLVM}/sysroot", "-stdlib=libc++", "-c", f"{ROOT}/bench/throw_guest.cc", "-o", f"{d}/guest.o")
    more = [f"{old}/{OLD_GCC}", f"{old}/{OLD_SO}"] if kind == "old" else [f"{new}/{f}" for f in NEW_A]
    sh("clang", *arm, "-nostdlib", "-shared", "-fuse-ld=lld", "-Wl,-s", "-Wl,-z,undefs", "-Wl,--exclude-libs,ALL", f"{d}/guest.o", *more, "-o", f"{d}/guest.so")
    libs = f"{old}/{OLD_SO},{d}/guest.so" if kind == "old" else f"{d}/guest.so"
    told = sh(sys.executable, f"{ROOT}/recomp/recomp.py", "translate", libs, "-o", f"{d}/a64")
    return sorted(glob.glob(f"{d}/a64/part*.c*")) + [f"{d}/a64/tables.c"], told


def compiled(src):
    """Its object; those of another run, or of the library that two of them share, serve again"""
    h, cxx = hashlib.sha256(open(f"{ROOT}/runtime/guest.h", "rb").read() + open(src, "rb").read()), src.endswith(".cc")
    if src.endswith("tables.c"):
        h.update(open(f"{os.path.dirname(src)}/image.bin", "rb").read())
    o = f"{W}/obj/{h.hexdigest()[:20]}.o"
    if not os.path.exists(o):
        sh(f"powerpc-linux-gnu-{'g++' if cxx else 'gcc'}", f"-std=gnu{'++17' if cxx else '11'}", "-O0" if src.endswith("tables.c") else "-O1", "-w", "-fexceptions", "-ffp-contract=off",
           f"-I{ROOT}/runtime", "-c", src, "-o", f"{o}.{os.getpid()}.{id(src)}", cwd=os.path.dirname(src))
        os.replace(f"{o}.{os.getpid()}.{id(src)}", o)
    return o


def check(kind, opt, objects, told, want):
    """Runs one, and says what is wrong"""
    ppc, bad = f"{W}/{kind}{opt}/ppc", []
    sh("powerpc-linux-gnu-g++", "-static", f"{W}/main.o", *objects, *(f"{W}/{n}.o" for n in RUNTIME), "-o", ppc, "-lm")
    run = lambda *a: subprocess.run(["qemu-ppc", ppc, *a], capture_output=True, text=True, errors="replace", timeout=120)
    r = run()
    got = r.stdout.split("\n")
    if r.returncode or got != want:
        bad.append(f"exit {r.returncode}, {r.stderr[-1500:]}")
        bad += [f"line {k}: expected {x[:300]}\n          got      {y[:300]}" for k, (x, y) in enumerate(itertools.zip_longest(want, got, fillvalue="")) if x != y][:8]
    for k, end in enumerate(ENDS):                                   # these have to stop the program and say why
        r = run(str(k))
        if not r.returncode or not re.search(end, r.stderr):
            bad.append(f"end {k}: exit {r.returncode}, {r.stderr[-600:]}")
    calls = re.search(r"(\d+) functions go on after one, from (\d+) calls", told)
    print(f"{kind} {opt}: {len(want) - 1} lines, {'the same' if not bad else 'DIFFERENT'}; {calls[1]} functions catch, in {calls[2]} calls", *bad, sep="\n  ", flush=True)
    return bool(bad)


def main():
    os.makedirs(f"{W}/obj", exist_ok=True)
    url = "https://dl.google.com/android/repository/"
    old = pieces(OLD, f"{url}{OLD}-linux-x86_64.zip", re.escape(OLD_SO) + "|" + re.escape(OLD_GCC), OLD_SHA)
    new = pieces(NEW, f"{url}{NEW}-linux.zip", "|".join([f"{LLVM}/sysroot/usr/include/.*", *map(re.escape, NEW_A)]), NEW_SHA)
    with open(f"{W}/main.cc", "w") as f:
        f.write(DRIVER)
    P = ["-O2", "-Wall", "-Wextra", "-Wno-misleading-indentation", "-fexceptions", "-ffp-contract=off", "-DNO_ZLIB", f"-I{ROOT}/runtime", "-c"]
    jobs = [("powerpc-linux-gnu-g++", "-std=gnu++17", *P, f"{W}/main.cc", "-o", f"{W}/main.o"),
            ("g++", "-std=c++14", "-O1", "-w", "-DMAIN", f"{ROOT}/bench/throw_guest.cc", "-o", f"{W}/pc", "-lpthread")]
    for n in RUNTIME:
        jobs.append((("powerpc-linux-gnu-g++", "-std=gnu++17") if n == "throw" else ("powerpc-linux-gnu-gcc", "-std=gnu11")) + (*P, f"{ROOT}/runtime/{n}.c{'c' * (n == 'throw')}", "-o", f"{W}/{n}.o"))
    all_of = [("old", "-O2"), ("new", "-O2"), ("old", "-O0"), ("new", "-Os")]
    with cf.ThreadPoolExecutor(os.cpu_count()) as ex:
        built = [ex.submit(translate, *x, old, new) for x in all_of]
        list(ex.map(lambda j: sh(*j), jobs))
        built = [f.result() for f in built]
        parts = {f: hashlib.sha256(open(f, "rb").read()).digest() for fs, _ in built for f in fs if "part" in os.path.basename(f)}
        first = {h: f for f, h in reversed(parts.items())}           # the same part twice is compiled once
        list(ex.map(compiled, sorted(first.values(), key=os.path.getsize, reverse=True)))
        want = sh(f"{W}/pc").split("\n")
        return any(list(ex.map(lambda x: check(*x[0], [compiled(f) for f in x[1][0]], x[1][1], want), zip(all_of, built))))


if __name__ == "__main__":
    sys.exit(main())
