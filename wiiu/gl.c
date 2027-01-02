/* OpenGL ES 2 over GX2, the console's own graphics library: the part of it that the game uses. The game's shaders are
 * compiled here by CafeGLSL the first time, and kept in pvz2/shaders.bin.
 * The GPU works a frame behind: memory that it may still be reading is neither changed nor freed until it has finished. */
#include "gl.h"
#include "font.h"
#include "gl_common.h"
#include "pad.h"
#include "shader_text.h"
#include "texels.h"
#include <cafeglsl/CafeGLSLCompiler.h>
#include <coreinit/cache.h>
#include <coreinit/core.h>
#include <coreinit/memfrmheap.h>
#include <coreinit/memheap.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <gx2/clear.h>
#include <gx2/context.h>
#include <gx2/display.h>
#include <gx2/draw.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/registers.h>
#include <gx2/shaders.h>
#include <gx2/state.h>
#include <gx2/surface.h>
#include <gx2/swap.h>
#include <gx2/texture.h>
#include <gx2/utils.h>
#include <malloc.h>
#include <stdarg.h>

#define WIDTH 1280                                               /* of the game's picture; the console stretches it to the television */
#define HEIGHT 720
#ifndef SCENE_W                                                   /* a texture as large as this is a whole scene */
#define SCENE_W WIDTH
#define SCENE_H HEIGHT
#endif
#define COMMANDS (4u << 20)
#define RING (4u << 20)                                          /* the vertices of one frame */
#define TAG 0x50565a32
#define MARGIN_X 20                                              /* many televisions do not show the edges */
#define MARGIN_Y 12
#define PAPER_W (8 * GL_COLUMNS + 2 * MARGIN_X)                  /* the text, seen almost twice as large */
#define PAPER_H (10 * GL_ROWS + 2 * MARGIN_Y)
#define ms(t) ((unsigned)OSTicksToMilliseconds(t))
static uint32_t now = 2;                                         /* the frame being made; the GPU may still be at the one before */

/* ---- whose turn it is. Both threads run on the same core, so plain variables are enough */
static volatile int on, inside, wanted, gone;
static OSThread *painter;                                        /* the game's thread that draws; on Android others cannot */
static int stranger(void) {
    if (!painter || OSGetCurrentThread() == painter) return 0;
    ONCE(39, 0, 0, 0, "another thread wants to draw: it is not listened to");
    return 1;
}
/* On another core GX2 takes the commands too, but they never reach the GPU, or it crashes. A running thread can not be
 * trusted to go where OSSetThreadAffinity says, which is why this one is made for its core: see threads_fixed. */
static int astray(void) {
    const unsigned core = OSGetCoreId();
    if (core == GL_CORE) return 0;
    OSSetThreadAffinity(OSGetCurrentThread(), 1 << GL_CORE);
    for (int k = 0; k < 100 && OSGetCoreId() != GL_CORE; k++) OSSleepTicks(OSMillisecondsToTicks(2));
    ONCE(40, core, OSGetCoreId(), 0, "the drawing thread was on core %u, and is now on core %u", core, (unsigned)OSGetCoreId());
    return OSGetCoreId() != GL_CORE;
}
static int enter(void) {                                         /* 0: there is no picture (any more) */
    if (stranger() || astray()) return 0;
    for (;;) {
        inside = 1;
        if (!wanted) return on;
        inside = 0;
        while (wanted) OSSleepTicks(OSMillisecondsToTicks(2));
    }
}
static void leave(void) { if (!stranger()) inside = 0; }

/* ---- memory of the GPU */
static struct { void *p; uint32_t when; } *dead;                 /* to be freed when no frame in progress uses it */
static uint32_t dead_n, dead_room;
static struct Counts { uint32_t frames, draws, vertices, textures, pixels, converting, waiting, waits; } all;   /* since the start; thousands of pixels, and ticks */
static void bury(void *p) {
    if (!p) return;
    if (dead_n == dead_room) {
        void *more = realloc(dead, (dead_room + 256) * sizeof *dead);
        if (!more) { GX2DrawDone(); free(p); return; }
        dead = more; dead_room += 256;
    }
    dead[dead_n].p = p; dead[dead_n++].when = now;
}
static void dig(uint32_t end) {                                  /* the GPU has finished every frame before that one */
    uint32_t kept = 0;
    for (uint32_t k = 0; k < dead_n; k++) if (dead[k].when < end) free(dead[k].p); else dead[kept++] = dead[k];
    dead_n = kept;
}
static int busy(uint32_t used) { return used && used + 1 >= now; }
static void *memory(uint32_t align, uint32_t size) {
    void *p = memalign(align < 256 ? 256 : align, size);
    if (!p) { GX2DrawDone(); dig(now + 1); p = memalign(align < 256 ? 256 : align, size); }
    static int told;
    if (!p && told++ < 40) {
        const struct mallinfo a = mallinfo();
        host_sayf("gl: no memory for %u bytes; %u MiB in use and %u MiB free in pieces", (unsigned)size, (unsigned)a.uordblks >> 20, (unsigned)a.fordblks >> 20);
    }
    return p;
}
static uint8_t *ring[2];                                         /* one for the frame being made and one for the one before */
static uint32_t ring_at;
#define APART(size) (((size) + 255) & ~255u)                     /* pieces never share a line of the GPU's cache */
static uint8_t *room(uint32_t size) {
    if (size > RING) { ONCE(31, 0, 0, 0, "%u bytes of vertices at once", (unsigned)size); return 0; }
    if (ring_at + size > RING) {
        GX2DrawDone();
        GX2Invalidate(GX2_INVALIDATE_MODE_ATTRIBUTE_BUFFER, ring[now & 1], RING);
        ring_at = 0; all.waits++;
    }
    uint8_t *p = ring[now & 1] + ring_at;
    ring_at += APART(size);
    return p;
}

/* ---- the names that the game knows things by */
enum { NOTHING, TEXTURE, SHADER, PROGRAM, FRAME };
static struct { void *p; int kind; } *things;
static uint32_t things_n = 1, things_room;
static uint32_t name(int kind, uint32_t size) {
    if (things_n >= things_room) {
        void *more = realloc(things, (things_room + 1024) * sizeof *things);
        if (!more) return 0;
        things = more; things_room += 1024;
    }
    things[things_n].p = calloc(1, size); things[things_n].kind = kind;
    return things[things_n].p ? things_n++ : 0;
}
static void *get(uint32_t n, int kind) { return n && n < things_n && things[n].kind == kind ? things[n].p : 0; }

/* ---- textures */
typedef struct { GX2SurfaceFormat format; uint32_t map; uint8_t from, to; } Kind;   /* bytes of an element, in the game's memory and here */
#define PACKED(kind) ((kind) >= ETC1)                            /* in blocks of 4x4 */
#define MAP(r, g, b, a) GX2_COMP_MAP(GX2_SQ_SEL_##r, GX2_SQ_SEL_##g, GX2_SQ_SEL_##b, GX2_SQ_SEL_##a)
enum { RGBA8, RGB8, R565, R4444, R5551, ALPHA8, LIGHT, LIGHT_ALPHA, ETC1, ETC2, ETC2_ALPHA, UNKNOWN };
static const Kind kinds[] = {                                    /* the first channel of the packed ones is the lowest bits */
    [RGBA8] = { GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, MAP(R, G, B, A), 4, 4 }, [RGB8] = { GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, MAP(R, G, B, 1), 3, 4 },
    [R565] = { GX2_SURFACE_FORMAT_UNORM_R5_G6_B5, MAP(B, G, R, 1), 2, 2 }, [R4444] = { GX2_SURFACE_FORMAT_UNORM_R4_G4_B4_A4, MAP(A, B, G, R), 2, 2 },
    [R5551] = { GX2_SURFACE_FORMAT_UNORM_R5_G5_B5_A1, MAP(B, G, R, A), 2, 2 }, [ALPHA8] = { GX2_SURFACE_FORMAT_UNORM_R8, MAP(0, 0, 0, R), 1, 1 },
    [LIGHT] = { GX2_SURFACE_FORMAT_UNORM_R8, MAP(R, R, R, 1), 1, 1 }, [LIGHT_ALPHA] = { GX2_SURFACE_FORMAT_UNORM_R8_G8, MAP(R, R, R, G), 2, 2 },
    [ETC1] = { GX2_SURFACE_FORMAT_UNORM_BC1, MAP(R, G, B, 1), 8, 8 }, [ETC2] = { GX2_SURFACE_FORMAT_UNORM_BC1, MAP(R, G, B, 1), 8, 8 },
    [ETC2_ALPHA] = { GX2_SURFACE_FORMAT_UNORM_BC3, MAP(R, G, B, A), 16, 16 },
};
static int kind_of(uint32_t format, uint32_t type) {
    switch (type << 16 | format) {
    case 0x14011908: return RGBA8; case 0x14011907: return RGB8; case 0x83631907: return R565; case 0x80331908: return R4444; case 0x80341908: return R5551;
    case 0x14011906: return ALPHA8; case 0x14011909: return LIGHT; case 0x1401190a: return LIGHT_ALPHA;
    }
    ONCE(32, format, type, 0, "textures of format %x, type %x are not understood", (unsigned)format, (unsigned)type);
    return UNKNOWN;
}
typedef struct {
    GX2Texture t;
    GX2Sampler s;
    GX2ColorBuffer *c;                                           /* once the game draws on it */
    uint32_t used, changed;                                      /* the last frame that needs it; a number of its own for each change */
    int kind, filled, again;                                     /* again: the sampler has to be made anew */
    int hollow;                                                  /* it has a size and no memory yet */
    uint32_t begun;                                              /* the last frame that drew on it */
    uint32_t across, down, small, large;                         /* how it repeats, and which filters */
} Tex;
static Tex *bound[16], *blank;                                   /* blank: for what is sampled without having been filled */
static uint32_t unit, changes, unpack = 4;
typedef struct { uint32_t texture; } Frame;
static Frame *frame;                                             /* what the game draws on; 0: the screen */
enum { WHERE = 1, BLEND = 2, DEPTH = 4, SIDES = 8, MASK = 16, LINE = 32, SHADERS = 64, ALL = 127 };
static uint32_t dirty = ALL;
static GX2ColorBuffer screen, *target;                           /* target: what the GPU draws on now */
static Tex *target_texture;                                      /* and the texture that it is, if it is one */
static void finished_with(Tex *x) {                              /* it was drawn on, and may be read from now on */
    if (on && x && x->c) GX2Invalidate(GX2_INVALIDATE_MODE_COLOR_BUFFER | GX2_INVALIDATE_MODE_TEXTURE, x->c->surface.image, x->c->surface.imageSize);
}

static void surface(GX2Texture *t, uint32_t w, uint32_t h, GX2SurfaceFormat format, uint32_t map, GX2TileMode tiles, GX2SurfaceUse use) {
    memset(t, 0, sizeof *t);
    t->surface.dim = GX2_SURFACE_DIM_TEXTURE_2D; t->surface.width = w; t->surface.height = h; t->surface.depth = 1; t->surface.mipLevels = 1;
    t->surface.format = format; t->surface.aa = GX2_AA_MODE1X; t->surface.use = use; t->surface.tileMode = tiles;
    t->viewNumMips = 1; t->viewNumSlices = 1; t->compMap = map;
    GX2CalcSurfaceSizeAndAlignment(&t->surface);
}
static void forget(Tex *x) {                                     /* its picture */
    if (target_texture == x) { finished_with(x); target = 0; target_texture = 0; }
    if (busy(x->used)) bury(x->t.surface.image); else free(x->t.surface.image);
    free(x->c);
    memset(&x->t, 0, sizeof x->t);
    x->c = 0; x->used = 0; x->filled = 0; x->hollow = 0; x->changed = ++changes;
    dirty |= WHERE;
}
/* The game asks for each texture twice: empty, in a format of two or four times the size, and at once again with its
 * packed picture. The empty one only takes memory if something is done with it: 32 MiB at a time were not there. */
static void hollow(Tex *x, uint32_t w, uint32_t h, int kind) {
    forget(x);
    surface(&x->t, w, h, kinds[kind].format, kinds[kind].map, GX2_TILE_MODE_TILED_1D_THIN1, GX2_SURFACE_USE_TEXTURE);
    x->kind = kind; x->hollow = 1;
}
static int solid(Tex *x) {                                       /* whether it has a picture, be it an empty one */
    if (!x->hollow) return x->t.surface.image != 0;
    if (!(x->t.surface.image = memory(x->t.surface.alignment, x->t.surface.imageSize))) return 0;
    x->hollow = 0; x->changed = ++changes;
    memset(x->t.surface.image, 0, x->t.surface.imageSize);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, x->t.surface.image, x->t.surface.imageSize);
    GX2InitTextureRegs(&x->t);
    return 1;
}
static int reserve(Tex *x, uint32_t w, uint32_t h, int kind) {
    if (x->t.surface.image && !x->c && x->kind == kind && x->t.surface.width == w && x->t.surface.height == h && !busy(x->used)) return 1;
    forget(x);
    surface(&x->t, w, h, kinds[kind].format, kinds[kind].map, GX2_TILE_MODE_TILED_1D_THIN1, GX2_SURFACE_USE_TEXTURE);
    x->kind = kind;
    x->t.surface.image = memory(x->t.surface.alignment, x->t.surface.imageSize);
    GX2InitTextureRegs(&x->t);
    return x->t.surface.image != 0;
}
static void fill(Tex *x, uint32_t left, uint32_t top, uint32_t w, uint32_t h, const uint8_t *from) {
    static uint8_t line[8192 * 4] __attribute__((aligned(32)));
    const Kind *k = &kinds[x->kind];
    const OSTime t = OSGetTime();
    GX2Surface *s = &x->t.surface;
    uint32_t rows = PACKED(x->kind) ? (s->height + 3) / 4 : s->height;
    const Tiles tiles = { s->image, s->imageSize / k->to / ((rows + 7) & ~7u), k->to };
    if (PACKED(x->kind)) {
        void (*const turn)(const uint8_t *, uint8_t *) = x->kind == ETC1 ? etc1_to_bc1 : x->kind == ETC2 ? etc2_to_bc1 : etc2_to_bc3;
        const uint32_t across = (w + 3) / 4, each = k->to;
        for (uint32_t y = 0; y < (h + 3) / 4; y++) {
            uint8_t *to = line;
            for (uint32_t b = 0; b < across; b++, to += each, from += each) {
                if ((b | y) && !memcmp(from, from - each, each)) memcpy(to, b ? to - each : line + each * (across - 1), each);   /* whole areas are empty */
                else turn(from, to);
            }
            tiles_row(&tiles, 0, y, across, line);
        }
    } else for (uint32_t y = 0, bytes = (w * k->from + unpack - 1) & -unpack; y < h; y++, from += bytes) {
        const uint8_t *row = from;
        if (x->kind == RGB8) {
            uint32_t *to = (uint32_t *)line;
            for (uint32_t p = 0; p < w; p++) to[p] = (uint32_t)from[3 * p] << 24 | from[3 * p + 1] << 16 | from[3 * p + 2] << 8 | 255;
            row = line;
        } else if (x->kind == R5551) {                           /* the GPU's one has the transparency at the other end */
            for (uint32_t p = 0; p < w; p++) {
                const uint32_t v = from[2 * p + 1] << 8 | from[2 * p], turned = v >> 1 | v << 15;
                line[2 * p] = (uint8_t)turned; line[2 * p + 1] = (uint8_t)(turned >> 8);
            }
            row = line;
        }
        tiles_row(&tiles, left, top + y, w, row);
    }
    const uint32_t lines = tiles.pitch * 8 * k->to, unit4 = PACKED(x->kind) ? 4 : 1, one = top / unit4 / 8, end = ((top + h + unit4 - 1) / unit4 + 7) / 8;   /* rows of tiles */
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, (uint8_t *)s->image + one * lines, (end - one) * lines);   /* a small piece of a large texture is only that */
    x->filled = 1;
    all.pixels += w * h / 1000; all.converting += (uint32_t)(OSGetTime() - t);
}
static void image(Tex *x, uint32_t w, uint32_t h, int kind, uint32_t pixels) {
    if (!x || kind == UNKNOWN || !w || !h || w > 8192 || h > 8192) return;
    if (!pixels) hollow(x, w, h, kind);
    else if (reserve(x, w, h, kind)) fill(x, 0, 0, w, h, PTR(uint8_t, pixels));
}
#define ON_STACK(n) ldu32(X(31) + 8 * (n))                       /* arguments from the ninth on */
I(image) {
    SEE_IMAGE
    if (X(0) != 0x0de1 || X(1)) return;                          /* no cubes, and no smaller versions */
    if (enter()) image(bound[unit], X(3), X(4), kind_of(X(6), X(7)), ON_STACK(0));
    leave();
}
I(packed_image) {
    SEE_PACKED_IMAGE
    if (X(0) != 0x0de1 || X(1)) return;
    const int kind = X(2) == 0x8d64 ? ETC1 : X(2) == 0x9274 ? ETC2 : X(2) == 0x9278 ? ETC2_ALPHA : UNKNOWN;
    if (kind == UNKNOWN) { ONCE(33, X(2), 0, 0, "compressed textures of format %x are not understood", U(2)); return; }
    if (enter()) image(bound[unit], X(3), X(4), kind, X(7));
    leave();
}
#ifndef IN_PLACE
#define IN_PLACE (256u << 10)                                     /* from here on a texture is changed where it is */
#endif
I(piece) {
    SEE_PIECE;
    Tex *x = bound[unit];
    const uint32_t left = X(2), top = X(3), w = X(4), h = X(5), from = ON_STACK(0);
    if (X(0) != 0x0de1 || X(1) || !x || !(x->t.surface.image || x->hollow) || !from || !w || !h) return;
    if (left > x->t.surface.width || w > x->t.surface.width - left || top > x->t.surface.height || h > x->t.surface.height - top) return;
    if (x->c || PACKED(x->kind) || kind_of(X(6), X(7)) != x->kind) { ONCE(34, x->kind, X(6), X(7), "a piece that does not fit its texture (%d)", x->kind); return; }
    if (!enter() || !solid(x)) { leave(); return; }
    if (busy(x->used)) {                                         /* what was already drawn needs the old picture: a copy, or for a large one, which takes longer to copy and may not fit, wait for the GPU */
        const uint32_t size = x->t.surface.imageSize;
        void *copy = size <= IN_PLACE ? memalign(x->t.surface.alignment < 256 ? 256 : x->t.surface.alignment, size) : 0;
        if (copy) {
            memcpy(copy, x->t.surface.image, size);
            GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, copy, size);
            bury(x->t.surface.image);
            x->t.surface.image = copy;
            GX2InitTextureRegs(&x->t);
        } else GX2DrawDone();
        x->used = 0; x->changed = ++changes;
    }
    fill(x, left, top, w, h, PTR(uint8_t, from));
    leave();
}
I(active) { unit = (X(0) - 0x84c0) & 15; }
I(bind_texture) { if (X(0) == 0x0de1) bound[unit] = get(X(1), TEXTURE); }
I(parameter) {
    SEE_PARAMETER;
    Tex *x = X(0) == 0x0de1 ? bound[unit] : 0;
    if (!x) return;
    switch (X(1)) { case 0x2800: x->large = X(2); break; case 0x2801: x->small = X(2); break; case 0x2802: x->across = X(2); break; case 0x2803: x->down = X(2); break; default: return; }
    x->again = 1;
}
static void sampler(Tex *x) {
#define EDGE(v) ((v) == 0x812f ? GX2_TEX_CLAMP_MODE_CLAMP : (v) == 0x8370 ? GX2_TEX_CLAMP_MODE_MIRROR : GX2_TEX_CLAMP_MODE_WRAP)
    GX2InitSampler(&x->s, GX2_TEX_CLAMP_MODE_CLAMP, GX2_TEX_XY_FILTER_MODE_LINEAR);
    GX2InitSamplerClamping(&x->s, EDGE(x->across), EDGE(x->down), GX2_TEX_CLAMP_MODE_CLAMP);
    GX2InitSamplerXYFilter(&x->s, x->large == 0x2600 ? GX2_TEX_XY_FILTER_MODE_POINT : GX2_TEX_XY_FILTER_MODE_LINEAR, x->small & 1 ? GX2_TEX_XY_FILTER_MODE_LINEAR : GX2_TEX_XY_FILTER_MODE_POINT, GX2_TEX_ANISO_RATIO_NONE);
    x->again = 0; x->changed = ++changes;
}
static Tex *texture_defaults(Tex *x) { if (x) { x->small = 0x2702; x->large = 0x2601; x->across = x->down = 0x2901; x->again = 1; } return x; }

/* ---- shaders and programs. A pair is one block of memory, which is also how it is kept in the card */
typedef struct { GX2VertexShader v; GX2PixelShader p; } Pair;
typedef struct { char *text; int pixel, users, over; } Shader;
typedef struct { int at[2], sampler; } Variable;                 /* its first number in the constants of each shader, or -1 */
typedef struct Fetch { struct Fetch *next; uint32_t n; GX2AttribStream streams[16]; GX2FetchShader f; } Fetch;
typedef struct { char *name; uint32_t index; } Named;
typedef struct {
    Shader *shader[2];
    Named *named; uint32_t named_n;                              /* what glBindAttribLocation said */
    Pair *pair;
    Variable *variables; uint32_t variables_n;
    uint32_t *constants[2], size[2];                             /* the values of its variables, in numbers of 32 bits */
    int stale[2], flip, flipped;                                 /* flip: where SHADER_FLIP is; flipped: which value it has */
    uint8_t units[16];                                           /* the unit that each sampler reads */
    int8_t arrays[16];                                           /* the array that each attribute reads */
    Fetch *fetches;
} Program;
static Program *using, *given;                                   /* what the game wants, and what the GPU has */
static char kept_path[300];
static struct { uint64_t key; uint8_t *image; uint32_t size; } *kept;   /* what pvz2/shaders.bin has */
static uint32_t kept_n, kept_room;
typedef struct { uint32_t mark, size; uint64_t key; } Record;
#define MARK 0x47583031                                          /* changes if Pair or the way of making it does */

static void move(void **p, uintptr_t by) { if (*p) *p = (char *)*p + by; }
#define MOVE(p) move((void **)&(p), by)
static Pair *settle(const uint8_t *image, uint32_t size) {       /* an image has offsets from its start instead of addresses */
    Pair *a = memory(GX2_SHADER_PROGRAM_ALIGNMENT, size);
    if (!a) return 0;
    memcpy(a, image, size);
    const uintptr_t by = (uintptr_t)a;
    MOVE(a->v.program); MOVE(a->v.attribVars); MOVE(a->v.uniformVars); MOVE(a->v.loopVars); MOVE(a->p.program); MOVE(a->p.uniformVars); MOVE(a->p.samplerVars); MOVE(a->p.loopVars);
    for (uint32_t k = 0; k < a->v.attribVarCount; k++) MOVE(a->v.attribVars[k].name);
    for (uint32_t k = 0; k < a->v.uniformVarCount; k++) MOVE(a->v.uniformVars[k].name);
    for (uint32_t k = 0; k < a->p.uniformVarCount; k++) MOVE(a->p.uniformVars[k].name);
    for (uint32_t k = 0; k < a->p.samplerVarCount; k++) MOVE(a->p.samplerVars[k].name);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, a, size);
    return a;
}
static uint8_t *flatten(const GX2VertexShader *v, const GX2PixelShader *p, uint32_t *size) {
    uint8_t *to = 0;
    for (int copy = 0; copy < 2; copy++) {                       /* first to know how large it is */
        uint32_t at = sizeof(Pair);
        Pair *a = (Pair *)to;
#define PUT(from, bytes, align) ({ at = (at + (align) - 1) & -(align); uint32_t was = at, n = (bytes); if (copy && n) memcpy(to + was, from, n); at += n; was; })
#define LIST(s, list, count) do { const uint32_t o = PUT(s->list, s->count * sizeof *s->list, 4); if (copy) { a->WHICH.list = (void *)(uintptr_t)(s->count ? o : 0); a->WHICH.count = s->count; } } while (0)
#define NAMES(s, list, count) for (uint32_t k = 0; k < s->count; k++) { const uint32_t o = PUT(s->list[k].name, (uint32_t)strlen(s->list[k].name) + 1, 1); if (copy) ((__typeof__(s->list))(to + (uintptr_t)a->WHICH.list))[k].name = (void *)(uintptr_t)o; }
        if (copy) { memset(to, 0, at); a->v.regs = v->regs; a->v.mode = v->mode; a->v.size = v->size; a->p.regs = p->regs; a->p.mode = p->mode; a->p.size = p->size; }
#define WHICH v
        LIST(v, attribVars, attribVarCount); LIST(v, uniformVars, uniformVarCount); LIST(v, loopVars, loopVarCount);
        NAMES(v, attribVars, attribVarCount) NAMES(v, uniformVars, uniformVarCount)
#undef WHICH
#define WHICH p
        LIST(p, uniformVars, uniformVarCount); LIST(p, samplerVars, samplerVarCount); LIST(p, loopVars, loopVarCount);
        NAMES(p, uniformVars, uniformVarCount) NAMES(p, samplerVars, samplerVarCount)
#undef WHICH
        const uint32_t vertex = PUT(v->program, v->size, GX2_SHADER_PROGRAM_ALIGNMENT), pixel = PUT(p->program, p->size, GX2_SHADER_PROGRAM_ALIGNMENT);
        if (copy) { a->v.program = (void *)(uintptr_t)vertex; a->p.program = (void *)(uintptr_t)pixel; }
        else if (!(to = malloc(*size = at))) return 0;
    }
    return to;
}
static void keep(uint64_t key, uint8_t *image, uint32_t size) {
    if (kept_n == kept_room) {
        void *more = realloc(kept, (kept_room + 64) * sizeof *kept);
        if (!more) return;
        kept = more; kept_room += 64;
    }
    kept[kept_n].key = key; kept[kept_n].image = image; kept[kept_n++].size = size;
}
static void read_kept(void) {
    snprintf(kept_path, sizeof kept_path, "%s/shaders.bin", guest_root);
    FILE *f = fopen(kept_path, "rb");
    Record r = { 0, 0, 0 };
    int good = 1;
    while (f && fread(&r, sizeof r, 1, f)) {
        uint8_t *image = r.mark == MARK && r.size < 1u << 20 ? malloc(r.size) : 0;
        if (!image || fread(image, r.size, 1, f) != 1) { free(image); good = 0; break; }
        keep(r.key, image, r.size);
    }
    if (f) fclose(f);
    if (!good) { remove(kept_path); kept_n = 0; }                /* from another version, or cut short */
    if (kept_n) host_sayf("gl: %u pairs of shaders are ready", (unsigned)kept_n);
}
/* Every vertex shader has one variable that shader_texts adds. In an emulator that is still translating the compiler to its
 * own processor's code, for a second or two, programs come out with nothing in them now and then: they are made again. */
static int whole(const GX2VertexShader *v) {
    for (uint32_t k = 0; k < v->uniformVarCount; k++) if (!strcmp(v->uniformVars[k].name, SHADER_FLIP)) return 1;
    return 0;
}
static Pair *compile(const char *vertex, const char *pixel) {
    char *text[2], log[1500] = "";
    const char *wrong;
    if (!shader_texts(vertex, pixel, text, &wrong)) return 0;
    if (wrong) host_sayf("gl: shaders: %s is not understood", wrong);
    uint64_t key = 14695981039346656037ull;
    for (int k = 0; k < 2; k++) for (const char *s = text[k];; s++) { key = (key ^ (uint8_t)*s) * 1099511628211ull; if (!*s) break; }
    Pair *a = 0;
    uint32_t k = 0;
    while (k < kept_n && kept[k].key != key) k++;
    if (k == kept_n) {
        static int ready;
        const OSTime t = OSGetTime();
        GX2VertexShader *v = 0; GX2PixelShader *p = 0;
        if (!ready) InitGLSLCompiler(), ready = 1;
        GX2ShaderMode mode;
        int good = 0, empty = -1;
        do {
            if (++empty) { FreeShaders(v, p); v = 0; p = 0; OSSleepTicks(OSMillisecondsToTicks(20)); }
            mode = CompileShaderPair(text[0], text[1], GLSL_COMPILE_REGISTER, &v, &p, log, sizeof log, GLSL_COMPILER_FLAG_NONE);
            good = mode == GX2_SHADER_MODE_UNIFORM_REGISTER && v && p;
        } while (good && !whole(v) && empty < 150);
        if (empty) host_sayf("gl: shaders came out empty %d times", empty);
        if (good) {
            uint32_t size;
            uint8_t *image = flatten(v, p, &size);
            FILE *f = image && whole(v) ? fopen(kept_path, "ab") : 0;
            if (f) { const Record r = { MARK, size, key }; if (fwrite(&r, sizeof r, 1, f)) fwrite(image, size, 1, f); fclose(f); }
            if (image) keep(key, image, size);
            host_sayf("gl: shaders compiled in %u ms%s%s", ms(OSGetTime() - t), *log ? ": " : "", log);
        } else { host_sayf("gl: THESE SHADERS CANNOT BE COMPILED: %s", log); host_say(text[0]); host_say(text[1]); }
        FreeShaders(v, p);
    }
    if (k < kept_n) a = settle(kept[k].image, kept[k].size);
    free(text[0]); free(text[1]);
    return a;
}

static uint32_t span(const GX2UniformVar *u) {                   /* where it ends */
    const int t = u->type;
    return u->offset + 4 * u->count * (t < GX2_SHADER_VAR_TYPE_FLOAT2X2 ? 1 : t < GX2_SHADER_VAR_TYPE_FLOAT3X2 ? 2 : t < GX2_SHADER_VAR_TYPE_FLOAT4X2 ? 3 : 4);
}
static int find_uniform(const GX2UniformVar *u, uint32_t n, const char *s) {
    for (uint32_t k = 0; k < n; k++) if (!strcmp(u[k].name, s)) return (int)u[k].offset;
    return -1;
}
static void unlink_program(Program *p) {
    if (given == p) given = 0;
    bury(p->pair);
    for (Fetch *f; (f = p->fetches);) { p->fetches = f->next; bury(f->f.program); free(f); }
    free(p->constants[0]); free(p->constants[1]); free(p->variables);
    p->pair = 0; p->constants[0] = p->constants[1] = 0; p->variables = 0; p->variables_n = 0;
}
I(link) {
    Program *p = get(X(0), PROGRAM);
    if (!p || !p->shader[0] || !p->shader[1] || !p->shader[0]->text || !p->shader[1]->text) return;
    if (!enter()) { leave(); return; }
    unlink_program(p);
    Pair *a = p->pair = compile(p->shader[0]->text, p->shader[1]->text);
    if (a) {
        uint32_t size[2] = { 4, 4 };
        for (uint32_t k = 0; k < a->v.uniformVarCount; k++) if (span(&a->v.uniformVars[k]) > size[0]) size[0] = span(&a->v.uniformVars[k]);
        for (uint32_t k = 0; k < a->p.uniformVarCount; k++) if (span(&a->p.uniformVars[k]) > size[1]) size[1] = span(&a->p.uniformVars[k]);
        for (int k = 0; k < 2; k++) { p->size[k] = size[k] < 1024 ? size[k] : 1024; p->constants[k] = calloc(p->size[k], 4); p->stale[k] = 1; }
        p->flip = find_uniform(a->v.uniformVars, a->v.uniformVarCount, SHADER_FLIP); p->flipped = -1;
        uint32_t taken = 0;
        for (uint32_t k = 0; k < a->v.attribVarCount && k < 16; k++) {
            char other[100];
            p->arrays[k] = -1;
            for (uint32_t n = 0; n < p->named_n; n++) if (!strcmp(shader_name(p->named[n].name, other), a->v.attribVars[k].name)) p->arrays[k] = (int8_t)p->named[n].index;
            if (p->arrays[k] >= 0) taken |= 1u << p->arrays[k];
        }
        for (uint32_t k = 0; k < a->v.attribVarCount && k < 16; k++) if (p->arrays[k] < 0) {
            uint32_t n = 0;
            while (taken >> n & 1) n++;
            taken |= 1u << n; p->arrays[k] = (int8_t)(n & 15);
            ONCE(35, sum(a->v.attribVars[k].name, (uint32_t)strlen(a->v.attribVars[k].name)), 0, 0, "attribute %s was given no number", a->v.attribVars[k].name);
        }
        if (!p->constants[0] || !p->constants[1] || a->v.attribVarCount > 16 || a->p.samplerVarCount > 16) { bury(a); p->pair = 0; }
    }
    leave();
}
I(uniform) {
    SEE_UNIFORM;
    Program *p = get(X(0), PROGRAM);
    char other[100];
    const char *s = shader_name(S(1), other);
    Variable v = { { -1, -1 }, -1 };
    if (!p || !p->pair) { RETI(-1); return; }
    v.at[0] = find_uniform(p->pair->v.uniformVars, p->pair->v.uniformVarCount, s);
    v.at[1] = find_uniform(p->pair->p.uniformVars, p->pair->p.uniformVarCount, s);
    for (uint32_t k = 0; k < p->pair->p.samplerVarCount; k++) if (!strcmp(p->pair->p.samplerVars[k].name, s)) v.sampler = (int)k;
    if (v.at[0] < 0 && v.at[1] < 0 && v.sampler < 0) { RETI(-1); return; }
    for (uint32_t k = 0; k < p->variables_n; k++) if (!memcmp(&p->variables[k], &v, sizeof v)) { RET(k); return; }
    Variable *more = realloc(p->variables, (p->variables_n + 1) * sizeof v);
    if (!more) { RETI(-1); return; }
    p->variables = more; more[p->variables_n] = v;
    RET(p->variables_n++);
}
static void set(uint32_t which, uint32_t from, uint32_t n) {     /* n numbers of the game's memory */
    Program *p = using;
    if (!p || !p->pair || which >= p->variables_n) return;       /* also for the place of what does not exist, -1 */
    for (int k = 0; k < 2; k++) {
        const int at = p->variables[which].at[k];
        if (at < 0) continue;
        for (uint32_t i = 0; i < n && at + i < p->size[k]; i++) p->constants[k][at + i] = ldu32(from + 4 * i);
        p->stale[k] = 1;
    }
}
I(vectors) { SEE_VECTORS; set(X(0), X(2), 4 * X(1)); }
I(matrices) { SEE_MATRICES; set(X(0), X(3), 16 * X(1)); }
I(number) {
    Program *p = using;
    if (!p || !p->pair || X(0) >= p->variables_n) return;
    const Variable *v = &p->variables[X(0)];
    if (v->sampler >= 0) p->units[v->sampler] = X(1) & 15;
    for (int k = 0; k < 2; k++) if (v->at[k] >= 0) { p->constants[k][v->at[k]] = X(1); p->stale[k] = 1; }
}
I(create_shader) { const uint32_t n = name(SHADER, sizeof(Shader)); if (n) ((Shader *)things[n].p)->pixel = X(0) == 0x8b30; RET(n); }
I(create_program) { RET(name(PROGRAM, sizeof(Program))); }
static void put_down(Shader *s) { if (s && s->over && !s->users) { free(s->text); free(s); } }
I(shader_source) { Shader *s = get(X(0), SHADER); char *t = shader_source(c); if (s) { free(s->text); s->text = t; } else free(t); }
I(attach) {
    Program *p = get(X(0), PROGRAM); Shader *s = get(X(1), SHADER);
    if (!p || !s || p->shader[s->pixel] == s) return;
    if (p->shader[s->pixel]) { p->shader[s->pixel]->users--; put_down(p->shader[s->pixel]); }
    p->shader[s->pixel] = s; s->users++;
}
I(attribute) {
    SEE_ATTRIBUTE;
    Program *p = get(X(0), PROGRAM);
    if (!p || X(1) > 15) return;
    for (uint32_t k = 0; k < p->named_n; k++) if (!strcmp(p->named[k].name, S(2))) { p->named[k].index = X(1); return; }
    Named *more = realloc(p->named, (p->named_n + 1) * sizeof *more);
    if (!more) return;
    p->named = more;
    if ((more[p->named_n].name = strdup(S(2)))) more[p->named_n++].index = X(1);
}
I(delete_shader) { Shader *s = get(X(0), SHADER); if (s) { things[X(0)].kind = NOTHING; s->over = 1; put_down(s); } }
I(delete_program) {
    Program *p = get(X(0), PROGRAM);
    if (!p) return;
    enter();
    things[X(0)].kind = NOTHING;
    if (using == p) using = 0;
    unlink_program(p);
    leave();
    for (int k = 0; k < 2; k++) if (p->shader[k]) { p->shader[k]->users--; put_down(p->shader[k]); }
    for (uint32_t k = 0; k < p->named_n; k++) free(p->named[k].name);
    free(p->named); free(p);
}
I(use) { using = get(X(0), PROGRAM); }
I(status) {
    uint32_t v = 0;
    if (X(1) == 0x8b81 || X(1) == 0x8b82) v = 1;                 /* compiled, linked: what cannot be drawn is told in the log instead */
    stu32(X(2), v);
}
I(no_log) { if (X(2)) stu32(X(2), 0); if (X(1) && X(3)) stu8(X(3), 0); }
I(is_shader) { RET(get(X(0), SHADER) != 0); }
I(is_program) { RET(get(X(0), PROGRAM) != 0); }
I(is_texture) { RET(get(X(0), TEXTURE) != 0); }

/* ---- what is drawn on */
static GX2DepthBuffer depth;
static GX2ContextState *state;
static struct { int x, y, w, h; } view = { 0, 0, WIDTH, HEIGHT }, cut = { 0, 0, WIDTH, HEIGHT };
static float range[2] = { 0, 1 }, wipe_color[4], wipe_depth = 1, line_width = 1;
static uint32_t cutting, blending, testing, culling, writing = 1, mask = 15, blend_from = 1, blend_to, deeper = 0x201, hidden = 0x405, front = 0x901;

static GX2ColorBuffer *as_target(Tex *x) {                       /* the GPU can only draw on some of the ways of laying out a texture */
    if (x->c) return x->c;
    if (!x->t.surface.image && !x->hollow) return 0;
    GX2ColorBuffer *b = calloc(1, sizeof *b);
    if (!b) return 0;
    GX2Texture t, old = x->t;
    const int clear = x->kind == RGBA8 || x->kind == R4444 || x->kind == R5551;   /* whether it has transparency */
    surface(&t, old.surface.width, old.surface.height, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, clear ? MAP(R, G, B, A) : MAP(R, G, B, 1), GX2_TILE_MODE_DEFAULT, GX2_SURFACE_USE_TEXTURE | GX2_SURFACE_USE_COLOR_BUFFER);
    if (!(t.surface.image = memory(t.surface.alignment, t.surface.imageSize))) { free(b); return 0; }
    memset(t.surface.image, 0, t.surface.imageSize);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, t.surface.image, t.surface.imageSize);
    GX2InitTextureRegs(&t);
    b->surface = t.surface; b->viewNumSlices = 1;
    GX2InitColorBufferRegs(b);
    if (x->filled && (x->kind == RGBA8 || x->kind == RGB8)) {
        GX2CopySurface(&old.surface, 0, 0, &t.surface, 0, 0);
        GX2SetContextState(state);
        GX2Invalidate(GX2_INVALIDATE_MODE_COLOR_BUFFER | GX2_INVALIDATE_MODE_TEXTURE, t.surface.image, t.surface.imageSize);
    }
    bury(old.surface.image);
    x->t = t; x->c = b; x->hollow = 0; x->used = now; x->changed = ++changes;
    return b;
}
/* The first row of a texture is the lowest one for OpenGL, and the top one for the GPU: on a texture everything is drawn upside down. */
static int where(void) {                                         /* 0: nothing would be seen */
    static int seen_any = 1;
    if (!(dirty & WHERE)) return seen_any;
    Tex *x = frame ? get(frame->texture, TEXTURE) : 0;
    GX2ColorBuffer *b = !frame ? &screen : x ? as_target(x) : 0;
    if (b != target) {
        finished_with(target_texture);
        if ((target != &screen) != (b != &screen)) dirty |= DEPTH | SIDES;
        target = b; target_texture = b == &screen ? 0 : x;
        if (b) GX2SetColorBuffer(b, GX2_RENDER_TARGET_0);
    }
    if (!b) return seen_any = 0;
    const int w = (int)b->surface.width, h = (int)b->surface.height, down = b != &screen;
    int x0 = 0, y0 = 0, x1 = w, y1 = h;
    if (cutting) {
        if (cut.x > x0) x0 = cut.x;
        if (cut.y > y0) y0 = cut.y;
        if (cut.w < x1 - cut.x) x1 = cut.x + cut.w;
        if (cut.h < y1 - cut.y) y1 = cut.y + cut.h;
    }
    dirty &= ~WHERE;
    if (x1 <= x0 || y1 <= y0 || view.w <= 0 || view.h <= 0) return seen_any = 0;
    GX2SetScissor((uint32_t)x0, (uint32_t)(down ? y0 : h - y1), (uint32_t)(x1 - x0), (uint32_t)(y1 - y0));
    GX2SetViewport((float)view.x, (float)(down ? view.y : h - view.y - view.h), (float)view.w, (float)view.h, range[0], range[1]);
    return seen_any = 1;
}
I(bind_frame) { Frame *f = get(X(1), FRAME); if (f != frame) { frame = f; dirty |= WHERE; } }
I(target) {
    SEE_TARGET;
    if (!frame || X(1) != 0x8ce0) return;                        /* only colors */
    frame->texture = X(3);
    dirty |= WHERE;
}
I(viewport) { SEE_VIEWPORT; view.x = (int)X(0); view.y = (int)X(1); view.w = (int)X(2); view.h = (int)X(3); dirty |= WHERE; }
I(scissor) { cut.x = (int)X(0); cut.y = (int)X(1); cut.w = (int)X(2); cut.h = (int)X(3); dirty |= WHERE; }
I(depth_range) { range[0] = c->f[0].s; range[1] = c->f[1].s; dirty |= WHERE; }

/* ---- how it is drawn */
static void able(uint32_t what, uint32_t yes) {
    switch (what) {
    case 0x0be2: blending = yes; dirty |= BLEND; break;
    case 0x0b71: testing = yes; dirty |= DEPTH; break;
    case 0x0b44: culling = yes; dirty |= SIDES; break;
    case 0x0c11: cutting = yes; dirty |= WHERE; break;
    }
}
I(enable) { SEE_ENABLE; able(X(0), 1); }
I(disable) { able(X(0), 0); }
I(blend) { SEE_BLEND; if (blend_from != X(0) || blend_to != X(1)) { blend_from = X(0); blend_to = X(1); dirty |= BLEND; } }
I(depth) { SEE_DEPTH; deeper = X(0); dirty |= DEPTH; }
I(depth_mask) { writing = X(0) & 255; dirty |= DEPTH; }
I(cull) { SEE_CULL; hidden = X(0); dirty |= SIDES; }
I(front) { SEE_FRONT; front = X(0); dirty |= SIDES; }
I(color_mask) { SEE_COLOR_MASK; mask = COLOR_MASK; dirty |= MASK; }
I(line_width) { line_width = c->f[0].s; dirty |= LINE; }
I(store) { SEE_STORE; if (X(0) == 0x0cf5) unpack = X(1) & 15 ? X(1) & 15 : 4; }
I(clear_color) { for (int k = 0; k < 4; k++) wipe_color[k] = c->f[k].s; }
I(clear_depth) { wipe_depth = c->f[0].s; }
static GX2BlendMode factor(uint32_t v) {
    switch (v) {
    case 0: return GX2_BLEND_MODE_ZERO; case 1: return GX2_BLEND_MODE_ONE;
    case 0x300: return GX2_BLEND_MODE_SRC_COLOR; case 0x301: return GX2_BLEND_MODE_INV_SRC_COLOR; case 0x302: return GX2_BLEND_MODE_SRC_ALPHA; case 0x303: return GX2_BLEND_MODE_INV_SRC_ALPHA;
    case 0x304: return GX2_BLEND_MODE_DST_ALPHA; case 0x305: return GX2_BLEND_MODE_INV_DST_ALPHA; case 0x306: return GX2_BLEND_MODE_DST_COLOR; case 0x307: return GX2_BLEND_MODE_INV_DST_COLOR;
    case 0x308: return GX2_BLEND_MODE_SRC_ALPHA_SAT;
    }
    return GX2_BLEND_MODE_ONE;
}
static void channels(uint32_t m) {                               /* red is the highest bit of m */
    const GX2ChannelMask v = (GX2ChannelMask)((m >> 3 & 1) | (m >> 1 & 2) | (m << 1 & 4) | (m << 3 & 8));
    GX2SetTargetChannelMasks(v, 0, 0, 0, 0, 0, 0, 0);
}
static void apply(void) {
    const int texture = target != &screen;
    if (dirty & BLEND) {
        GX2SetColorControl(GX2_LOGIC_OP_COPY, blending ? 1 : 0, FALSE, TRUE);
        if (blending) GX2SetBlendControl(GX2_RENDER_TARGET_0, factor(blend_from), factor(blend_to), GX2_BLEND_COMBINE_MODE_ADD, FALSE, GX2_BLEND_MODE_ONE, GX2_BLEND_MODE_ZERO, GX2_BLEND_COMBINE_MODE_ADD);
    }
    if (dirty & DEPTH) {                                         /* OpenGL's functions are in the same order; a texture has no depths */
        const BOOL test = testing && !texture;
        GX2SetDepthOnlyControl(test, test && writing, test ? (GX2CompareFunction)(deeper & 7) : GX2_COMPARE_FUNC_ALWAYS);
    }
    if (dirty & SIDES) GX2SetCullOnlyControl((front == 0x901) != texture ? GX2_FRONT_FACE_CCW : GX2_FRONT_FACE_CW, culling && hidden != 0x405, culling && hidden != 0x404);
    if (dirty & MASK) channels(mask);
    if (dirty & LINE) GX2SetLineWidth(line_width);
    dirty &= WHERE | SHADERS;
}

/* ---- vertices */
static struct { uint32_t at, stride, format, map; uint16_t bytes; uint8_t on, known, halves; } arrays[16];   /* halves: numbers of 16 bits */
static uint32_t *origin;                                         /* 0, 0, 0, 1: what an attribute without an array is */
I(pointer) {
    SEE_POINTER;
    if (X(0) > 15) return;
    static const uint8_t types[3][4] = {                         /* of 8, 16 and 32 bits; three small ones are read as four */
        { GX2_ATTRIB_TYPE_8, GX2_ATTRIB_TYPE_8_8, GX2_ATTRIB_TYPE_8_8_8_8, GX2_ATTRIB_TYPE_8_8_8_8 },
        { GX2_ATTRIB_TYPE_16, GX2_ATTRIB_TYPE_16_16, GX2_ATTRIB_TYPE_16_16_16_16, GX2_ATTRIB_TYPE_16_16_16_16 },
        { GX2_ATTRIB_TYPE_32_FLOAT, GX2_ATTRIB_TYPE_32_32_FLOAT, GX2_ATTRIB_TYPE_32_32_32_FLOAT, GX2_ATTRIB_TYPE_32_32_32_32_FLOAT } };
    static const uint32_t maps[4] = { MAP(X, 0, 0, 1), MAP(X, Y, 0, 1), MAP(X, Y, Z, 1), MAP(X, Y, Z, W) };
    const uint32_t n = (X(1) - 1) & 3, wide = X(2) == 0x1406 ? 2 : X(2) >= 0x1402 && X(2) <= 0x1403 ? 1 : 0;
    __typeof__(arrays[0]) *a = &arrays[X(0)];
    a->known = X(2) == 0x1406 || (X(2) >= 0x1400 && X(2) <= 0x1403);
    if (!a->known) ONCE(36, X(2), 0, 0, "vertices of type %x are not understood", U(2));
    a->bytes = (uint16_t)((n + 1) << wide); a->halves = wide == 1;
    a->at = X(5); a->stride = X(4) ? X(4) : a->bytes; a->map = maps[n];
    a->format = types[wide][n] | (wide == 2 ? GX2_ATTRIB_FLAG_SCALED : (X(3) & 255 ? 0 : GX2_ATTRIB_FLAG_SCALED) | (X(2) & 1 ? 0 : GX2_ATTRIB_FLAG_SIGNED));
}
I(array_on) { if (X(0) < 16) arrays[X(0)].on = 1; }
I(array_off) { if (X(0) < 16) arrays[X(0)].on = 0; }

static const GX2FetchShader *fetch(Program *p, const GX2AttribStream *streams, uint32_t n) {
    for (Fetch **q = &p->fetches; *q; q = &(*q)->next) if (!memcmp((*q)->streams, streams, n * sizeof *streams)) {
        Fetch *f = *q;
        *q = f->next; f->next = p->fetches; p->fetches = f;
        return &f->f;
    }
    Fetch *f = calloc(1, sizeof *f);
    const uint32_t size = GX2CalcFetchShaderSizeEx(n, GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
    void *program = f ? memory(GX2_SHADER_PROGRAM_ALIGNMENT, size) : 0;
    if (!program) { free(f); return 0; }
    memcpy(f->streams, streams, n * sizeof *streams);
    GX2InitFetchShaderEx(&f->f, program, n, streams, GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, program, size);
    f->next = p->fetches; p->fetches = f;
    return &f->f;
}
/* The arrays are in the game's memory, which it changes as soon as glDrawArrays returns: they are copied. The bytes of
 * each number are already in the order that the GPU prefers; those of 16 bits are turned round all the same, because an
 * emulator only understands the other order. */
static const GX2FetchShader *feed(Program *p, uint32_t first, uint32_t count) {
    const GX2VertexShader *v = &p->pair->v;
    const uint32_t n = v->attribVarCount;
    struct { uint32_t low, high, stride; } blocks[16];           /* arrays that are mixed with each other travel together */
    GX2AttribStream streams[16];
    uint32_t used = 0, in[16];
    int odd = 0;
    memset(streams, 0, n * sizeof *streams);
    for (uint32_t k = 0; k < n; k++) {
        const __typeof__(arrays[0]) *a = &arrays[(int)p->arrays[k]];
        in[k] = ~0u;
        if (!a->on) continue;
        if (!a->known || !a->at) return 0;
        const uint32_t end = a->at + a->bytes;
        uint32_t b = 0;
        for (; b < used; b++) {
            const uint32_t low = a->at < blocks[b].low ? a->at : blocks[b].low, high = end > blocks[b].high ? end : blocks[b].high;
            if (blocks[b].stride == a->stride && high - low <= a->stride) { blocks[b].low = low; blocks[b].high = high; break; }
        }
        if (b == used) { blocks[b].low = a->at; blocks[b].high = end; blocks[used++].stride = a->stride; }
        in[k] = b;
    }
    for (uint32_t k = 0; k < n; k++) if (in[k] != ~0u) odd |= ((arrays[(int)p->arrays[k]].at - blocks[in[k]].low) & 3) | arrays[(int)p->arrays[k]].halves;
    for (uint32_t b = 0; b < used; b++) odd |= blocks[b].stride & 3;
    uint32_t need = 0;                                           /* all at once: the room that is left may not be enough */
    for (uint32_t k = 0; k < n && odd; k++) if (in[k] != ~0u) need += APART(((arrays[(int)p->arrays[k]].bytes + 3u) & ~3u) * count);
    for (uint32_t b = 0; b < used && !odd; b++) need += APART(count * blocks[b].stride + 24);
    uint8_t *to = need ? room(need) : 0;
    if (need && !to) return 0;
    for (uint32_t k = 0; k < n; k++) {
        const __typeof__(arrays[0]) *a = &arrays[(int)p->arrays[k]];
        GX2AttribStream *s = &streams[k];
        s->location = v->attribVars[k].location; s->type = GX2_ATTRIB_INDEX_PER_VERTEX; s->endianSwap = GX2_ENDIAN_SWAP_NONE;
        if (in[k] == ~0u) { s->buffer = 15; s->format = GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32; s->mask = MAP(X, Y, Z, W); s->endianSwap = GX2_ENDIAN_SWAP_8_IN_32; continue; }
        s->buffer = odd ? k : in[k]; s->offset = odd ? 0 : a->at - blocks[in[k]].low; s->format = a->format; s->mask = a->map;
        if (odd) {                                               /* the GPU wants every array at a multiple of four */
            const uint32_t each = (a->bytes + 3u) & ~3u;
            for (uint32_t i = 0; i < count; i++) {
                const uint8_t *from = PTR(uint8_t, a->at + (first + i) * a->stride);
                if (!a->halves) memcpy(to + i * each, from, a->bytes);
                else for (uint32_t b = 0; b < a->bytes; b++) to[i * each + b] = from[b ^ 1];
            }
            if (a->halves) s->endianSwap = GX2_ENDIAN_SWAP_8_IN_16;
            DCFlushRange(to, each * count);
            GX2SetAttribBuffer(k, each * count, each, to);
            to += APART(each * count);
        }
    }
    for (uint32_t b = 0; b < used && !odd; b++) {
        const uint32_t bytes = (count - 1) * blocks[b].stride + (blocks[b].high - blocks[b].low);
        memcpy(to, PTR(uint8_t, blocks[b].low + first * blocks[b].stride), bytes);
        DCFlushRange(to, bytes);
        GX2SetAttribBuffer(b, bytes + 8, blocks[b].stride, to);  /* three small numbers are read as four */
        to += APART(count * blocks[b].stride + 24);
    }
    GX2SetAttribBuffer(15, 16, 0, origin);
    return fetch(p, streams, n);
}

static uint32_t given_textures[16];                              /* by their "changed" */
/* ---- one whole frame in the log, when somebody asks for it */
static char *notes;
static uint32_t notes_used, notes_draws;
static volatile int notes_wanted;
#define NOTES (96u << 10)
static void note(const char *fmt, ...) {
    va_list v;
    if (notes_used + 1 >= NOTES) return;
    va_start(v, fmt);
    const int n = vsnprintf(notes + notes_used, NOTES - notes_used, fmt, v);
    va_end(v);
    notes_used = n < 0 ? notes_used : notes_used + (uint32_t)n < NOTES ? notes_used + (uint32_t)n : NOTES - 1;
}
static void note_where(const char *what) {
    const Tex *x = frame ? get(frame->texture, TEXTURE) : 0;
    note("%u %s on ", (unsigned)++notes_draws, what);
    if (frame) note("texture %u (%ux%u)", (unsigned)frame->texture, x ? (unsigned)x->t.surface.width : 0, x ? (unsigned)x->t.surface.height : 0); else note("the screen");
    note(", view %d %d %d %d", view.x, view.y, view.w, view.h);
    if (cutting) note(", cut %d %d %d %d", cut.x, cut.y, cut.w, cut.h);
    if (mask != 15) note(", mask %x", (unsigned)mask);
}
static void note_draw(uint32_t mode, uint32_t first, uint32_t count) {
    note_where("draw");
    if (blending) note(", blend %x %x", (unsigned)blend_from, (unsigned)blend_to);
    if (testing) note(", depth %x %u", (unsigned)deeper, (unsigned)writing);
    if (culling) note(", cull %x %x", (unsigned)hidden, (unsigned)front);
    note(", mode %u of %u", (unsigned)mode, (unsigned)count);
    if (!using || !using->pair) { note(", NO PROGRAM\n"); return; }
    for (uint32_t k = 0; k < using->pair->p.samplerVarCount; k++) {
        const Tex *x = bound[using->units[k]];
        uint32_t n = 1;
        while (n < things_n && !(things[n].kind == TEXTURE && things[n].p == x)) n++;
        if (!x || !(x->t.surface.image || x->hollow)) note(x && x->t.surface.width ? ", NO MEMORY" : ", NO TEXTURE"); else note(", texture %u %ux%u kind %d%s", (unsigned)n, (unsigned)x->t.surface.width, (unsigned)x->t.surface.height, x->kind, x->filled || x->c ? "" : " EMPTY");
    }
    const __typeof__(arrays[0]) *a = &arrays[0], *b = &arrays[1];   /* in this game: where, and the color */
    if (a->on && a->bytes >= 8 && (a->format & 31) >= GX2_ATTRIB_TYPE_32_32_FLOAT && count) {
        float low[2] = { 1e9f, 1e9f }, high[2] = { -1e9f, -1e9f };
        for (uint32_t i = first; i < first + count; i++) for (uint32_t k = 0; k < 2; k++) {
            const float v = ldf32(a->at + i * a->stride + 4 * k);
            if (v < low[k]) low[k] = v;
            if (v > high[k]) high[k] = v;
        }
        note(", from %d %d to %d %d", (int)low[0], (int)low[1], (int)high[0], (int)high[1]);
    }
    if (b->on && b->bytes == 4) note(", color %08x", (unsigned)__builtin_bswap32(ldu32(b->at + first * b->stride)));
    note("\n");
}
static uint32_t notes_due[2], notes_times;
static void notes_about(uint32_t n, unsigned took) {              /* something long was loaded: when it is on the screen, its frame is written */
    if (took > 700 && n > 100 && notes_times < 20) { notes_due[0] = n + 60; notes_due[1] = n + 240; }
    for (int k = 0; k < 2; k++) if (n == notes_due[k]) { notes_times++; gl_inspect(); }
}
void gl_inspect(void) { if (!notes_wanted) notes_wanted = 1; }
static void notes_turn(void) {                                   /* between two frames */
    if (notes_wanted == 2) { host_sayf("gl: all of one frame, %u draws:", (unsigned)notes_draws); host_say(notes); notes_wanted = 0; }
    else if (notes_wanted == 1 && (notes || (notes = malloc(NOTES)))) { notes_used = notes_draws = 0; notes[0] = 0; notes_wanted = 2; }
}

static int stale = 1;                                            /* the screen still has the picture of the frame before */
static void start(void);
static void draw(uint32_t mode, uint32_t first, uint32_t count) {
    static const GX2PrimitiveMode modes[] = { GX2_PRIMITIVE_MODE_POINTS, GX2_PRIMITIVE_MODE_LINES, GX2_PRIMITIVE_MODE_LINE_LOOP, GX2_PRIMITIVE_MODE_LINE_STRIP, GX2_PRIMITIVE_MODE_TRIANGLES, GX2_PRIMITIVE_MODE_TRIANGLE_STRIP, GX2_PRIMITIVE_MODE_TRIANGLE_FAN };
    Program *p = using;
    if (notes_wanted == 2) note_draw(mode, first, count);
    if (!p || !p->pair || !count || mode > 6 || !where()) return;
    start();
    const GX2FetchShader *f = feed(p, first, count);
    if (!f) return;
    apply();
    const int flipped = target != &screen;
    if (p->flip >= 0 && p->flipped != flipped) { p->constants[0][p->flip] = f2bits32(flipped ? -1 : 1); p->flipped = flipped; p->stale[0] = 1; }
    if (given != p || dirty & SHADERS) {
        GX2SetVertexShader(&p->pair->v); GX2SetPixelShader(&p->pair->p);
        given = p; p->stale[0] = p->stale[1] = 1; dirty &= ~SHADERS;
    }
    GX2SetFetchShader(f);
    if (p->stale[0]) GX2SetVertexUniformReg(0, p->size[0], p->constants[0]);
    if (p->stale[1]) GX2SetPixelUniformReg(0, p->size[1], p->constants[1]);
    p->stale[0] = p->stale[1] = 0;
    for (uint32_t k = 0; k < p->pair->p.samplerVarCount; k++) {
        Tex *x = bound[p->units[k]];
        const uint32_t to = p->pair->p.samplerVars[k].location;
        if (!x || !solid(x)) x = blank;
        if (x->again) sampler(x);
        x->used = now;
        if (given_textures[to & 15] == x->changed) continue;
        GX2SetPixelTexture(&x->t, to); GX2SetPixelSampler(&x->s, to);
        given_textures[to & 15] = x->changed;
    }
    if (target_texture) target_texture->used = now;
    GX2DrawEx(modes[mode], count, 0, 1);
}
I(draw) { SEE_DRAW if (enter()) draw(X(0), X(1), X(2)); leave(); }

/* ---- rectangles of this program's own, which cover everything they may */
typedef struct { Pair *pair; GX2FetchShader fetch; } Own;
static Own wipe, sheet, photo, rim;                              /* one color; the text; a picture as it is; a frame with round corners, which lets what is behind be seen */
static int own(Own *o, const char *vertex, const char *pixel) {  /* its only array has four numbers per corner */
    if (!(o->pair = compile(vertex, pixel))) return 0;
    const GX2AttribStream s = { o->pair->v.attribVars[0].location, 0, 0, GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32, GX2_ATTRIB_INDEX_PER_VERTEX, 0, MAP(X, Y, Z, W), GX2_ENDIAN_SWAP_8_IN_32 };
    const uint32_t size = GX2CalcFetchShaderSizeEx(1, GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
    void *program = memory(GX2_SHADER_PROGRAM_ALIGNMENT, size);
    if (!program) return 0;
    GX2InitFetchShaderEx(&o->fetch, program, 1, &s, GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, program, size);
    return 1;
}
static void cover(const Own *o, const GX2ColorBuffer *b, uint32_t colors, int depths, const float corners[16]) {
    static const float upright[4] = { 1, 1, 0, 0 };              /* SHADER_FLIP */
    uint8_t *to = room(16 * sizeof *corners);
    if (!to) return;
    memcpy(to, corners, 16 * sizeof *corners);
    DCFlushRange(to, 16 * sizeof *corners);
    channels(colors);
    GX2SetColorControl(GX2_LOGIC_OP_COPY, o == &rim, FALSE, TRUE);
    if (o == &rim) GX2SetBlendControl(GX2_RENDER_TARGET_0, GX2_BLEND_MODE_ONE, GX2_BLEND_MODE_INV_SRC_ALPHA, GX2_BLEND_COMBINE_MODE_ADD, FALSE, GX2_BLEND_MODE_ONE, GX2_BLEND_MODE_ZERO, GX2_BLEND_COMBINE_MODE_ADD);
    GX2SetDepthOnlyControl(depths, depths, GX2_COMPARE_FUNC_ALWAYS);
    GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
    GX2SetViewport(0, 0, (float)b->surface.width, (float)b->surface.height, 0, 1);
    GX2SetVertexShader(&o->pair->v); GX2SetPixelShader(&o->pair->p); GX2SetFetchShader(&o->fetch);
    GX2SetVertexUniformReg(0, 4, upright);
    GX2SetAttribBuffer(0, 16 * sizeof *corners, 16, to);
    GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLE_STRIP, 4, 0, 1);
    dirty |= ALL; given = 0;
}
static void onto_screen(void) {                                  /* what follows is added to the screen's picture, which the game has finished */
    finished_with(target_texture);
    target = 0; target_texture = 0;                              /* the game's is put back when it draws again */
    GX2SetColorBuffer(&screen, GX2_RENDER_TARGET_0);
    GX2SetScissor(0, 0, WIDTH, HEIGHT);
}
static void paste(const Own *o, Tex *x, const float corners[16]) {   /* a texture */
    const uint32_t to = o->pair->p.samplerVars[0].location;
    if (!x->t.surface.image) return;
    if (x->again) sampler(x);
    onto_screen();
    given_textures[to & 15] = 0;
    GX2SetPixelTexture(&x->t, to); GX2SetPixelSampler(&x->s, to);
    x->used = now;
    cover(o, &screen, 15, 0, corners);
}
static void frames(const PadMark *m, unsigned n) {
    for (onto_screen(); n--; m++) {
        const float w = m->w / 2, h = m->h / 2, x = m->x + w, y = m->y + h, ex = w + m->line + 3, ey = h + m->line + 3, least = w < h ? w : h;
        float corners[16], c[12] = { [4] = w, h, m->round < least ? m->round : least, m->line };   /* its colour, its size and the colour inside */
        for (int k = 0; k < 4; k++) {
            const float a = k & 1 ? ex : -ex, b = k & 2 ? -ey : ey;
            corners[4 * k] = (x + a) / (WIDTH / 2) - 1; corners[4 * k + 1] = 1 - (y + b) / (HEIGHT / 2); corners[4 * k + 2] = a; corners[4 * k + 3] = b;
            c[k] = (float)(m->colour >> (24 - 8 * k) & 255) / 255; c[8 + k] = (float)(m->inside >> (24 - 8 * k) & 255) / 255;
        }
        GX2SetPixelUniformReg(rim.pair->p.uniformVars[0].offset, 12, c);
        cover(&rim, &screen, 15, 0, corners);
    }
}
/* Android does not promise that a frame finds the one before on the screen. Here it always would, and it would be seen
 * wherever the game draws nothing, or something transparent: it starts black, as soon as the game draws on it. */
static void start(void) {                                        /* the same for the texture where the game makes its scene, the size of the screen */
    static const float black[2][4] = { { 0, 0, 0, 1 }, { 0, 0, 0, 0 } }, corners[16] = { -1, -1, 1, 1, 1, -1, 1, 1, -1, 1, 1, 1, 1, 1, 1, 1 };
    Tex *x = target_texture;
    if (x) {
        if (x->begun == now || target->surface.width < SCENE_W || target->surface.height < SCENE_H) return;
        x->begun = x->used = now;
    } else if (!stale) return;
    else stale = 0;
    GX2SetScissor(0, 0, target->surface.width, target->surface.height);
    GX2SetPixelUniformReg(0, 4, black[x != 0]);
    cover(&wipe, target, 15, !x, corners);
    where();
}
I(clear) {                                                       /* as a rectangle it respects the scissor and the masks */
    ONCE(39, U(0), frame != 0, cutting, "clears %x%s%s", U(0), frame ? " of a texture" : "", cutting ? ", only a part" : "");
    if (notes_wanted == 2) { note_where("clear"); note(", what %x, color %d %d %d %d\n", U(0), (int)(255 * wipe_color[0]), (int)(255 * wipe_color[1]), (int)(255 * wipe_color[2]), (int)(255 * wipe_color[3])); }
    if (enter() && where()) {
        start();
        const uint32_t colors = X(0) & 0x4000 ? mask : 0;
        const int depths = X(0) & 0x100 && writing && target == &screen;
        const float z = 2 * wipe_depth - 1, corners[16] = { -1, -1, z, 1, 1, -1, z, 1, -1, 1, z, 1, 1, 1, z, 1 };
        if (colors || depths) {
            GX2SetPixelUniformReg(0, 4, wipe_color);
            cover(&wipe, target, colors, depths, corners);
            if (target_texture) target_texture->used = now;
        }
    }
    leave();
}

I(new_textures) { for (uint32_t k = 0; k < X(0); k++) { const uint32_t n = name(TEXTURE, sizeof(Tex)); if (n) texture_defaults(things[n].p); stu32(X(1) + 4 * k, n); } }
I(new_frames) { for (uint32_t k = 0; k < X(0); k++) stu32(X(1) + 4 * k, name(FRAME, sizeof(Frame))); }
I(delete_textures) {
    enter();
    for (uint32_t k = 0; k < X(0); k++) {
        const uint32_t n = ldu32(X(1) + 4 * k);
        Tex *x = get(n, TEXTURE);
        if (!x) continue;
        for (int u = 0; u < 16; u++) if (bound[u] == x) bound[u] = 0;
        forget(x);
        things[n].kind = NOTHING;
        free(x);
    }
    leave();
}
I(delete_frames) {
    for (uint32_t k = 0; k < X(0); k++) {
        const uint32_t n = ldu32(X(1) + 4 * k);
        Frame *f = get(n, FRAME);
        if (!f) continue;
        if (frame == f) { frame = 0; dirty |= WHERE; }
        things[n].kind = NOTHING;
        free(f);
    }
}

/* ---- the screen */
static void *tv, *pad, *commands;
static uint32_t tv_size, pad_size;
static GX2TVRenderMode tv_mode;
static GX2DrcRenderMode pad_mode;
static OSTime before, longest, told_at;                          /* the time of the previous frame's commands; of gl_tell: the longest frame since the last one */
static volatile int begun, have, shown, crashed;                 /* GX2; the memory below; a picture of the game; the game is over */
static void nap(void) { OSSleepTicks(OSMillisecondsToTicks(2)); }

static int take(void) {                                          /* the memory that only the program on the screen has */
    const MEMHeapHandle fast = MEMGetBaseHeapHandle(MEM_BASE_HEAP_MEM1), seen = MEMGetBaseHeapHandle(MEM_BASE_HEAP_FG);
    MEMRecordStateForFrmHeap(fast, TAG); MEMRecordStateForFrmHeap(seen, TAG);
    have = 1;
    tv = MEMAllocFromFrmHeapEx(seen, tv_size, GX2_SCAN_BUFFER_ALIGNMENT);
    pad = MEMAllocFromFrmHeapEx(seen, pad_size, GX2_SCAN_BUFFER_ALIGNMENT);
    screen.surface.image = MEMAllocFromFrmHeapEx(fast, screen.surface.imageSize, (int)screen.surface.alignment);
    depth.surface.image = MEMAllocFromFrmHeapEx(fast, depth.surface.imageSize, (int)depth.surface.alignment);
    if (!tv || !pad || !screen.surface.image || !depth.surface.image) return 0;
    memset(tv, 0, tv_size); memset(pad, 0, pad_size); memset(screen.surface.image, 0, screen.surface.imageSize);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU, tv, tv_size); GX2Invalidate(GX2_INVALIDATE_MODE_CPU, pad, pad_size);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU, screen.surface.image, screen.surface.imageSize); GX2Invalidate(GX2_INVALIDATE_MODE_CPU, depth.surface.image, depth.surface.imageSize);
    GX2SetTVBuffer(tv, tv_size, tv_mode, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE);
    GX2SetDRCBuffer(pad, pad_size, pad_mode, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE);
    return 1;
}
static void give_back(void) {
    MEMFreeByStateToFrmHeap(MEMGetBaseHeapHandle(MEM_BASE_HEAP_MEM1), TAG);
    MEMFreeByStateToFrmHeap(MEMGetBaseHeapHandle(MEM_BASE_HEAP_FG), TAG);
    tv = pad = screen.surface.image = depth.surface.image = 0;
    have = 0;
}
int gl_start(void) {
    uint32_t unknown, w = 1280, h = 720;
    GX2Texture t;
    commands = memalign(GX2_COMMAND_BUFFER_ALIGNMENT, COMMANDS);
    state = memalign(GX2_CONTEXT_STATE_ALIGNMENT, sizeof *state);
    ring[0] = memalign(256, RING); ring[1] = memalign(256, RING); origin = memalign(256, 16);
    if (!commands || !state || !ring[0] || !ring[1] || !origin) return 0;
    GX2Init((uint32_t[]){ GX2_INIT_CMD_BUF_BASE, (uint32_t)(uintptr_t)commands, GX2_INIT_CMD_BUF_POOL_SIZE, COMMANDS, GX2_INIT_ARGC, 0, GX2_INIT_ARGV, 0, GX2_INIT_END });
    begun = 1;
    const GX2TVScanMode mode = GX2GetSystemTVScanMode();
    switch (mode) {
    case GX2_TV_SCAN_MODE_576I: case GX2_TV_SCAN_MODE_480I: case GX2_TV_SCAN_MODE_480P: tv_mode = GX2_TV_RENDER_MODE_WIDE_480P; w = 854; h = 480; break;
    case GX2_TV_SCAN_MODE_1080I: case GX2_TV_SCAN_MODE_1080P: tv_mode = GX2_TV_RENDER_MODE_WIDE_1080P; w = 1920; h = 1080; break;
    default: tv_mode = GX2_TV_RENDER_MODE_WIDE_720P; break;
    }
    pad_mode = GX2GetSystemDRCMode();
    GX2CalcTVSize(tv_mode, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE, &tv_size, &unknown);
    GX2CalcDRCSize(pad_mode, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_BUFFERING_MODE_DOUBLE, &pad_size, &unknown);
    surface(&t, WIDTH, HEIGHT, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, 0, GX2_TILE_MODE_DEFAULT, GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV);
    screen.surface = t.surface; screen.viewNumSlices = 1;
    GX2InitColorBufferRegs(&screen);
    surface(&t, WIDTH, HEIGHT, GX2_SURFACE_FORMAT_FLOAT_R32, 0, GX2_TILE_MODE_DEFAULT, GX2_SURFACE_USE_DEPTH_BUFFER | GX2_SURFACE_USE_TEXTURE);
    depth.surface = t.surface; depth.viewNumSlices = 1; depth.depthClear = 1;
    GX2InitDepthBufferRegs(&depth);
    if (!take()) return 0;
    GX2SetupContextStateEx(state, TRUE);
    GX2SetContextState(state);
    GX2SetColorBuffer(&screen, GX2_RENDER_TARGET_0); GX2SetDepthBuffer(&depth);
    GX2SetShaderMode(GX2_SHADER_MODE_UNIFORM_REGISTER);
    GX2SetTVScale(w, h); GX2SetDRCScale(854, 480);
    GX2SetSwapInterval(1);
    target = &screen;
    memcpy(origin, (float[]){ 0, 0, 0, 1 }, 16);
    DCFlushRange(origin, 16);
    host_sayf("gl: television mode %d, %u and %u KiB for the screens", (int)mode, (unsigned)tv_size >> 10, (unsigned)pad_size >> 10);
    return 1;
}
static Tex text, first, band[GL_BANDS];                          /* first: the picture of the start */
static const uint32_t *volatile over;                            /* the picture in bands; the main thread's */
static volatile uint8_t over_new[GL_BANDS];
static uint8_t *paper;                                           /* its pixels */
int gl_ready(void) {
    enter();
    texels_start();
    read_kept();
    paper = malloc(PAPER_W * PAPER_H);
    int ok = paper && (blank = texture_defaults(calloc(1, sizeof *blank))) && reserve(blank, 1, 1, RGBA8)
        && own(&wipe, "attribute vec4 p; void main() { gl_Position = p; }", "precision highp float; uniform vec4 c; void main() { gl_FragColor = c; }")
        && own(&sheet, "attribute vec4 p; varying vec2 t; void main() { gl_Position = vec4(p.xy, 0.0, 1.0); t = p.zw; }",
               "precision mediump float; varying vec2 t; uniform sampler2D s; void main() { gl_FragColor = mix(vec4(0.05, 0.12, 0.08, 1.0), vec4(0.9), texture2D(s, t).r); }")
        && own(&photo, "attribute vec4 p; varying vec2 t; void main() { gl_Position = vec4(p.xy, 0.0, 1.0); t = p.zw; }",
               "precision mediump float; varying vec2 t; uniform sampler2D s; void main() { gl_FragColor = texture2D(s, t); }")
        && own(&rim, "attribute vec4 p; varying vec2 t; void main() { gl_Position = vec4(p.xy, 0.0, 1.0); t = p.zw; }",   /* how far each point is from the line; the line has a dark edge, and is seen on any colour */
               "precision highp float; varying vec2 t; uniform vec4 c[3]; void main() {"
               " vec2 q = abs(t) - c[1].xy + vec2(c[1].z);"
               " float d = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - c[1].z, e = abs(d) - c[1].w * 0.5, k = 0.55 * c[0].w * (1.0 - clamp(e - 1.0, 0.0, 1.0));"
               " vec4 r = vec4(c[2].xyz, 1.0) * (c[2].w * clamp(0.5 - d, 0.0, 1.0));"
               " r = vec4(0.0, 0.0, 0.0, k) + r * (1.0 - k);"
               " k = c[0].w * (1.0 - clamp(e + 0.5, 0.0, 1.0));"
               " gl_FragColor = vec4(c[0].xyz, 1.0) * k + r * (1.0 - k); }");
    if (ok) fill(blank, 0, 0, 1, 1, (const uint8_t[]){ 0, 0, 0, 255 });
    texture_defaults(&text); texture_defaults(&first);
    if (ok) reserve(&text, PAPER_W, PAPER_H, LIGHT);             /* there may be no memory when it is needed */
    for (int k = 0; k < GL_BANDS; k++) { texture_defaults(&band[k]); band[k].across = band[k].down = 0x812f; band[k].small = band[k].large = 0x2600; }   /* point by point */
    on = ok && !gone;
    leave();
    return on;
}
void gl_here(void) {
    painter = OSGetCurrentThread();
    told_at = OSGetTime();
    if (!astray()) host_say("gl: the drawing thread is in its place");
}

static void present(void) {                                      /* the end of a frame, whoever made it */
    finished_with(target_texture);
    GX2Flush();
    const OSTime t = OSGetTime();
    for (int k = 0;; k++) {                                      /* the picture before this one has to be seen first */
        uint32_t swaps, flips;
        OSTime flip, sync;
        GX2GetSwapStatus(&swaps, &flips, &flip, &sync);
        if (flips >= swaps) break;
        if (k == 30) { ONCE(38, 0, 0, 0, "the screen does not answer"); break; }
        GX2WaitForVsync();
    }
    GX2CopyColorBufferToScanBuffer(&screen, GX2_SCAN_TARGET_TV);
    GX2CopyColorBufferToScanBuffer(&screen, GX2_SCAN_TARGET_DRC);
    GX2SwapScanBuffers();
    GX2SetContextState(state);
    GX2Flush();
    static int lit;
    if (!lit) { lit = 1; GX2SetTVEnable(TRUE); GX2SetDRCEnable(TRUE); }
    const OSTime mine = GX2GetLastSubmittedTimeStamp();
    if (before && !GX2WaitTimeStamp(before)) ONCE(37, 0, 0, 0, "the GPU does not answer");
    before = mine;
    all.waiting += (uint32_t)(OSGetTime() - t);
    dig(now);                                                    /* what was given up before this frame */
    now++;
    ring_at = 0;
    GX2Invalidate(GX2_INVALIDATE_MODE_ATTRIBUTE_BUFFER, ring[now & 1], RING);
}
static void overlay(void) {
    const uint32_t *from = over;
    PadMark m[8];
    const unsigned n = pad_marks(m, 8);
    if (n) frames(m, n);
    if (notes_wanted == 2) pad_tell(host_sayf);
    for (int k = 0; from && k < GL_BANDS; k++) {
        if (over_new[k]) { over_new[k] = 0; image(&band[k], GL_LINE, GL_BAND, RGBA8, ADDR(from + k * GL_LINE * GL_BAND)); }   /* drawn while it was read: it is new again */
        const float foot = -1 + 2.0f * GL_BAND * (float)(GL_BANDS - 1 - k) / HEIGHT, top = foot + 2.0f * GL_BAND / HEIGHT, end = (float)WIDTH / GL_LINE;
        paste(&photo, &band[k], (const float[16]){ -1, foot, 0, 1, 1, foot, end, 1, -1, top, 0, 0, 1, top, end, 0 });
    }
}
void gl_show(void) {
    if (enter()) {
        if (!shown) { shown = 1; forget(&first); }
        overlay(); present(); stale = 1;
        leave();
        notes_turn();
        return;
    }
    leave();
    OSSleepTicks(OSMillisecondsToTicks(16));
}
void gl_frame(uint32_t n) {
    static OSTime last;
    const OSTime t = OSGetTime();
    if (last && t - last > longest) longest = t - last;
    if (last) notes_about(n, ms(t - last));
    last = t;
    all.frames = n; all.draws += draws; all.vertices += vertices; all.textures += textures;
    frame_done(n);
}
void gl_tell(void) {
    static struct Counts was;
    const struct Counts is = all;
    const OSTime t = OSGetTime();
    const unsigned n = is.frames - was.frames;
    if (n) host_sayf("gl: %u frames in %u ms, the longest %u; %u of them waiting for the screen; %u draws and %u vertices each; %u textures, %u thousand pixels converted in %u ms; %u waits for room", n, ms(t - told_at), ms(longest),
        ms(is.waiting - was.waiting), (unsigned)(is.draws - was.draws) / n, (unsigned)(is.vertices - was.vertices) / n, (unsigned)(is.textures - was.textures), (unsigned)(is.pixels - was.pixels), ms(is.converting - was.converting), (unsigned)(is.waits - was.waits));
    was = is; told_at = t; longest = 0;
}

/* ---- the main thread's side */
static void hold(void) {                                         /* the game stops at its next call; if it broke in one, it is still there */
    wanted = 1;
    for (int k = 0; inside && !(crashed && k > 50); k++) {
        if (k == 2000) host_say("gl: waiting for the game to let go of the GPU");   /* 4 seconds */
        nap();
    }
}
void gl_over(const uint32_t *pixels, unsigned changed) {
    for (int k = 0; k < GL_BANDS; k++) if (changed >> k & 1) over_new[k] = 1;
    over = pixels;
}
int gl_text(const char (*rows)[GL_COLUMNS + 1], int n) {
    if (!on || !have || (shown && !crashed)) return 0;
    hold();
    memset(paper, 0, PAPER_W * PAPER_H);
    for (int y = 0; y < n; y++) for (int x = 0; x < GL_COLUMNS && rows[y][x]; x++) {
        const unsigned letter = (uint8_t)rows[y][x] - 32u;
        const uint64_t bits = letters[letter < 95 ? letter : '?' - 32];
        for (int k = 0; k < 64; k++) if (bits >> k & 1) paper[(MARGIN_Y + 10 * y + k / 8 + 1) * PAPER_W + MARGIN_X + 8 * x + k % 8] = 255;
    }
    image(&text, PAPER_W, PAPER_H, LIGHT, (uint32_t)(uintptr_t)paper);
    if (text.t.surface.image) {
        paste(&sheet, &text, (const float[16]){ -1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0, 1, 1, 1, 0 });
        present();
    }
    if (!crashed) wanted = 0;
    return 1;
}
int gl_front(const uint8_t *pixels, int step) {
    if (!on || !have || shown || crashed) return 0;
    hold();
    if (pixels) { const uint32_t kept_ = unpack; unpack = 1; image(&first, WIDTH, HEIGHT, RGB8, ADDR(pixels)); unpack = kept_; }
    if (first.t.surface.image) {
        PadMark dots[3];
        for (int k = 0; k < 3; k++) dots[k] = (PadMark){ WIDTH / 2 - 43 + 36 * k, HEIGHT - 76, 14, 14, 7, 2, 0xffffff00 | (k == step % 4 ? 240 : 90), 0xffffff00 | (k == step % 4 ? 240 : 40) };
        paste(&photo, &first, (const float[16]){ -1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0, 1, 1, 1, 0 });
        frames(dots, 3);
        present();
    }
    wanted = 0;
    return 1;
}
void gl_crashed(void) { crashed = 1; }
void gl_away(void) {
    hold();
    if (!have) return;
    if (!crashed) GX2DrawDone();
    give_back();
    GX2SetTVEnable(TRUE); GX2SetDRCEnable(TRUE);                 /* otherwise a black picture is seen in between */
}
void gl_back(void) {
    if (!gone && !take()) { on = 0; gone = 1; }
    if (!gone) { GX2SetContextState(state); GX2SetColorBuffer(target ? target : &screen, GX2_RENDER_TARGET_0); GX2SetDepthBuffer(&depth); }
    if (!crashed) wanted = 0;
}
void gl_leave(void) {
    hold();
    on = 0; gone = 1;
    if (have) { if (!crashed) GX2DrawDone(); give_back(); }
    if (begun && !crashed) GX2Shutdown();
    wanted = 0;
}

const HostFn host_gl[] = {
    { "glActiveTexture", i_active }, { "glAttachShader", i_attach }, { "glBindAttribLocation", i_attribute }, { "glBindFramebuffer", i_bind_frame }, { "glBindTexture", i_bind_texture },
    { "glBlendFunc", i_blend }, { "glCheckFramebufferStatus", i_complete }, { "glClear", i_clear }, { "glClearColor", i_clear_color }, { "glClearDepthf", i_clear_depth },
    { "glColorMask", i_color_mask }, ZERO(glCompileShader), { "glCompressedTexImage2D", i_packed_image }, { "glCreateProgram", i_create_program }, { "glCreateShader", i_create_shader },
    { "glCullFace", i_cull }, { "glDeleteFramebuffers", i_delete_frames }, { "glDeleteProgram", i_delete_program }, { "glDeleteShader", i_delete_shader }, { "glDeleteTextures", i_delete_textures },
    { "glDepthFunc", i_depth }, { "glDepthMask", i_depth_mask }, { "glDepthRangef", i_depth_range }, { "glDisable", i_disable }, { "glDisableVertexAttribArray", i_array_off },
    { "glDrawArrays", i_draw }, { "glEnable", i_enable }, { "glEnableVertexAttribArray", i_array_on }, { "glFramebufferTexture2D", i_target }, { "glFrontFace", i_front },
    { "glGenFramebuffers", i_new_frames }, { "glGenTextures", i_new_textures }, ZERO(glGetError), { "glGetIntegerv", i_integer }, { "glGetProgramInfoLog", i_no_log }, { "glGetProgramiv", i_status },
    { "glGetShaderInfoLog", i_no_log }, { "glGetShaderiv", i_status }, { "glGetString", i_string }, { "glGetUniformLocation", i_uniform }, { "glIsProgram", i_is_program }, { "glIsShader", i_is_shader },
    { "glIsTexture", i_is_texture }, { "glLineWidth", i_line_width }, { "glLinkProgram", i_link }, { "glPixelStorei", i_store }, { "glScissor", i_scissor }, { "glShaderSource", i_shader_source },
    { "glTexImage2D", i_image }, { "glTexParameteri", i_parameter }, { "glTexSubImage2D", i_piece }, { "glUniform1i", i_number }, { "glUniform4fv", i_vectors }, { "glUniformMatrix4fv", i_matrices },
    { "glUseProgram", i_use }, { "glVertexAttribPointer", i_pointer }, { "glViewport", i_viewport },
};
const unsigned host_gl_count = sizeof host_gl / sizeof *host_gl;
