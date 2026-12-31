/* What the two versions of OpenGL ES 2 share (gl_none.c, which draws nothing, and wiiu/gl.c): the same answers about
 * the device, and saying once each different thing that the game asks for. */
#ifndef GL_COMMON_H
#define GL_COMMON_H
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#define U(n) ((unsigned)X(n))
static uint32_t seen[4096], told, draws, vertices, textures, texels;
static int fresh(uint32_t what, uint32_t a, uint32_t b, uint32_t d) {
    uint32_t v[4] = { what, a, b, d }, h = 2166136261u;
    for (int k = 0; k < 4; k++) h = (h ^ v[k]) * 0x9e3779b1u, h ^= h >> 15;
    for (uint32_t k = h |= 1;; k++) {
        if (seen[k & 4095] == h) return 0;
        if (!seen[k & 4095]) { if (told > 1500) return 0; seen[k & 4095] = h; told++; return 1; }
    }
}
static uint32_t sum(const char *s, uint32_t n) { uint32_t h = n; while (n--) h = h * 16777619u ^ (uint8_t)*s++; return h; }
#define ONCE(what, a, b, d, ...) do { if (fresh(what, a, b, d)) host_sayf("gl: " __VA_ARGS__); } while (0)

/* glShaderSource(shader, count, parts, lengths): the whole text; free() it */
static char *shader_source(Ctx *c) {
    uint32_t total = 1;
    char *t = 0;
    for (int copy = 0; copy < 2; copy++) {
        uint32_t at = 0;
        for (uint32_t k = 0; k < X(1); k++) {
            const char *s = PTR(char, ldu32(X(2) + 8 * k));
            uint32_t n = X(3) ? ldu32(X(3) + 4 * k) : ~0u;
            if (n >> 31) n = (uint32_t)strlen(s);
            if (copy) memcpy(t + at, s, n); else total += n;
            at += n;
        }
        if (!copy && !(t = malloc(total))) return 0;
    }
    t[total - 1] = 0;
    if (fresh(1, sum(t, total), 0, 0)) { host_say("gl: shader:"); host_say(t); }
    return t;
}
#define SEE_ATTRIBUTE ONCE(2, X(1), sum(S(2), (uint32_t)strlen(S(2))), 0, "attribute %u is %s", U(1), S(2))
#define SEE_UNIFORM ONCE(3, sum(S(1), (uint32_t)strlen(S(1))), 0, 0, "uniform %s", S(1))
#define SEE_IMAGE { ONCE(4, X(3) << 16 | X(4), X(6) << 16 | X(7), X(1), "texture %ux%u, format %x %x, type %x, level %u", U(3), U(4), U(2), U(6), U(7), U(1)); textures++; texels += X(3) * X(4); }
#define SEE_PACKED_IMAGE { ONCE(5, X(3) << 16 | X(4), X(2), X(1), "texture %ux%u, compressed %x, level %u, %u bytes", U(3), U(4), U(2), U(1), U(6)); textures++; texels += X(3) * X(4); }
#define SEE_PIECE ONCE(6, X(4) << 16 | X(5), X(6), X(7), "a piece %ux%u of a texture, format %x, type %x", U(4), U(5), U(6), U(7))
#define SEE_PARAMETER ONCE(7, X(1), X(2), 0, "texture parameter %x = %x", U(1), U(2))
#define SEE_POINTER ONCE(8, X(0) << 8 | X(1), X(2) << 1 | (X(3) & 1), X(4), "attribute %u: %u of type %x, %s, every %u bytes", U(0), U(1), U(2), X(3) & 255 ? "normalized" : "as they are", U(4))
#define SEE_TARGET ONCE(9, X(1), X(2), X(4), "draws on a texture, as %x", U(1))
#define SEE_BLEND ONCE(10, X(0), X(1), 0, "blend %x %x", U(0), U(1))
#define SEE_ENABLE ONCE(11, X(0), 0, 0, "enable %x", U(0))
#define SEE_DEPTH ONCE(12, X(0), 0, 0, "depth function %x", U(0))
#define SEE_CULL ONCE(13, X(0), 0, 0, "cull %x", U(0))
#define SEE_FRONT ONCE(14, X(0), 0, 0, "front %x", U(0))
#define SEE_STORE ONCE(15, X(0), X(1), 0, "pixel store %x = %u", U(0), U(1))
#define COLOR_MASK ((X(0) & 1) << 3 | (X(1) & 1) << 2 | (X(2) & 1) << 1 | (X(3) & 1))
#define SEE_COLOR_MASK ONCE(16, COLOR_MASK, 0, 0, "color mask %x", (unsigned)COLOR_MASK)
#define SEE_VIEWPORT ONCE(17, X(0) << 16 | X(1), X(2) << 16 | X(3), 0, "viewport %d %d %u %u", (int)X(0), (int)X(1), U(2), U(3))
#define SEE_VECTORS ONCE(18, X(1), 0, 0, "%u vectors at once", U(1))
#define SEE_MATRICES ONCE(19, X(1), X(2), 0, "%u matrices at once, transposed %u", U(1), U(2))
#define SEE_DRAW { ONCE(20, X(0), 0, 0, "draws with mode %u", U(0)); draws++; vertices += X(2); }
static int telling(uint32_t n) { return n == 1 || n == 10 || n == 100 || n == 1000 || !(n % 10000); }   /* about which frames */
static void frame_done(uint32_t n) {
    if (telling(n)) host_sayf("gl: frame %u: %u draws, %u vertices, %u textures of %u thousand pixels", (unsigned)n, (unsigned)draws, (unsigned)vertices, (unsigned)textures, (unsigned)(texels / 1000));
    draws = vertices = textures = texels = 0;
}

I(complete) { RET(0x8cd5); }
I(integer) {
    static const uint16_t known[][2] = { { 0x0d33, 8192 }, { 0x851c, 8192 }, { 0x84e8, 8192 }, { 0x8872, 16 }, { 0x8b4c, 16 }, { 0x8b4d, 16 }, { 0x8869, 16 }, { 0x8dfb, 256 }, { 0x8dfd, 64 }, { 0x8dfc, 8 } };
    uint32_t v = 0;                                              /* largest texture, cube map, renderbuffer; units; attributes; uniforms; varyings */
    for (unsigned k = 0; k < sizeof known / sizeof *known; k++) if (known[k][0] == X(0)) v = known[k][1];
    ONCE(21, X(0), 0, 0, "asks for number %x: %u", U(0), (unsigned)v);
    stu32(X(1), v);
}
I(string) {
    ONCE(22, X(0), 0, 0, "asks for text %x", U(0));
    RETP(X(0) == 0x1f02 ? "OpenGL ES 2.0" : X(0) == 0x8b8c ? "OpenGL ES GLSL ES 1.00" : X(0) == 0x1f03 ? "GL_OES_compressed_ETC1_RGB8_texture GL_OES_texture_npot" : "none");
}
I(zero) { RET(0); }
#define ZERO(n) { #n, i_zero }
#endif
