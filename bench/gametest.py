#!/usr/bin/env python3
"""The start of the game (runtime/game.c) with a tiny stand-in for its four libraries, bench/game_guest.c:
everything has to happen in Android's order, and the settings must survive to a second run. Here nothing is drawn
(for that, scene.py), and every variable that a shader is asked for exists: that is the 4 of "scene"."""
import concurrent.futures as cf, glob, os, subprocess, sys, tempfile
from libctest import ROOT, RUNTIME, sh
W = os.path.join(ROOT, "build", "game")
FIRST = """game constructor 1|game OnLoad 2|mod constructor 0|nimble launch 0|ninth argument com.popcap.SexyAppFramework.AndroidNotification
obb /sdcard/Android/obb/com.ea.game.pvz2_rfl/main.7.x.obb|started before {n}|starts {n}|name {name}|observer 0|will finish 0|did finish 0|running 1|foreground 0|surface 1|active 0
textures 1 (drawing thread)|compiled 1 (drawing thread)|scene 4 (drawing thread)|sound 0 (drawing thread)|interfaces 1 (drawing thread)|OpenGL ES 2.0|surface changed 12800720 (drawing thread)|screen 12800720 (drawing thread)
view 1280 (drawing thread)|damage 50 (drawing thread)|first pump 0 (drawing thread)|callback 1 (drawing thread)|  about nimble.notification.componentIndependentSetupFinished|  with 0 (drawing thread)
nimble resume 0 (drawing thread)|first draw 2 (drawing thread)|request sent 0 (drawing thread)|request failed 1 (drawing thread)|callback 77 (drawing thread)|  about news|  with 0 (drawing thread)
touch 1: phase 0 at 100,200 from 100,200|touch 1: phase 1 at 110,210 from 100,200|touch 1: phase 3 at 120,220 from 110,210|keyboard 1 (drawing thread)|key 4 1|key 4 0
letters 0 A|letters 0 ños|key 67 1|key 67 0|keyboard 0 (drawing thread)|key 66 1|key 66 0"""


def main():
    os.makedirs(W + "/fake", exist_ok=True)
    jdk = next(iter(glob.glob("/usr/lib/jvm/*/include/jni.h")), None) or sys.exit("no JDK here")
    open(W + "/fake/stdio.h", "w").close()
    arm = ["clang", "--target=aarch64-linux-android21", "-ffreestanding", "-O1", "-w", "-fPIC", "-fvisibility=hidden", "-nostdlib", "-shared", "-fuse-ld=lld", "-Wl,-z,undefs",
           f"-I{W}/fake", f"-I{os.path.dirname(jdk)}", f"-I{os.path.dirname(jdk)}/linux", f"{ROOT}/bench/game_guest.c"]
    libs = []
    for name, define, needs in (("libc++_shared.so", "LIB_CXX", 0), ("libNimble.so", "LIB_NIMBLE", 1), ("libPVZ2.so", "LIB_GAME", 2), ("libRFLib.so", "LIB_RFL", 3)):
        if name == "libRFLib.so":                                # it knows places of the game by number only
            at = {l.split()[2]: l.split()[0] for l in sh("llvm-nm", libs[2]).splitlines() if "secret" in l}
            sh("llvm-strip", "--strip-unneeded", libs[2])
            arm += [f"-DSECRET=0x{at['secret']}", f"-DSECRET2=0x{at['secret2']}"]
        sh(*arm, *[f"{ROOT}/bench/scene.c"] * (define == "LIB_GAME"), f"-D{define}", *libs[:needs], f"-Wl,-soname,{name}", "-o", f"{W}/{name}")
        libs.append(f"{W}/{name}")
    print(sh(sys.executable, f"{ROOT}/recomp/recomp.py", "translate", "--strict", ",".join(libs), "-o", f"{W}/game_a64.c").strip())
    P = ["powerpc-linux-gnu-gcc", "-std=gnu11", "-O1", "-ffp-contract=off", "-DNO_ZLIB", f"-I{ROOT}/runtime"]
    src = [f"{ROOT}/runtime/{n}.c" for n in RUNTIME + ["jni", "game", "mods", "pad", "gl_none", "sound"]] + [f"{ROOT}/bench/game_main.c", f"{W}/game_a64.c"]
    obj = [f"{W}/{os.path.basename(s)}.o" for s in src]
    with cf.ThreadPoolExecutor(os.cpu_count()) as ex:
        list(ex.map(lambda k: sh(*P, *(["-w"] if "a64" in k[0] else ["-Wall", "-Wextra", "-Wno-misleading-indentation"]), "-c", k[0], "-o", k[1]), zip(src, obj)))
    sh("powerpc-linux-gnu-gcc", "-static", *obj, "-o", f"{W}/ppc", "-lm")
    root = tempfile.mkdtemp(prefix="game")
    os.makedirs(root + "/sdcard/Android/obb/com.ea.game.pvz2_rfl")
    open(root + "/sdcard/Android/obb/com.ea.game.pvz2_rfl/main.7.x.obb", "w").close()
    bad = 0
    for n, name in enumerate(("null", "Dave\nel \\loco\\ ñ")):
        r = subprocess.run(["qemu-ppc", f"{W}/ppc", root], capture_output=True, timeout=60)
        text = (r.stdout + r.stderr).decode()
        got = [l for l in text.splitlines() if not l.startswith("-- ")]
        got = [l.removeprefix("[game] ") for l in got]
        want = FIRST.replace("\n", "|").format(n=n, name=name.replace("\n", "@")).replace("@", "\n").replace("|", "\n").split("\n")
        ok = r.returncode == 0 and got == want
        bad |= not ok
        print(f"start {n + 1}: {'ok' if ok else 'DIFFERENT'} ({len(want)} lines)")
        if not ok:
            print(f"exit {r.returncode}\n{text[-6000:]}")
            print([(w, g) for w, g in zip(want, got) if w != g][:3], len(got))
        silent = [l for l in text.splitlines() if "no answer" in l]
        print("\n".join(silent), end="")
    sys.exit(bool(bad))


if __name__ == "__main__":
    main()
