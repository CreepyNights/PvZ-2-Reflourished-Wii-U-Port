#!/usr/bin/env python3
"""runtime/jni.c against a real Java: bench/jni_guest.c runs in this PC's JVM with bench/java/Probe.java, and
recompiled for PowerPC with bench/jni_main.c, which gives the same answers in C. Every line must be equal.
Also checks that a library can replace another one's function, as the mod does. Needs a JDK."""
import concurrent.futures as cf, glob, os, subprocess, sys
from libctest import ROOT, RUNTIME, sh
W = os.path.join(ROOT, "build", "jni")


def main():
    os.makedirs(W + "/fake", exist_ok=True)
    jdk = next(iter(glob.glob("/usr/lib/jvm/*/include/jni.h")), None) or sys.exit("no JDK here")
    inc = [f"-I{os.path.dirname(jdk)}", f"-I{os.path.dirname(jdk)}/linux"]
    open(W + "/fake/stdio.h", "w").close()                           # jni.h names it and needs nothing from it
    B, arm = f"{ROOT}/bench", ["clang", "--target=aarch64-linux-android21", "-ffreestanding", "-O1", "-w", "-fPIC", "-fvisibility=hidden", "-nostdlib", "-shared", "-fuse-ld=lld", "-Wl,-z,undefs"]
    sh(*arm, f"-I{W}/fake", *inc, f"{B}/jni_guest.c", "-Wl,-soname,probe.so", "-o", f"{W}/probe.so")
    sh(*arm, f"{B}/hook_guest.c", f"{W}/probe.so", "-Wl,-soname,hook.so", "-o", f"{W}/hook.so")
    print(sh(sys.executable, f"{ROOT}/recomp/recomp.py", "translate", "--strict", f"{W}/hook.so,{W}/probe.so", "-o", f"{W}/jni_a64.c").strip())
    P = ["powerpc-linux-gnu-gcc", "-std=gnu11", "-O1", "-ffp-contract=off", "-DNO_ZLIB", f"-I{ROOT}/runtime"]
    src = [f"{ROOT}/runtime/{n}.c" for n in RUNTIME + ["jni"]] + [f"{B}/jni_main.c", f"{W}/jni_a64.c"]
    obj = [f"{W}/{os.path.basename(s)}.o" for s in src]
    with cf.ThreadPoolExecutor(os.cpu_count()) as ex:
        java = ex.submit(sh, "javac", "-d", W, f"{B}/java/Probe.java")
        ex.submit(sh, "gcc", "-O1", "-w", "-DORACLE", "-fPIC", "-shared", *inc, f"{B}/jni_guest.c", "-o", f"{W}/native.so").result()
        list(ex.map(lambda k: sh(*P, *(["-w"] if "a64" in k[0] else ["-Wall", "-Wextra", "-Wno-misleading-indentation"]), "-c", k[0], "-o", k[1]), zip(src, obj)))
        java.result()
    sh("powerpc-linux-gnu-gcc", "-static", *obj, "-o", f"{W}/ppc", "-lm")
    want = subprocess.run(["java", "-Xcheck:jni", "-cp", W, "Probe", f"{W}/native.so"], capture_output=True, text=True, timeout=60)
    got = subprocess.run(["qemu-ppc", f"{W}/ppc"], capture_output=True, text=True, timeout=60)
    print(got.stderr[-1500:], end="")
    if want.returncode:
        sys.exit(want.stdout[-1500:] + want.stderr[-1500:])
    w, g = [l for l in want.stdout.splitlines() if not l.startswith(("WARNING", "\tat"))], got.stdout.splitlines()
    last = g.pop() if g and g[-1].startswith("replaced") else "replaced: did not get there"
    bad = [(a, b) for a, b in zip(w + [""] * (len(g) - len(w)), g + [""] * (len(w) - len(g))) if a != b]
    for a, b in bad[:20]:
        print(f"  Java {a!r}\n  ours {b!r}")
    print(f"{len(w) - len(bad)} of {len(w)} lines equal to Java's; {last}")
    sys.exit(bool(bad or got.returncode))


if __name__ == "__main__":
    main()
