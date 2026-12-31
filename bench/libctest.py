#!/usr/bin/env python3
"""The C library stand-ins against a real one: bench/libc_guest.c runs as an ARM64 program with Linux's own
libc, threads and zlib, and recompiled for PowerPC with runtime/. Every line they write must be the same.
Needs gcc-aarch64-linux-gnu. Leaves build/libc/expected.txt for the console's version of the test."""
import concurrent.futures as cf, glob, hashlib, io, os, shutil, subprocess, sys, tarfile, tempfile, urllib.request
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
W = os.path.join(ROOT, "build", "libc")
ZLIB = "https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz"
SHA = "9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23"
RUNTIME = ["guest", "imports", "libc_text", "libc_file", "libc_sys", "libz", "threads"]


def sh(*c):
    r = subprocess.run(c, capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"{' '.join(c)[:300]}\n{r.stdout[-1500:]}\n{r.stderr[-3000:]}")
    return r.stdout


def zlib():
    d = f"{W}/zlib-1.3.1"
    if not os.path.isdir(d):
        with urllib.request.urlopen(ZLIB, timeout=60) as r:
            data = r.read()
        if hashlib.sha256(data).hexdigest() != SHA:
            sys.exit("zlib: not the file expected")
        with tarfile.open(fileobj=io.BytesIO(data)) as t:
            t.extractall(W, filter="data")
    return d


def main():
    os.makedirs(W, exist_ok=True)
    z, g = zlib(), f"{ROOT}/bench/libc_guest.c"
    sh("clang", "--target=aarch64-linux-android30", "-ffreestanding", "-fno-builtin", "-O1", "-w", "-mno-outline-atomics", "-fPIC", "-fvisibility=hidden",
       "-nostdlib", "-shared", "-fuse-ld=lld", g, "-o", f"{W}/guest.so")
    print(sh(sys.executable, f"{ROOT}/recomp/recomp.py", "translate", "--strict", f"{W}/guest.so", "-o", f"{W}/libc_a64.c").strip())
    ppc, arm = "powerpc-linux-gnu-gcc", "aarch64-linux-gnu-gcc"
    P = [ppc, "-std=gnu11", "-O1", "-ffp-contract=off", f"-I{ROOT}/runtime", f"-I{z}"]
    zs = [(cc, "-O2", "-w", "-DHAVE_UNISTD_H", "-c", s, "-o", f"{W}/{a}_{os.path.basename(s)}.o") for cc, a in ((ppc, "ppc"), (arm, "arm")) for s in glob.glob(f"{z}/*.c")]
    jobs = zs + [(*P, "-Wall", "-Wextra", "-Wno-misleading-indentation", "-c", f"{ROOT}/runtime/{n}.c", "-o", f"{W}/ppc_{n}.o") for n in RUNTIME]
    jobs += [(*P, "-w", "-c", s, "-o", f"{W}/ppc_{os.path.basename(s)}.o") for s in (f"{W}/libc_a64.c", f"{ROOT}/bench/libc_main.c")]
    jobs += [(arm, "-DORACLE", "-O1", "-fno-builtin", "-w", "-mno-outline-atomics", "-c", g, "-o", f"{W}/arm_guest.o")]
    with cf.ThreadPoolExecutor(os.cpu_count()) as ex:
        list(ex.map(lambda j: sh(*j), jobs))
    for cc, a in ((ppc, "ppc"), (arm, "arm")):
        want = {j[j.index("-o") + 1] for j in jobs if j[0] == cc}
        sh(cc, "-static", *sorted(want), "-o", f"{W}/{a}", "-lm")
    out = {}
    for a, q in (("arm", "qemu-aarch64"), ("ppc", "qemu-ppc")):
        d = tempfile.mkdtemp()
        r = subprocess.run([q, f"{W}/{a}", d], capture_output=True, timeout=120)
        shutil.rmtree(d)
        if r.returncode:
            sys.exit(f"{a}: exit {r.returncode}\n{r.stderr.decode()[-1500:]}")
        out[a] = r.stdout.split(b"\n")
    want, got = out["arm"], out["ppc"]
    bad = [(k, x, y) for k, (x, y) in enumerate(zip(want, got)) if x != y]
    for k, x, y in bad[:40]:
        print(f"line {k}: expected {x[:150]!r}\n          got      {y[:150]!r}")
    print(f"{len(want) - len(bad)} of {len(want)} lines equal" + ("" if len(want) == len(got) else f"; {len(got)} lines written"))
    with open(f"{W}/expected.txt", "wb") as f:
        f.write(b"\n".join(want))
    return bool(bad) or len(want) != len(got)


if __name__ == "__main__":
    sys.exit(main())
