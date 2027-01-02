#!/usr/bin/env python3
"""Compiles a translated game for the Wii U: folder of C and C++ files -> .wuhb

  build.py out/pvz2                 needs devkitPro with devkitPPC, wut and ppc-zlib
  build.py out/pvz2 --jobs 4        fewer at a time, to keep using the computer

It can be stopped and started again: what is already compiled is kept in out/pvz2/obj."""
import argparse, carry, concurrent.futures as cf, glob, hashlib, io, os, re, subprocess, sys, tarfile, threading, time, urllib.request
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = ".exe" if os.name == "nt" else ""
RUNTIME = ["guest.c", "imports.c", "libc_text.c", "libc_file.c", "libc_sys.c", "libz.c", "threads.c", "throw.cc", "jni.c", "game.c", "mods.c", "pad.c", "sound.c", "shader_text.c", "texels.c"]
FLAGS = ["-std=gnu11", "-ffp-contract=off", "-fno-tree-vectorize", "-DESPRESSO", "-mcpu=750", "-meabi", "-mhard-float", "-ffixed-cr5", "-fno-crossjumping", "-D__WIIU__", "-D__WUT__"]
CAFE = "https://github.com/Exzap/CafeGLSL/releases/download/v1.0.0-rc1/cafeglsl-1.0.0-rc1-wiiu-ppc.tar.xz"   # MIT license
CAFE_SHA256 = "4c18928e9f0c56d041352d6b676c8bdd5b9f89a9c0f61b25fa56207a45aec0fc"
LIMIT = 50 << 20                                                     # of the 64 MiB that Aroma sets (MochaPayload, max_codesize)
unix = lambda p: p.replace("\\", "/")                                # what every tool of devkitPro takes, on Windows too


def memory():
    """GiB in this computer; None if it does not say"""
    try:
        if os.name == "nt":
            import ctypes
            class Status(ctypes.Structure):
                _fields_ = [("size", ctypes.c_ulong), ("load", ctypes.c_ulong)] + [(n, ctypes.c_ulonglong) for n in ("total", "free", "a", "b", "c", "d", "e")]
            s = Status(size=ctypes.sizeof(Status))
            ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(s))
            return s.total / 2**30
        return os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES") / 2**30
    except (OSError, ValueError, AttributeError):
        return None


def find():
    """The folder of devkitPro. Its installer sets DEVKITPRO, but on Windows to a path only its own shell knows."""
    for d in (os.environ.get("DEVKITPRO"), "C:/devkitPro", "D:/devkitPro", "/opt/devkitpro"):
        if d and os.path.isfile(f"{d}/devkitPPC/bin/powerpc-eabi-gcc{EXE}"):
            d = unix(os.path.abspath(d))
            break
    else:
        sys.exit("devkitPro (with devkitPPC) is not installed here: https://devkitpro.org/wiki/Getting_Started")
    for f, name in ((f"{d}/wut/share/wut.specs", "wut"), (f"{d}/portlibs/ppc/lib/libz.a", "ppc-zlib"), (f"{d}/tools/bin/elf2rpl{EXE}", "wut-tools")):
        if not os.path.isfile(f):
            sys.exit(f"devkitPro is there, but not {name}. In its own shell (devkitPro MSys2): pacman -S --needed wiiu-dev ppc-zlib")
    return d


def cafeglsl():
    """The folder of CafeGLSL, the compiler of the game's shaders, which goes inside the program. It is fetched once."""
    to = f"{unix(ROOT)}/build/cafeglsl"
    if not os.path.isfile(f"{to}/lib/libcafeglsl.a"):
        print("fetching CafeGLSL...", flush=True)
        try:
            with urllib.request.urlopen(CAFE, timeout=60) as r:
                data = r.read()
        except OSError as e:
            sys.exit(f"{CAFE} cannot be fetched: {e}")
        if hashlib.sha256(data).hexdigest() != CAFE_SHA256:
            sys.exit("CafeGLSL did not arrive as expected; nothing of it was kept")
        with tarfile.open(fileobj=io.BytesIO(data)) as t:
            for m in sorted(t.getmembers(), key=lambda m: m.name.endswith(".a")):       # the library last: it says that all is there
                name = m.name.split("/", 1)[-1]
                if m.isfile() and re.fullmatch(r"include/cafeglsl/\w+\.h|lib/libcafeglsl\.a|LICENSE[\w.]*", name):
                    os.makedirs(os.path.dirname(f"{to}/{name}"), exist_ok=True)
                    with open(f"{to}/{name}.tmp", "wb") as f:
                        f.write(t.extractfile(m).read())
                    os.replace(f"{to}/{name}.tmp", f"{to}/{name}")
    return to


def scripts(d, obj):
    """wut's linker script and specs, changed for more than 32 MiB of code. The linker puts the jumps that reach farther after
    a file's piece of a section; .init and .fini are one function made of pieces, so a jump would land in the middle of it and
    be run again and again. Here everything those two call is beside them, and no such jump is needed."""
    ld, specs = (open(f"{d}/wut/share/{n}", encoding="utf-8").read() for n in ("wut.ld", "wut.specs"))
    init, fini = "KEEP (*(SORT_NONE(.init)))", "KEEP (*(SORT_NONE(.fini)))"
    if ld.count(init) != 1 or ld.count(fini) != 1 or specs.count("%:getenv(DEVKITPRO /wut/share/wut.ld)") != 1:
        sys.exit("This version of wut is not the one build.py knows (1.9.2)")
    near = " ".join(f"*{n}(.text .text.*)" for n in ("crtbegin.o", "crtbegin?.o", "crtend.o", "crtend?.o", "crti.o", "crtn.o"))
    ld = ld.replace(fini, "").replace(init, f"{init}\n      {fini}\n      {near}")
    for name, text in (("game.ld", ld), ("game.specs", specs.replace("%:getenv(DEVKITPRO /wut/share/wut.ld)", "game.ld"))):
        with open(f"{obj}/{name}", "w", encoding="utf-8", newline="\n") as f:
            f.write(text)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("folder"); p.add_argument("--jobs", type=int); p.add_argument("-O", dest="opt", default="s", help="0 to 3, or s (small, the default)")
    p.add_argument("--main", default=f"{ROOT}/wiiu/game.c", help=argparse.SUPPRESS); p.add_argument("--name", default="PvZ2 Reflourished")
    a = p.parse_args()
    src = unix(os.path.abspath(a.folder))
    if not os.path.isfile(f"{src}/tables.c"):
        sys.exit(f"{a.folder}: there is no translation there. First: recomp.py translate <apk> -o {a.folder}")
    d, cafe, gib, cores = find(), cafeglsl(), memory(), os.cpu_count() or 2
    jobs = a.jobs or max(1, min(cores, int((gib or 8) - 2) if (gib or 8) > 3 else 1))
    gcc = f"{d}/devkitPPC/bin/powerpc-eabi-gcc{EXE}"
    env = dict(os.environ, DEVKITPRO=d, DEVKITPPC=f"{d}/devkitPPC")
    env["PATH"] = os.pathsep.join([f"{d}/devkitPPC/bin", f"{d}/tools/bin"] + ([f"{d}/msys2/usr/bin"] if os.name == "nt" else []) + [env.get("PATH", "")])

    def sh(*c, cwd=None, most=3000):
        r = subprocess.run(c, capture_output=True, text=True, errors="replace", env=env, cwd=cwd)
        if r.returncode:
            raise RuntimeError(f"{os.path.basename(c[0])} failed ({r.returncode})\n{(r.stdout + r.stderr)[:most]}")
        return r.stdout

    obj = f"{src}/obj"
    os.makedirs(obj, exist_ok=True)
    version = sh(gcc, "--version").splitlines()[0]
    read = lambda f: open(f, "rb").read().replace(b"\r\n", b"\n")
    guest = read(f"{ROOT}/runtime/guest.h")
    heads = b"".join(read(h) for h in sorted(glob.glob(f"{ROOT}/runtime/*.h") + glob.glob(f"{ROOT}/wiiu/*.h")))
    carries = read(f"{ROOT}/recomp/carry.py")
    units = sorted(glob.glob(f"{glob.escape(src)}/part*.c*")) + [f"{src}/tables.c", a.main, f"{ROOT}/wiiu/gl.c", f"{ROOT}/wiiu/heap.c", f"{ROOT}/wiiu/keyboard.c"] + [f"{ROOT}/runtime/{n}" for n in RUNTIME]
    plan = []
    for u in map(unix, units):
        (name, kind), mine = os.path.splitext(os.path.basename(u)), u.startswith(src + "/")
        part = name.startswith("part") and mine
        cc = [gcc, *(FLAGS if kind == ".c" else ["-std=gnu++17", *FLAGS[1:]]), f"-O{a.opt}" if part else "-O0" if mine else "-O2", "-w"]
        cc += ["-fexceptions"] * (not part) + [f"-I{unix(ROOT)}/runtime", f"-I{cafe}/include", f"-I{d}/wut/include", f"-I{d}/portlibs/ppc/include"]
        h = hashlib.sha256(repr((version, cc[1:-4])).encode() + carries + (guest.split(b"/* ---- the translated parts do not use")[0] if part else heads) + read(u))
        if name == "tables":
            h.update(open(f"{src}/image.bin", "rb").read())
        plan.append((u, cc, f"{obj}/{name if mine else 'own_' + name}.{h.hexdigest()[:12]}.o", os.path.getsize(u)))
    todo = [x for x in plan if not os.path.exists(x[2])]
    total, did, t0, lock = sum(x[3] for x in todo) or 1, [0, 0], time.time(), threading.Lock()
    print(f"{len(plan)} files, {len(todo)} to compile, {jobs} at a time" + (" (Ctrl+C stops; the same command goes on)" if todo else ""), flush=True)
    stop, running, left = threading.Event(), {}, []

    def slow():                                                      # which files take minutes, so that it does not look stuck
        while not stop.wait(120):
            with lock:
                late = [f"{os.path.basename(u)} ({os.path.getsize(u) / 2**20:.0f} MiB, {(time.time() - t) / 60:.0f} min)" for u, t in running.items() if time.time() - t > 120]
            if late:
                print("\nstill on " + ", ".join(sorted(late)[:6]), flush=True)
    threading.Thread(target=slow, daemon=True).start()

    def compile(x):
        if stop.is_set():
            return
        u, cc, o, size = x
        with lock:
            running[u] = time.time()
        if u.endswith("/tables.c"):
            sh(*cc, "-c", u, "-o", o + ".tmp", cwd=src)
        else:
            s = o[:-2] + ".s"
            sh(*cc, "-S", u, "-o", s, cwd=src)
            with open(s, encoding="utf-8", errors="surrogateescape") as f:
                text, _, rest = carry.safe(f.read())
            for again in range(9):
                with open(s, "w", encoding="utf-8", errors="surrogateescape", newline="\n") as f:
                    f.write(text)
                try:
                    sh(gcc, "-mcpu=750", "-meabi", "-mhard-float", "-c", s, "-o", o + ".tmp", cwd=src, most=1 << 20)
                    break
                except RuntimeError as e:
                    text = carry.far(text, str(e))
                    if again == 8 or text is None:
                        raise RuntimeError(str(e)[:3000])
            if rest:
                with lock:
                    left.extend(rest)
            os.remove(s)
        os.replace(o + ".tmp", o)
        with lock:
            del running[u]
            did[0] += 1; did[1] += size
            t = time.time() - t0
            print(f"\r{did[0]} of {len(todo)}, {did[1] * 100 // total} %, {t / 60:.0f} min, about {t / did[1] * (total - did[1]) / 60:.0f} left   ", end="", flush=True)

    ex = cf.ThreadPoolExecutor(jobs)
    try:
        for f in cf.as_completed([ex.submit(compile, x) for x in sorted(todo, key=lambda x: (not os.path.basename(x[2]).startswith("own_"), -x[3]))]):
            f.result()
    except (RuntimeError, KeyboardInterrupt) as e:
        stop.set()
        ex.shutdown(cancel_futures=True)
        sys.exit(f"\n{str(e) or 'stopped; the same command goes on from here'}")
    stop.set()
    if left:
        print(f"\n{len(left)} sums are not safe from interruptions: {', '.join(left[:3])}")
    keep = {os.path.basename(x[2]) for x in plan}
    for n in os.listdir(obj):                                        # objects of earlier versions of the same files
        if re.fullmatch(r"\w+\.[0-9a-f]{12}\.(o|o\.tmp|s)", n) and n not in keep:
            os.remove(f"{obj}/{n}")

    out, t = f"{src}/{re.sub('[^a-z0-9]+', '-', a.name.lower())}", time.time()
    print(("\n" if todo else "") + "linking...", flush=True)
    with open(f"{obj}/link.rsp", "w", encoding="utf-8") as f:        # too long for a command line
        f.write("\n".join(os.path.basename(x[2]) for x in sorted(plan, key=lambda x: os.path.basename(x[2]).startswith(("part", "tables")))))
    scripts(d, obj)
    try:
        sh(gcc, "-DESPRESSO", "-mcpu=750", "-meabi", "-mhard-float", "-specs=game.specs", "@link.rsp",
           f"-L{d}/wut/lib", f"-L{d}/portlibs/ppc/lib", f"-L{cafe}/lib", "-lcafeglsl", "-lz", "-lwut", "-lstdc++", "-lm", "-o", f"../{os.path.basename(out)}.elf", cwd=obj)
        sizes = sh(f"{d}/devkitPPC/bin/powerpc-eabi-size{EXE}", "-A", f"{out}.elf")
        code = int(re.search(r"^\.text\s+(\d+)", sizes, re.M)[1])
        sh(f"{d}/tools/bin/elf2rpl{EXE}", f"{out}.elf", f"{out}.rpx")
        sh(f"{d}/tools/bin/wuhbtool{EXE}", f"{out}.rpx", f"{out}.wuhb", "--name", a.name, "--short-name", a.name, "--author", "homebrew")
    except RuntimeError as e:
        sys.exit(str(e))
    os.remove(f"{out}.elf")
    print(f"{out}.wuhb: {os.path.getsize(out + '.wuhb') / 2**20:.0f} MiB; {code / 2**20:.0f} MiB of code; linked in {time.time() - t:.0f} s")
    if code > LIMIT:
        print("The console will NOT open it like this: Aroma gives a .wuhb 64 MiB for code, and the loader needs some of them.\n"
              f"Make a title of it instead: title.py {a.folder} --otp <otp.bin of your console>")


if __name__ == "__main__":
    main()
