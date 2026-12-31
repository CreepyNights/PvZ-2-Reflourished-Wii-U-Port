#include "texels.h"
#include <string.h>

/* where an element is inside its tile: the bits of x and y are mixed in an order that depends on its size */
static uint32_t within(uint32_t size, uint32_t x, uint32_t y) {
    switch (size) {
    case 1: return (x & 7) | (y & 2) << 2 | (y & 1) << 4 | (y & 4) << 3;
    case 2: return (x & 7) | (y & 7) << 3;
    case 4: return (x & 3) | (y & 1) << 2 | (x & 4) << 1 | (y & 6) << 3;
    default: return (x & 1) | (y & 1) << 1 | (x & 6) << 1 | (y & 6) << 3;
    }
}
void tiles_row(const Tiles *t, uint32_t x, uint32_t y, uint32_t n, const void *row) {
    const uint32_t size = t->size, run = size < 4 ? 8 : size < 8 ? 4 : 2, bytes = run * size;   /* so many follow each other */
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
