/* The same source is built twice: natively, and for ARM64 and then recompiled.
 * Kinds of work a 2D game does each frame, plus calls and one that only checks correctness. */
#include <stdint.h>
#include <stddef.h>
#define EXPORT __attribute__((visibility("default"), noinline))

/* 1. entities behind pointers, updated through virtual calls */
typedef struct Ent Ent;
struct Ent { uint32_t (*tick)(Ent *, uint32_t); Ent *next; float x, y, vx, vy; int32_t hp; uint32_t state; };
static uint32_t walk(Ent *e, uint32_t t) {
    e->x += e->vx * 0.0166f; e->y += e->vy * 0.0166f;
    if (e->x > 800.0f || e->x < 0.0f) e->vx = -e->vx;
    if (e->y > 600.0f || e->y < 0.0f) e->vy = -e->vy;
    return (uint32_t)(int32_t)(e->x * 16.0f) ^ t;
}
static uint32_t eat(Ent *e, uint32_t t) {
    if (--e->hp < 0) { e->hp = 40 + (int32_t)(t & 15); e->state = e->state * 1103515245u + 12345u; }
    return e->state >> 7;
}
static uint32_t idle(Ent *e, uint32_t t) { return e->state++ ^ (t << 3); }
static uint32_t (*const ticks[3])(Ent *, uint32_t) = { walk, eat, idle };
EXPORT uint32_t k_entities(void *mem, uint32_t n, uint32_t frames) {
    Ent *e = mem;
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < n; i++) {
        e[i].tick = ticks[i % 3]; e[i].next = i + 1 < n ? &e[(i * 7 + 1) % n] : NULL;
        e[i].x = (float)(i * 13 % 800); e[i].y = (float)(i * 7 % 600);
        e[i].vx = (float)(int)(i % 90) - 45.0f; e[i].vy = (float)(int)(i % 50) - 25.0f;
        e[i].hp = (int32_t)(i % 40); e[i].state = i;
    }
    for (uint32_t f = 0; f < frames; f++)
        for (uint32_t i = 0; i < n; i++) h = (h ^ e[i].tick(&e[i], f)) * 16777619u;
    for (uint32_t k = 0; k < n && e; k++) { h += e->state; e = e->next; }
    return h;
}

/* 2. sprite corners through a 2x3 matrix into a vertex buffer */
typedef struct { float x, y, u, v; uint32_t rgba; } Vtx;
EXPORT uint32_t k_sprites(void *mem, uint32_t n, uint32_t frames) {
    Vtx *o = mem;
    float s = 0.0f, c = 1.0f;
    for (uint32_t f = 0; f < frames; f++) {
        float ns = s * 0.9998f + c * 0.02f, nc = c * 0.9998f - s * 0.02f;
        s = ns; c = nc;
        for (uint32_t i = 0; i < n; i++) {
            float px = (float)(i & 255), py = (float)(i >> 8), w = 32.0f + (float)(i & 7);
            for (int k = 0; k < 4; k++) {
                float lx = (k & 1) ? w : 0.0f, ly = (k & 2) ? w : 0.0f;
                o[i * 4 + k] = (Vtx){ lx * c - ly * s + px, lx * s + ly * c + py,
                                      (k & 1) ? 1.0f : 0.0f, (k & 2) ? 1.0f : 0.0f, 0xff000000u | i };
            }
        }
    }
    uint32_t h = 0;
    for (uint32_t i = 0; i < n * 4; i++) h = h * 31 + (uint32_t)(int32_t)(o[i].x * 8.0f) + (uint32_t)(int32_t)(o[i].y * 8.0f) + o[i].rgba;
    return h;
}

/* 3. bytes: an LZ-style copy loop, as in resource loading */
EXPORT uint32_t k_unpack(void *mem, uint32_t n, uint32_t frames) {
    uint8_t *d = mem;
    uint32_t h = 0;
    for (uint32_t f = 0; f < frames; f++) {
        uint32_t seed = f * 2654435761u + 1, p = 0;
        for (; p < 64; p++) d[p] = (uint8_t)(seed >> (p & 15));
        while (p + 80 < n) {
            seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
            uint32_t len = 3 + (seed & 31), dist = 1 + (seed >> 8 & 63);
            if (seed & 0x80000000u) while (len--) d[p++] = (uint8_t)(seed >> (len & 15));
            else while (len--) { d[p] = d[p - dist]; p++; }
        }
        for (uint32_t i = 0; i < p; i++) h = (h ^ d[i]) * 16777619u;
    }
    return h;
}

/* 4. 64-bit hashing: the worst case on a 32-bit CPU */
EXPORT uint32_t k_hash64(void *mem, uint32_t n, uint32_t frames) {
    uint64_t *d = mem, h = 0x9e3779b97f4a7c15ull;
    for (uint32_t i = 0; i < n; i++) d[i] = i * 0xff51afd7ed558ccdull;
    for (uint32_t f = 0; f < frames; f++)
        for (uint32_t i = 0; i < n; i++) { h ^= d[i]; h *= 0xc4ceb9fe1a85ec53ull; h ^= h >> 33; h = h << 27 | h >> 37; }
    return (uint32_t)(h ^ h >> 32);
}

/* 5. every way of passing things: many arguments, floats, structs by value and by hidden
 *    pointer, recursion, tail calls, 128-bit returns, values kept across calls */
typedef struct { float a, b, c, d; } F4;
typedef struct { uint64_t v[4]; } Big;
typedef struct { uint64_t lo, hi; } Pair;
#define NOINLINE __attribute__((noinline))
static NOINLINE uint32_t many(uint32_t a, uint64_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g, uint32_t h, uint32_t i, uint64_t j) {
    return a + (uint32_t)(b >> 3) * 3 + c * 5 + d * 7 + e * 11 + f * 13 + g * 17 + h * 19 + i * 23 + (uint32_t)(j >> 32) * 29;
}
static NOINLINE F4 f4(float a, double b, float c, F4 p) { return (F4){ a + p.d, (float)b + p.c, c - p.b, p.a * 0.5f }; }
static NOINLINE Big big(uint64_t s) { return (Big){ { s, s * 3, s ^ 0xffff0000ffffull, ~s } }; }
static NOINLINE Pair pair(uint64_t a, uint64_t b) { return (Pair){ a - b, a ^ b }; }
static NOINLINE uint32_t leaf(uint32_t a, uint32_t b) { return a * 31 + b; }
static NOINLINE uint32_t tail2(uint32_t a, uint32_t b) { return leaf(b + 1, a); }
static NOINLINE uint32_t fib(uint32_t n) { return n < 2 ? n + 1 : fib(n - 1) + fib(n - 2) * 3; }
static NOINLINE double mix(double x, uint32_t n) { return n ? mix(x * 0.75 + n, n - 1) + x * 0.125 : x; }
static uint32_t (*const ptrs[2])(uint32_t, uint32_t) = { leaf, tail2 };
EXPORT uint32_t k_calls(void *mem, uint32_t n, uint32_t frames) {
    uint32_t h = 7;
    (void)mem;
    for (uint32_t f = 0; f < frames; f++) for (uint32_t i = 0; i < n; i++) {
        uint32_t k1 = h * 3, k2 = h ^ i;
        F4 p = f4((float)i, (double)f, 3.0f, (F4){ (float)(h & 255), 2.0f, 5.0f, 1.5f });
        Big b = big(((uint64_t)h << 32) + i);
        Pair q = pair(b.v[1], b.v[3]);
        h = many(h, b.v[0], i, k1, k2, f, 6, 7, (uint32_t)b.v[2], q.hi);
        h += ptrs[(h >> 5) & 1](k1, k2) + (uint32_t)q.lo + fib(i & 7);
        h ^= (uint32_t)(int32_t)(p.a + p.b * 4.0f + p.c + p.d) + (uint32_t)(int32_t)mix((double)(h & 1023), i & 7) + k1 + k2;
    }
    return h;
}

/* the high half of a 128-bit product: umulh on ARM64, by hand where there is no __int128 */
static inline uint64_t mulhi(uint64_t a, uint64_t b) {
#ifdef __SIZEOF_INT128__
    return (uint64_t)(((unsigned __int128)a * b) >> 64);
#else
    uint64_t al = (uint32_t)a, ah = a >> 32, bl = (uint32_t)b, bh = b >> 32;
    uint64_t m = ah * bl + (al * bl >> 32), n = al * bh + (uint32_t)m;
    return ah * bh + (m >> 32) + (n >> 32);
#endif
}

/* 6. correctness only: edge cases of arithmetic, flags, bit fields and conversions */
EXPORT uint32_t k_edges(void *mem, uint32_t n, uint32_t frames) {
    static const uint64_t v[] = { 0, 1, 2, 7, 0x7f, 0x80, 0xffff, 0x7fffffff, 0x80000000u, 0xffffffffu, 0x100000000ull,
                                  0x7fffffffffffffffull, 0x8000000000000000ull, 0xffffffffffffffffull, 0x123456789abcdef0ull };
    enum { N = sizeof v / sizeof *v };
    (void)mem;
    uint64_t h = 1469598103934665603ull;
#define MIX(e) (h = (h ^ (uint64_t)(e)) * 1099511628211ull)
    for (uint32_t r = 0; r < frames; r++) for (uint32_t i = 0; i < N; i++) for (uint32_t j = 0; j < N; j++) {
        uint64_t a = v[i] + r, b = v[j]; int64_t sa = (int64_t)a, sb = (int64_t)b;
        uint32_t a4 = (uint32_t)a, b4 = (uint32_t)b; int32_t sa4 = (int32_t)a4, sb4 = (int32_t)b4;
        MIX(a + b); MIX(a - b); MIX(a * b); MIX(a4 * b4); MIX((uint64_t)a4 * b4); MIX((int64_t)sa4 * sb4);
        MIX(a < b); MIX(sa < sb); MIX(a4 <= b4); MIX(sa4 > sb4); MIX(a == b || sa4 >= sb4); MIX(a > 5 && b4 < 9 && sa < sb);
        if (b) { MIX(a / b); MIX(a % b); } if (b4) MIX(a4 / b4);
        if (sb && sb != -1) MIX(sa / sb); if (sb4 && sb4 != -1) MIX(sa4 % sb4);
        MIX(a >> (j & 63)); MIX(sa >> (j & 63)); MIX(a << (i & 63)); MIX(sa4 >> (j & 31)); MIX(a4 >> (i & 31) | a4 << (-i & 31));
        MIX((int8_t)a); MIX((int16_t)b); MIX(sa4); MIX(a >> 5 & 0x3ff); MIX((a & ~0xff0ull) | (b & 0xff) << 4);
        MIX(__builtin_bswap64(a)); MIX(__builtin_bswap32(b4)); MIX(a ? __builtin_clzll(a) : 64); MIX(a4 ? __builtin_ctz(a4) : 32);
        MIX(mulhi(a, b));
        double x = (double)sa4 * 0.5, y = (double)b4; float z = (float)x;
        MIX((int64_t)(x + y)); MIX((int32_t)(z * 0.25f)); MIX(x < y); MIX(x >= y); MIX((uint32_t)(y * 0.5)); MIX((int64_t)((x > y ? x : y) - 1.5));
        switch ((a4 ^ b4) % 9) { case 0: MIX(3); break; case 1: MIX(a); break; case 2: MIX(b + 9); break; case 3: MIX(~a); break;
            case 4: MIX(-sa); break; case 5: MIX(a & b); break; case 6: MIX(a | b); break; case 7: MIX(a ^ b); break; default: MIX(n); }
    }
    return (uint32_t)(h ^ h >> 32);
}
