#!/usr/bin/env python3
"""Makes a title for the Wii U's menu from a program too large for Aroma (more than 64 MiB of code).
The trial starts on a real console; install it before the game.

  title.py test     --otp H:/wiiu/backups/otp.bin      a small trial, with nothing of the game
  title.py out/pvz2 --otp H:/wiiu/backups/otp.bin      the game that build.py made

Its icon is that of your APK, and the picture of the start, the game's own, from its .obb. They are looked for here, and in the
folder pvz2 of the SD card that otp.bin is in; --apk and --obb say where they are, if they are somewhere else.

otp.bin is a copy of the keys of your own console (Aroma leaves one in the SD card). It is only read here: no key is
shown, kept or sent. The result goes to the folder install/ of the SD card, for an installer like WUP Installer GX2.
Packs with NUSPacker (https://github.com/Maschell/nuspacker, GPLv3), which needs Java and is downloaded the first time."""
import argparse, glob, hashlib, os, shutil, struct, subprocess, sys, tempfile, urllib.request
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import art, build
JAR = "https://raw.githubusercontent.com/Maschell/nuspacker/91ae790dfcc5636fad2b0e1a2330c4f16cbd3228/NUSPacker.jar"
JAR_SHA256 = "58f9fb745d5ff5df96d79a665393fe4c35fedfddc4bc82828c857059aa052553"
CODE = 0x0A000000                                                    # 160 MiB for code, of the 224 the console can give
LANGS = "ja en fr de it es zhs ko nl pt ru zht".split()
TITLES = {"game": ("000500001017A641", "PvZ2 Reflourished", (46, 125, 50)), "test": ("000500001017A642", "Prueba de 90 MiB", (40, 80, 160))}


def xml(root, rows):
    out = [f'<?xml version="1.0" encoding="utf-8"?>\n<{root} type="complex" access="777">']
    for name, kind, size, value in rows:
        out.append(f'  <{name} type="{kind}" length="{size}">{value}</{name}>')
    return "\n".join(out) + f"\n</{root}>\n"


U, H, T = (lambda n, v=0: (n, "unsignedInt", 4, v)), (lambda n, v=0, size=4: (n, "hexBinary", size, f"{v:0{size * 2}X}")), (lambda n, v, size: (n, "string", size, v))


def cos_xml(rpx):
    text = xml("app", [U("version", 1), U("cmdFlags"), T("argstr", rpx, 4096), H("avail_size"), H("codegen_size"), H("codegen_core", 1),
                       H("max_size", 0x40000000), H("max_codesize", CODE)] + [H(f"default_{k}{n}_size") for k in ("stack", "redzone") for n in range(3)]
               + [H(f"exception_stack{n}_size", 0x1000) for n in range(3)])
    # what it may talk to; Aroma opens the SD card through the fifth, which must be the files' (11)
    groups = "".join(f'    <p{k} type="complex">\n      <group type="unsignedInt" length="4">{g}</group>\n      <mask type="hexBinary" length="8">{"F" * 16}</mask>\n    </p{k}>\n'
                     for k, g in enumerate((1, 3, 9, 12, 11, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22)))
    return text.replace("  <default_stack0_size", f'  <permissions type="complex">\n{groups}  </permissions>\n  <default_stack0_size')


def app_xml(tid):
    return xml("app", [U("version", 1), H("os_version", 0x000500101000400A, 8), H("title_id", tid, 8), H("title_version", 0, 2), U("sdk_version", 20811),
                       H("app_type", 0x80000000), H("group_id", tid & 0xffff), H("os_mask", 0, 32)])


def meta_xml(tid, name):                                             # the values that are not plain are those of a title known to work (NUSspli)
    rows = [U("version", 1), T("product_code", f"WUP-P-{tid & 0xffff:04X}", 32), T("content_platform", "WUP", 32), T("company_code", "0001", 8),
            T("mastering_date", "", 32), U("logo_type"), H("app_launch_type"), H("invisible_flag"), H("no_managed_flag"), H("no_event_log"), H("no_icon_database"),
            H("launching_flag", 4), H("install_flag"), U("closing_msg", 1), U("title_version"), H("title_id", tid, 8), H("group_id", tid & 0xffff), H("boss_id", 0, 8),
            H("os_version", 0x000500101000400A, 8), H("app_size", 0, 8), H("common_save_size", 0x1790000, 8), H("account_save_size", 0, 8), H("common_boss_size", 0, 8),
            H("account_boss_size", 0, 8), U("save_no_rollback"), H("join_game_id"), H("join_game_mode_mask", 0, 8), U("bg_daemon_enable", 1), U("olv_accesskey"),
            U("wood_tin"), U("e_manual"), U("e_manual_version"), H("region", 0xffffffff)]
    rows += [U(f"pc_{n}", 192 if n in ("bbfc", "pegi_fin") or n.startswith("reserved") else 128) for n in "cero esrb bbfc usk pegi_gen pegi_fin pegi_prt pegi_bbfc cob grb cgsrr oflc reserved0 reserved1 reserved2 reserved3".split()]
    rows += [U(f"ext_dev_{n}") for n in "nunchaku classic urcc board usb_keyboard etc".split()] + [T("ext_dev_etc_name", "", 512), U("eula_version"), U("drc_use", 1),
             U("network_use", 1), U("online_account_use"), U("direct_boot")] + [H(f"reserved_flag{n}", {0: 0x10002, 6: 3}.get(n, 0)) for n in range(8)]
    rows += [T(f"longname_{l}", name, 512) for l in LANGS] + [T(f"shortname_{l}", name, 256) for l in LANGS] + [T(f"publisher_{l}", "homebrew", 256) for l in LANGS]
    return xml("menu", rows + [H(f"add_on_unique_id{n}") for n in range(32)])


def picture(w, h, depth, back):
    """A TGA as the menu wants it: a flower drawn here on a plain colour"""
    pixel = lambda c: bytes(c[::-1]) + (b"\xff" if depth == 32 else b"")
    row, rows, r = pixel(back) * w, [], min(w, h) * 0.4
    for y in range(h):
        line = bytearray(row)
        for x in range(max(0, int(w / 2 - r)), min(w, int(w / 2 + r) + 1)) if abs(y - h / 2) < r else ():
            dx, dy = (x - w / 2) / r, (y - h / 2) / r
            petal = any((dx - 0.62 * a) ** 2 + (dy - 0.62 * b) ** 2 < 0.075 for a, b in ((1, 0), (.707, .707), (0, 1), (-.707, .707), (-1, 0), (-.707, -.707), (0, -1), (.707, -.707)))
            c = (121, 85, 72) if dx * dx + dy * dy < 0.2 else (255, 202, 40) if petal else None
            if c:
                line[x * depth // 8:(x + 1) * depth // 8] = pixel(c)
        rows.append(bytes(line))
    return struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, w, h, depth, 8 if depth == 32 else 0) + b"".join(rows) + bytes(8) + b"TRUEVISION-XFILE.\0"


def places(otp):
    """where the files of the game may be: here, and the SD card"""
    at, up = [os.getcwd(), build.ROOT, os.path.join(build.ROOT, "out")], os.path.dirname(os.path.abspath(otp))
    while up not in at:
        at.append(up); up = os.path.dirname(up)
    return at


def taken(what, given, found, use):
    """a picture of the game, or None"""
    for path in [given] if given else found:
        try:
            r = use(path)
            print(f"{what}: from {path}", flush=True)
            return r
        except Exception as e:                                       # another APK, a copy that is not whole...
            if given:
                sys.exit(f"{path} cannot be used: {e}")
    print(f"{what}: a drawing of ours, because the game's was not found", flush=True)


def pictures(a):
    """the icon, 128 x 128, and the start, 1280 x 720, as rows of red, green and blue"""
    at = places(a.otp)
    some = lambda *tails: [f for d in at for t in tails for f in sorted(glob.glob(os.path.join(glob.escape(d), t)))]
    return (taken("icon", a.apk, some("*.apk"), lambda f: art.sized(art.icon(f), 128, 128)),
            taken("picture of the start", a.obb, some("*.obb", "pvz2/sdcard/Android/obb/*/*.obb"), lambda f: art.sized(art.start(f), 1280, 720)))


def java():
    names = [shutil.which("java"), f"{os.environ.get('JAVA_HOME', '')}/bin/java{build.EXE}"]
    for root in ("C:/Program Files", "C:/Program Files (x86)"):
        names += sorted(glob.glob(f"{root}/*/*/bin/java.exe"), reverse=True)
    for n in names:
        if n and os.path.isfile(n):
            return n
    sys.exit("Java is needed to pack: install it from https://adoptium.net and open a new window")


def jar():
    path = f"{build.ROOT}/build/NUSPacker.jar"
    if not os.path.isfile(path):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with urllib.request.urlopen(JAR, timeout=60) as r:
            data = r.read()
        if hashlib.sha256(data).hexdigest() != JAR_SHA256:
            sys.exit("NUSPacker did not arrive as expected; nothing was run")
        with open(path, "wb") as f:
            f.write(data)
    elif hashlib.sha256(open(path, "rb").read()).hexdigest() != JAR_SHA256:
        sys.exit(f"{path} is not the expected NUSPacker: delete it and try again")
    return path


def trial(folder):
    """The rpx of wiiu/title.c"""
    d = build.find()
    os.makedirs(folder, exist_ok=True)
    build.scripts(d, folder)
    env = dict(os.environ, DEVKITPRO=d, DEVKITPPC=f"{d}/devkitPPC")
    env["PATH"] = os.pathsep.join([f"{d}/devkitPPC/bin", f"{d}/tools/bin"] + [f"{d}/msys2/usr/bin"] * (os.name == "nt") + [env.get("PATH", "")])
    for c in ([f"{d}/devkitPPC/bin/powerpc-eabi-gcc{build.EXE}", *build.FLAGS, "-O1", "-w", f"-I{d}/wut/include", "-specs=game.specs",
               build.unix(f"{build.ROOT}/wiiu/title.c"), f"-L{d}/wut/lib", "-lwut", "-lm", "-o", "test.elf"],
              [f"{d}/tools/bin/elf2rpl{build.EXE}", "test.elf", "test.rpx"]):
        r = subprocess.run(c, capture_output=True, text=True, errors="replace", env=env, cwd=folder)
        if r.returncode:
            sys.exit(f"{os.path.basename(c[0])} failed\n{(r.stdout + r.stderr)[:3000]}")
    os.remove(f"{folder}/test.elf")
    return f"{folder}/test.rpx"


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("what", help='"test", or the folder given to build.py'); p.add_argument("--otp", required=True)
    p.add_argument("--apk", help="the game's .apk, for the icon"); p.add_argument("--obb", help="the game's .obb, for the picture of the start")
    a = p.parse_args()
    test = a.what == "test"
    try:
        otp = open(a.otp, "rb").read()
    except OSError as e:
        sys.exit(f"{a.otp} cannot be read: {e.strerror}")
    key = otp[0xE0:0xF0]
    if len(otp) != 1024 or len(set(key)) < 4:
        sys.exit(f"{a.otp} is not a copy of a Wii U's keys: it should have 1024 bytes")
    tid, name, colour = TITLES["test" if test else "game"]
    run, pack = java(), jar()
    if test:
        rpx = trial(f"{build.ROOT}/out/title-test")
    else:
        rpx = f"{a.what}/pvz2-reflourished.rpx"
        if not os.path.isfile(rpx):
            sys.exit(f"{rpx} is not there. First: build.py {a.what}")
    icon, start = (None, None) if test else pictures(a)
    out = os.path.join(os.path.dirname(os.path.abspath(rpx)), "install", "pvz2-test" if test else "pvz2")
    if os.path.isdir(out):
        for n in os.listdir(out):                                    # an earlier package of ours
            if n.startswith("title.") or n.endswith((".app", ".h3")):
                os.remove(os.path.join(out, n))
    os.makedirs(out, exist_ok=True)
    print("packing...", flush=True)
    with tempfile.TemporaryDirectory() as t:
        src = os.path.join(t, "title")
        for n in ("code", "content", "meta"):
            os.makedirs(os.path.join(src, n))
        prog = "test.rpx" if test else "pvz2.rpx"
        shutil.copyfile(rpx, os.path.join(src, "code", prog))
        i = int(tid, 16)
        files = {"code/app.xml": app_xml(i), "code/cos.xml": cos_xml(prog), "meta/meta.xml": meta_xml(i, name), "content/readme.txt": "The game reads its files from the SD card.\n",
                 "meta/iconTex.tga": art.tga(icon, 32) if icon else picture(128, 128, 32, colour), "meta/bootLogoTex.tga": picture(170, 42, 32, colour),
                 "meta/bootTvTex.tga": art.tga(start, 24) if start else picture(1280, 720, 24, colour),
                 "meta/bootDrcTex.tga": art.tga(art.sized(start, 854, 480), 24) if start else picture(854, 480, 24, colour),
                 "meta/bootMovie.h264": open(f"{build.ROOT}/wiiu/bootMovie.h264", "rb").read(),
                 "meta/bootSound.btsnd": struct.pack(">II", 2, 0) + bytes(48000 * 4 * 2)}              # two seconds of silence
        if start:                                                    # the same again, for the program to go on with it while the game loads
            files["content/start.rgb"] = b"".join(start)
            files["meta/bootLogoTex.tga"] = art.tga([bytes(3 * 170)] * 42, 32, 0)
        for n, data in files.items():
            with open(os.path.join(src, n), "wb") as f:
                f.write(data.encode() if isinstance(data, str) else data)
        with open(os.path.join(t, "encryptKeyWith"), "w") as f:      # in a temporary folder; NUSPacker takes it from there
            f.write(key.hex())
        r = subprocess.run([run, "-jar", pack, "-in", "title", "-out", out], cwd=t, capture_output=True, text=True, errors="replace")
    made = os.listdir(out)
    if r.returncode or not {"title.tmd", "title.tik", "title.cert"} <= set(made) or not any(n.endswith(".app") for n in made):
        said = r.stdout + r.stderr
        for k in (key.hex(), key.hex().upper()):
            said = said.replace(k, "<key>")
        sys.exit("NUSPacker failed\n" + said[-3000:])
    contents = sum(n.endswith(".app") for n in made)
    if contents != 9:
        sys.exit(f"The package has {contents} parts and should have 9: do not install it")
    size = sum(os.path.getsize(os.path.join(out, n)) for n in made)
    print(f"{out}: {size / 2**20:.0f} MiB, title {tid[:8]}-{tid[8:]} \"{name}\"\nCopy that folder into install/ on the SD card.")


if __name__ == "__main__":
    main()
