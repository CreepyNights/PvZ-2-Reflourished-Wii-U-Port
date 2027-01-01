#!/usr/bin/env python3
"""Draws bench/scene.c with the computer's own OpenGL ES 2 (it needs Mesa) and compares the console's picture with it.

    python3 bench/scene.py                    the picture as it should be, in build/scene.png
    python3 bench/scene.py picture.png [x y]  and how far a screenshot of the rehearsal game is from it, square by square;
                                              x y: where its 1280x720 pixels start in the screenshot
"""
import os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "build")
MAIN = r"""
#include <EGL/egl.h>
#include <stdio.h>
extern void scene_start(void), scene(void), glReadPixels(int, int, int, int, unsigned, unsigned, void *);
extern int scene_bad;
static unsigned char p[1280 * 720 * 4];
int main(void) {
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    const EGLint want[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_NONE };
    const EGLint size[] = { EGL_WIDTH, 1280, EGL_HEIGHT, 720, EGL_NONE }, two[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLConfig c; EGLint n = 0;
    if (!eglInitialize(d, 0, 0) || !eglBindAPI(EGL_OPENGL_ES_API) || !eglChooseConfig(d, want, &c, 1, &n) || !n) return 2;
    EGLSurface s = eglCreatePbufferSurface(d, c, size);
    if (!eglMakeCurrent(d, s, s, eglCreateContext(d, c, EGL_NO_CONTEXT, two))) return 3;
    scene_start();
    for (int k = 0; k < 3; k++) scene();
    if (scene_bad) return 10 + scene_bad;
    glReadPixels(0, 0, 1280, 720, 0x1908, 0x1401, p);
    fwrite(p, sizeof p, 1, stdout);
    return 0;
}
"""
# What the console draws with other pixels on purpose: ETC1 and ETC2 become BC1 and BC3 there.
LOOSE = {11: 40, 12: 35, 35: 15}


def reference():
    os.makedirs(OUT, exist_ok=True)
    main, program = os.path.join(OUT, "scene_main.c"), os.path.join(OUT, "scene_main")
    with open(main, "w") as f:
        f.write(MAIN)
    subprocess.run(["cc", "-O1", "-w", main, os.path.join(HERE, "scene.c"), "-o", program, "-lEGL", "-lGLESv2"], check=True)
    r = subprocess.run([program], stdout=subprocess.PIPE, env={**os.environ, "EGL_PLATFORM": "surfaceless", "LIBGL_ALWAYS_SOFTWARE": "1"})
    if r.returncode:
        sys.exit(f"the computer cannot draw it: {r.returncode}")
    from PIL import Image
    picture = Image.frombytes("RGBA", (1280, 720), r.stdout).transpose(Image.Transpose.FLIP_TOP_BOTTOM).convert("RGB")
    picture.save(os.path.join(OUT, "scene.png"))
    return picture


def compare(good, other):
    """For each square, the pixels that are like none of the 9 around the same place in the other picture."""
    import numpy
    a, b = (numpy.asarray(p).astype(int) for p in (good, other))
    far = numpy.full(a.shape[:2], 999)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            far = numpy.minimum(far, abs(a - numpy.roll(b, (dy, dx), (0, 1))).max(2))
    wrong = []
    for n in range(40):
        x, y = 160 * (n % 8), 144 * (n // 8)
        here = far[y + 2:y + 142, x + 2:x + 158]
        share = (here > 12).mean() * 100
        if share > LOOSE.get(n, 0.5):
            wrong.append(n)
            print(f"square {n}: {share:.1f} % of its pixels are others, by {here.max()} at most")
    return wrong


if __name__ == "__main__":
    good = reference()
    if len(sys.argv) > 1:
        from PIL import Image
        x, y = map(int, sys.argv[2:4]) if len(sys.argv) > 3 else (0, 0)
        wrong = compare(good, Image.open(sys.argv[1]).convert("RGB").crop((x, y, x + 1280, y + 720)))
        print(f"{40 - len(wrong)} of 40 squares are right")
        sys.exit(1 if wrong else 0)
