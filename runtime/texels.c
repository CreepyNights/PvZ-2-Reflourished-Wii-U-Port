#include "texels.h"
#include <string.h>

/* where an element is inside its tile: the bits of x and y are mixed in an order that depends on its size */
static uint32_t within(uint32_t size, uint32_t x, uint32_t y) {
    switch (size) {
    case 1: return (x & 7) | (y & 2) << 2 | (y & 1) << 4 | (y & 4) << 3;
    case 2: return (x & 7) | (y & 7) << 3;
    case 4: return (x & 3) | (y & 1) << 2 | (x & 4) << 1 | (y & 6) << 3;
    case 8: return (x & 1) | (y & 1) << 1 | (x & 6) << 1 | (y & 6) << 3;
    default: return (y & 1) | (x & 7) << 1 | (y & 6) << 3;
    }
}
void tiles_row(const Tiles *t, uint32_t x, uint32_t y, uint32_t n, const void *row) {
    const uint32_t size = t->size, run = size < 4 ? 8 : size < 8 ? 4 : size < 16 ? 2 : 1, bytes = run * size;   /* so many follow each other */
    uint8_t *line = t->data + (y >> 3) * t->pitch * 8 * size;
    const uint8_t *from = row;
    for (uint32_t end = x + n; x < end;) {
        uint8_t *to = line + ((x & ~7u) * 8 + within(size, x, y)) * size;
        if (!(x & (run - 1)) && end - x >= run) { memcpy(to, from, bytes); x += run; from += bytes; }
        else { memcpy(to, from, size); x++; from += size; }
    }
}

/* ---- ETC1: two halves, each a color with four steps of light */
static const uint8_t steps[8][2] = { { 2, 8 }, { 5, 17 }, { 9, 29 }, { 13, 42 }, { 18, 60 }, { 24, 80 }, { 33, 106 }, { 47, 183 } };
static inline int byte(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static void etc1_bases(const uint8_t *s, int base[2][3]) {
    for (int k = 0; k < 3; k++) {
        if (s[3] & 2) {
            int a = s[k] >> 3, b = (a + ((s[k] & 7) ^ 4) - 4) & 31;
            base[0][k] = a << 3 | a >> 2; base[1][k] = b << 3 | b >> 2;
        } else { base[0][k] = (s[k] >> 4) * 17; base[1][k] = (s[k] & 15) * 17; }
    }
}
void etc1_pixels(const uint8_t from[8], uint8_t rgb[16][3]) {
    int base[2][3];
    etc1_bases(from, base);
    const uint32_t bits = (uint32_t)from[4] << 24 | from[5] << 16 | from[6] << 8 | from[7];   /* by columns */
    for (int x = 0; x < 4; x++) for (int y = 0; y < 4; y++) {
        const int half = from[3] & 1 ? y >> 1 : x >> 1, step = steps[from[3] >> (half ? 2 : 5) & 7][bits >> (4 * x + y) & 1];
        for (int k = 0; k < 3; k++) rgb[y * 4 + x][k] = (uint8_t)byte(base[half][k] + (bits >> (4 * x + y + 16) & 1 ? -step : step));
    }
}

/* BC1 has four colors on a line for the whole block. All those of an ETC1 block are first + half * between + light * white,
 * so the line that fits them best is found with two numbers per color instead of three. */
static uint8_t ones[256];                                            /* how many bits are set */
static uint32_t spread[16];                                          /* four pixels of a column, to where BC1 has them */
void texels_start(void) {
    for (int k = 1; k < 256; k++) ones[k] = (uint8_t)(ones[k >> 1] + (k & 1));
    for (int k = 0; k < 16; k++) for (int y = 0; y < 4; y++) if (k >> y & 1) spread[k] |= 1u << 8 * y;
}
void etc1_to_bc1(const uint8_t from[8], uint8_t to[8]) {
    int r0, g0, b0, r1, g1, b1;
    const uint32_t how = from[3], high = (uint32_t)from[4] << 8 | from[5], low = (uint32_t)from[6] << 8 | from[7];
    if (how & 2) {
        r0 = from[0] >> 3; r1 = (r0 + ((from[0] & 7) ^ 4) - 4) & 31; r0 = r0 << 3 | r0 >> 2; r1 = r1 << 3 | r1 >> 2;
        g0 = from[1] >> 3; g1 = (g0 + ((from[1] & 7) ^ 4) - 4) & 31; g0 = g0 << 3 | g0 >> 2; g1 = g1 << 3 | g1 >> 2;
        b0 = from[2] >> 3; b1 = (b0 + ((from[2] & 7) ^ 4) - 4) & 31; b0 = b0 << 3 | b0 >> 2; b1 = b1 << 3 | b1 >> 2;
    } else {
        r0 = (from[0] >> 4) * 17; r1 = (from[0] & 15) * 17; g0 = (from[1] >> 4) * 17; g1 = (from[1] & 15) * 17; b0 = (from[2] >> 4) * 17; b1 = (from[2] & 15) * 17;
    }
    /* which pixels are in each half and have each light: +small, +large, -small, -large */
    const uint32_t half1 = how & 1 ? 0xcccc : 0xff00, half0 = half1 ^ 0xffff, only_low = low & ~high, only_high = high & ~low, two = high & low, none = ~(high | low);
    const uint32_t who[8] = { none & half0, only_low & half0, only_high & half0, two & half0, none & half1, only_low & half1, only_high & half1, two & half1 };
    int sum[2], least[2], most[2], squares = 0;
    for (int half = 0; half < 2; half++) {
        const uint8_t *step = steps[how >> (half ? 2 : 5) & 7];
        const uint32_t *w = who + 4 * half;
        const int s = step[0], l = step[1], n1 = ones[w[1] >> 8] + ones[w[1] & 255], n2 = ones[w[2] >> 8] + ones[w[2] & 255], n3 = ones[w[3] >> 8] + ones[w[3] & 255], n0 = 8 - n1 - n2 - n3;
        sum[half] = (n0 - n2) * s + (n1 - n3) * l;
        squares += (n0 + n2) * s * s + (n1 + n3) * l * l;
        most[half] = n1 ? l : n0 ? s : n2 ? -s : -l;
        least[half] = n3 ? -l : n2 ? -s : n0 ? s : l;
    }
    const int dr = r1 - r0, dg = g1 - g0, db = b1 - b0, dd = dr * dr + dg * dg + db * db, dw = dr + dg + db, total = sum[0] + sum[1];
    const float mean = (float)total * 0.0625f;
    float u = 0, v = 1, lo, hi;                                      /* the line's direction: u * between + v * white */
    if (dd) {
        const float same = (float)(16 * squares - total * total) * 0.0625f, both = (float)(sum[1] - sum[0]) * 0.5f, fdd = (float)dd, fdw = (float)dw;
        float p = fdd + fdw, q = fdw + 3;                            /* it with "between", and with "white" */
        for (int round = 0; round < 4; round++) {
            u = (4 * p + both * q) * 0x1p-16f; v = (both * p + same * q) * 0x1p-16f;
            p = u * fdd + v * fdw; q = u * fdw + v * 3;
        }
        const float len = u * p + v * q, one = len > 0 ? 1 / len : 0, x0 = p * -0.5f, x1 = p * 0.5f;
        const float a = x0 + ((float)least[0] - mean) * q, b = x0 + ((float)most[0] - mean) * q, c = x1 + ((float)least[1] - mean) * q, d = x1 + ((float)most[1] - mean) * q;
        const float ab = a < b ? a : b, cd = c < d ? c : d, AB = a < b ? b : a, CD = c < d ? d : c;
        lo = (ab < cd ? ab : cd) * one; hi = (AB > CD ? AB : CD) * one;
    } else { lo = (float)(least[0] < least[1] ? least[0] : least[1]) - mean; hi = (float)(most[0] > most[1] ? most[0] : most[1]) - mean; }
#define RED(c) (int)((c >> 8 & 0xf8) | c >> 13)
#define GREEN(c) (int)((c >> 3 & 0xfc) | (c >> 9 & 3))
#define BLUE(c) (int)((c << 3 & 0xf8) | (c >> 2 & 7))
#define END(e, c0, c1, d, top) ((((float)(c0 + c1) * 0.5f + mean) + (e) * (u * (float)(d) + v)) * (top / 255.f) + 0.5f)
#define WHOLE(x, top) ((x) <= 0 ? 0 : (x) >= top ? top : (int)(x))
    const float fr0 = END(hi, r0, r1, dr, 31), fg0 = END(hi, g0, g1, dg, 63), fb0 = END(hi, b0, b1, db, 31), fr1 = END(lo, r0, r1, dr, 31), fg1 = END(lo, g0, g1, dg, 63), fb1 = END(lo, b0, b1, db, 31);
    uint32_t c0 = (uint32_t)(WHOLE(fr0, 31) << 11 | WHOLE(fg0, 63) << 5 | WHOLE(fb0, 31)), c1 = (uint32_t)(WHOLE(fr1, 31) << 11 | WHOLE(fg1, 63) << 5 | WHOLE(fb1, 31)), index = 0;
    if (c0 < c1) { const uint32_t t = c0; c0 = c1; c1 = t; }         /* the first has to be the larger one: that means four colors */
    if (c0 != c1) {
        const int r = RED(c1), g = GREEN(c1), b = BLUE(c1);
        const int er = RED(c0) - r, eg = GREEN(c0) - g, eb = BLUE(c0) - b;
        const int whole = er * er + eg * eg + eb * eb, white = 2 * (er + eg + eb), third = whole / 3, more = whole + 2 * third;
        uint32_t bit0 = 0, bit1 = 0;                                 /* from the second color to the first: 1, 3, 2, 0 */
        int at = 2 * ((r0 - r) * er + (g0 - g) * eg + (b0 - b) * eb);
        for (int half = 0; half < 2; half++, at += 2 * (dr * er + dg * eg + db * eb)) {
            const uint8_t *step = steps[how >> (half ? 2 : 5) & 7];
            const int s = step[0] * white, l = step[1] * white, x[4] = { at + s, at + l, at - s, at - l };
            for (int n = 0; n < 4; n++) {
                const uint32_t w = who[4 * half + n];
                if (x[n] < whole) { bit0 |= w; if (x[n] >= third) bit1 |= w; }
                else if (x[n] < more) bit1 |= w;
            }
        }
        for (int x = 0; x < 4; x++) index |= (spread[bit0 >> 4 * x & 15] | spread[bit1 >> 4 * x & 15] << 1) << 2 * x;
    }
    to[0] = (uint8_t)c0; to[1] = (uint8_t)(c0 >> 8); to[2] = (uint8_t)c1; to[3] = (uint8_t)(c1 >> 8);
    to[4] = (uint8_t)index; to[5] = (uint8_t)(index >> 8); to[6] = (uint8_t)(index >> 16); to[7] = (uint8_t)(index >> 24);
}

/* ---- ETC2. Where the second color of ETC1 would be out of range, the block is of another kind */
static int etc2_kind(const uint8_t *s) {                             /* 0: ETC1 */
    if (!(s[3] & 2)) return 0;
    for (int k = 0; k < 3; k++) if ((unsigned)((s[k] >> 3) + ((s[k] & 7) ^ 4) - 4) > 31) return k + 1;
    return 0;
}
void etc2_pixels(const uint8_t s[8], uint8_t rgb[16][3]) {
    static const uint8_t far[8] = { 3, 6, 11, 16, 23, 32, 41, 64 };
    const int kind = etc2_kind(s);
    if (!kind) { etc1_pixels(s, rgb); return; }
    if (kind == 3) {                                                 /* a smooth area: the colors of three corners */
        int o[3] = { s[0] >> 1 & 63, (s[0] & 1) << 6 | (s[1] >> 1 & 63), (s[1] & 1) << 5 | (s[2] & 0x18) | (s[2] & 3) << 1 | s[3] >> 7 };
        int h[3] = { (s[3] >> 1 & 62) | (s[3] & 1), s[4] >> 1, (s[4] & 1) << 5 | s[5] >> 3 }, v[3] = { (s[5] & 7) << 3 | s[6] >> 5, (s[6] & 31) << 2 | s[7] >> 6, s[7] & 63 };
        for (int k = 0; k < 3; k++) {
            if (k == 1) { o[k] = o[k] << 1 | o[k] >> 6; h[k] = h[k] << 1 | h[k] >> 6; v[k] = v[k] << 1 | v[k] >> 6; }
            else { o[k] = o[k] << 2 | o[k] >> 4; h[k] = h[k] << 2 | h[k] >> 4; v[k] = v[k] << 2 | v[k] >> 4; }
            for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) rgb[4 * y + x][k] = (uint8_t)byte((x * (h[k] - o[k]) + y * (v[k] - o[k]) + 4 * o[k] + 2) >> 2);
        }
        return;
    }
    int a[3], b[3], d;                                               /* two colors, and how far from them the others are */
    uint8_t four[4][3];
    if (kind == 1) {
        a[0] = (s[0] >> 1 & 12) | (s[0] & 3); a[1] = s[1] >> 4; a[2] = s[1] & 15; b[0] = s[2] >> 4; b[1] = s[2] & 15; b[2] = s[3] >> 4;
        d = far[(s[3] >> 1 & 6) | (s[3] & 1)];
    } else {
        a[0] = s[0] >> 3 & 15; a[1] = (s[0] & 7) << 1 | (s[1] >> 4 & 1); a[2] = (s[1] & 8) | (s[1] & 3) << 1 | s[2] >> 7; b[0] = s[2] >> 3 & 15; b[1] = (s[2] & 7) << 1 | s[3] >> 7; b[2] = s[3] >> 3 & 15;
        d = far[(s[3] & 4) | (s[3] & 1) << 1 | ((a[0] << 8 | a[1] << 4 | a[2]) >= (b[0] << 8 | b[1] << 4 | b[2]))];
    }
    for (int k = 0; k < 3; k++) {
        const int p = a[k] * 17, q = b[k] * 17;
        four[0][k] = (uint8_t)(kind == 1 ? p : byte(p + d)); four[1][k] = (uint8_t)byte(kind == 1 ? q + d : p - d);
        four[2][k] = (uint8_t)(kind == 1 ? q : byte(q + d)); four[3][k] = (uint8_t)byte(q - d);
    }
    const uint32_t bits = (uint32_t)s[4] << 24 | s[5] << 16 | s[6] << 8 | s[7];
    for (int x = 0; x < 4; x++) for (int y = 0; y < 4; y++) memcpy(rgb[4 * y + x], four[(bits >> (4 * x + y + 15) & 2) | (bits >> (4 * x + y) & 1)], 3);
}
static void pixels_to_bc1(const uint8_t rgb[16][3], uint8_t to[8]) { /* the line along which the colors change the most */
    int sum[3] = { 0, 0, 0 };
    float way[3], mean[3], c[6] = { 0, 0, 0, 0, 0, 0 }, lo = 0, hi = 0;
    for (int n = 0; n < 16; n++) for (int k = 0; k < 3; k++) sum[k] += rgb[n][k];
    for (int k = 0; k < 3; k++) mean[k] = (float)sum[k] * 0.0625f;
    for (int n = 0; n < 16; n++) {
        const float r = (float)rgb[n][0] - mean[0], g = (float)rgb[n][1] - mean[1], b = (float)rgb[n][2] - mean[2];
        c[0] += r * r; c[1] += r * g; c[2] += r * b; c[3] += g * g; c[4] += g * b; c[5] += b * b;
    }
    if (c[0] >= c[3] && c[0] >= c[5]) { way[0] = c[0]; way[1] = c[1]; way[2] = c[2]; }
    else if (c[3] >= c[5]) { way[0] = c[1]; way[1] = c[3]; way[2] = c[4]; }
    else { way[0] = c[2]; way[1] = c[4]; way[2] = c[5]; }
    for (int round = 0; round < 4; round++) {
        const float r = way[0], g = way[1], b = way[2], x = r * c[0] + g * c[1] + b * c[2], y = r * c[1] + g * c[3] + b * c[4], z = r * c[2] + g * c[4] + b * c[5];
        const float X = x < 0 ? -x : x, Y = y < 0 ? -y : y, Z = z < 0 ? -z : z, most = X > Y ? X > Z ? X : Z : Y > Z ? Y : Z;
        if (most <= 0) break;
        way[0] = x / most; way[1] = y / most; way[2] = z / most;
    }
    const float len = way[0] * way[0] + way[1] * way[1] + way[2] * way[2], one = len > 0 ? 1 / len : 0;
    for (int n = 0; n < 16; n++) {
        const float at = (((float)rgb[n][0] - mean[0]) * way[0] + ((float)rgb[n][1] - mean[1]) * way[1] + ((float)rgb[n][2] - mean[2]) * way[2]) * one;
        if (at < lo) lo = at;
        if (at > hi) hi = at;
    }
#define SIDE(e, k, top) WHOLE((mean[k] + (e) * way[k]) * (top / 255.f) + 0.5f, top)
    uint32_t c0 = (uint32_t)(SIDE(hi, 0, 31) << 11 | SIDE(hi, 1, 63) << 5 | SIDE(hi, 2, 31)), c1 = (uint32_t)(SIDE(lo, 0, 31) << 11 | SIDE(lo, 1, 63) << 5 | SIDE(lo, 2, 31)), index = 0;
    if (c0 < c1) { const uint32_t t = c0; c0 = c1; c1 = t; }
    if (c0 != c1) {
        const int r = RED(c1), g = GREEN(c1), b = BLUE(c1), er = RED(c0) - r, eg = GREEN(c0) - g, eb = BLUE(c0) - b, whole = er * er + eg * eg + eb * eb;
        for (int n = 0; n < 16; n++) {
            const int at = 6 * ((rgb[n][0] - r) * er + (rgb[n][1] - g) * eg + (rgb[n][2] - b) * eb);
            index |= (at < whole ? 1u : at < 3 * whole ? 3u : at < 5 * whole ? 2u : 0u) << 2 * n;
        }
    }
    to[0] = (uint8_t)c0; to[1] = (uint8_t)(c0 >> 8); to[2] = (uint8_t)c1; to[3] = (uint8_t)(c1 >> 8);
    to[4] = (uint8_t)index; to[5] = (uint8_t)(index >> 8); to[6] = (uint8_t)(index >> 16); to[7] = (uint8_t)(index >> 24);
}
void etc2_to_bc1(const uint8_t from[8], uint8_t to[8]) {
    uint8_t rgb[16][3];
    if (!etc2_kind(from)) { etc1_to_bc1(from, to); return; }
    etc2_pixels(from, rgb);
    pixels_to_bc1((const uint8_t (*)[3])rgb, to);
}
/* The transparency: eight values around one, against eight in a row between two (or six, with 0 and 255 apart). */
static void eac_to_bc4(const uint8_t from[8], uint8_t to[8]) {
    static const int8_t around[16][8] = {
        { -3, -6, -9, -15, 2, 5, 8, 14 }, { -3, -7, -10, -13, 2, 6, 9, 12 }, { -2, -5, -8, -13, 1, 4, 7, 12 }, { -2, -4, -6, -13, 1, 3, 5, 12 }, { -3, -6, -8, -12, 2, 5, 7, 11 }, { -3, -7, -9, -11, 2, 6, 8, 10 },
        { -4, -7, -8, -11, 3, 6, 7, 10 }, { -3, -5, -8, -11, 2, 4, 7, 10 }, { -2, -6, -8, -10, 1, 5, 7, 9 }, { -2, -5, -8, -10, 1, 4, 7, 9 }, { -2, -4, -8, -10, 1, 3, 7, 9 }, { -2, -5, -7, -10, 1, 4, 6, 9 },
        { -3, -4, -7, -10, 2, 3, 6, 9 }, { -1, -2, -3, -10, 0, 1, 2, 9 }, { -4, -6, -8, -9, 3, 5, 7, 8 }, { -3, -5, -7, -9, 2, 4, 6, 8 } };
    const uint32_t high = (uint32_t)from[2] << 16 | from[3] << 8 | from[4], low = (uint32_t)from[5] << 16 | from[6] << 8 | from[7];   /* by columns, the first one highest */
    const int8_t *add = around[from[1] & 15];
    const int base = from[0], times = from[1] >> 4;
    uint32_t used = 0, first = 0, second = 0;
    uint8_t value[8], best[2][8], ends[2][2];
    int wrong[2] = { 0, 0 };
    for (int k = 0; k < 8; k++) value[k] = (uint8_t)byte(base + add[k] * times);
    for (int k = 0; k < 24; k += 3) used |= 1u << (high >> k & 7) | 1u << (low >> k & 7);
    int least = 255, most = 0, least6 = 255, most6 = 0;
    for (int k = 0; k < 8; k++) if (used >> k & 1) {
        const int v = value[k];
        if (v < least) least = v;
        if (v > most) most = v;
        if (v && v < least6) least6 = v;
        if (v < 255 && v > most6) most6 = v;
    }
    if (least == most) { to[0] = to[1] = (uint8_t)least; memset(to + 2, 0, 6); return; }
    if (least6 > most6) least6 = most6 = 128;                        /* only 0 and 255 */
    ends[0][0] = (uint8_t)most; ends[0][1] = (uint8_t)least; ends[1][0] = (uint8_t)least6; ends[1][1] = (uint8_t)most6;
    for (int way = 0; way < ((least == 0 || most == 255) ? 2 : 1); way++) {
        const int a = ends[way][0], b = ends[way][1], parts = way ? 5 : 7;
        int level[8] = { a, b };
        for (int k = 1; k < parts; k++) level[k + 1] = ((parts - k) * a + k * b + parts / 2) / parts;
        if (way) { level[6] = 0; level[7] = 255; }
        for (int k = 0; k < 8; k++) if (used >> k & 1) {
            int near = 1000;
            for (int n = 0; n < 8; n++) { const int d = level[n] - value[k], e = d < 0 ? -d : d; if (e < near) { near = e; best[way][k] = (uint8_t)n; } }
            wrong[way] += near * near;
        }
        if (!wrong[way]) { if (way) wrong[0] = 1; break; }
    }
    const int way = (least == 0 || most == 255) && wrong[0] && wrong[1] < wrong[0];
    for (int x = 0; x < 4; x++) for (int y = 0; y < 4; y++) {
        const int at = 21 - 3 * (4 * (x & 1) + y), n = 4 * y + x;
        const uint32_t v = best[way][(x < 2 ? high : low) >> at & 7];
        if (n < 8) first |= v << 3 * n; else second |= v << 3 * (n - 8);
    }
    to[0] = ends[way][0]; to[1] = ends[way][1];
    for (int k = 0; k < 3; k++) { to[2 + k] = (uint8_t)(first >> 8 * k); to[5 + k] = (uint8_t)(second >> 8 * k); }
}
void etc2_to_bc3(const uint8_t from[16], uint8_t to[16]) {
    eac_to_bc4(from, to);
    if (!to[0] && !to[1] && !to[2]) memset(to + 8, 0, 8);            /* nothing is seen of its color */
    else etc2_to_bc1(from + 8, to + 8);
}
