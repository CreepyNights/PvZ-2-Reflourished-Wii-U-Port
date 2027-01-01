/* What translated code needs: the guest's registers, its little-endian memory, its arithmetic. */
#ifndef GUEST_H
#define GUEST_H
#include <stdint.h>
#include <string.h>

/* A 128-bit register: q[0] is the low half, and s and d are its lowest lanes on either host.
 * ARM64's lane i is at b[I8(i)], h[I16(i)], w[I32(i)], q[i]. */
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define FREG_S struct { uint32_t hi_; float s; }
#define I8(i) ((i) ^ 7)
#define I16(i) ((i) ^ 3)
#define I32(i) ((i) ^ 1)
#else
#define FREG_S struct { float s; uint32_t hi_; }
#define I8(i) (i)
#define I16(i) (i)
#define I32(i) (i)
#endif
typedef union { FREG_S; double d; uint64_t raw; uint64_t q[2]; uint32_t w[4]; uint16_t h[8]; uint8_t b[16];
                float fs[4]; double fd[2]; } freg;
typedef struct { uint64_t x[32]; freg f[32]; uint64_t tls; uint32_t nzcv; } Ctx;   /* x[31] is sp; tls is tpidr_el0 */
typedef struct { uint32_t va; void (*fn)(Ctx *); const char *name; } GuestFn;
typedef struct { uint32_t at, target; } GuestReloc;

extern uint32_t guest_base;                                      /* where the library's image is loaded */
#define GUEST(va) ((uint64_t)(uint32_t)(guest_base + (va)))
void guest_trap(uint32_t va) __attribute__((noreturn));
extern void (*host_say)(const char *line);                       /* where messages go: standard error unless changed */
void host_sayf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void guest_stop(const char *why) __attribute__((noreturn));
typedef struct { const char *name; void (*stub)(Ctx *); int kind; } GuestImport;   /* 0 code, 1 data, 2 optional */
void guest_import(Ctx *c, uint32_t k);                           /* the host's version of import k */
void (*guest_find_import(const char *name))(Ctx *);              /* runtime/imports.c */
extern const uint32_t guest_image_size;
#define HOST_FNS 1024
extern void (**guest_table)(Ctx *);                              /* one slot per guest instruction, and HOST_FNS more */
uint32_t guest_export(void (*fn)(Ctx *));                        /* a guest address that calls fn */
void guest_call_other(Ctx *c, uint32_t va);                      /* an address without a function of its own */
static inline void guest_call(Ctx *c, uint32_t addr) {           /* call through a function pointer */
    uint32_t va = addr - guest_base;
    void (*fn)(Ctx *) = va < guest_image_size + 4 * HOST_FNS && !(va & 3) ? guest_table[va >> 2] : 0;
    if (fn) fn(c); else guest_call_other(c, va);
}

#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define LE16(v) __builtin_bswap16(v)
#define LE32(v) __builtin_bswap32(v)
#else
#define LE16(v) (v)
#define LE32(v) (v)
#endif
/* Host addresses are 32-bit; the tests also run on a 32-bit host, so no pointer is truncated. */
#define PTR(T, a) ((T *)(uintptr_t)(uint32_t)(a))
typedef uint16_t __attribute__((may_alias)) a16;
typedef uint32_t __attribute__((may_alias)) a32;

static inline uint8_t  ldu8 (uint32_t a) { return *PTR(uint8_t, a); }
static inline int8_t   lds8 (uint32_t a) { return (int8_t)ldu8(a); }
static inline uint16_t ldu16(uint32_t a) { return LE16(*PTR(a16, a)); }
static inline int16_t  lds16(uint32_t a) { return (int16_t)ldu16(a); }
static inline uint32_t ldu32(uint32_t a) { return LE32(*PTR(a32, a)); }
static inline int32_t  lds32(uint32_t a) { return (int32_t)ldu32(a); }
static inline uint64_t ldu64(uint32_t a) { return ldu32(a) | (uint64_t)ldu32(a + 4) << 32; }
static inline void stu8 (uint32_t a, uint8_t v)  { *PTR(uint8_t, a) = v; }
static inline void stu16(uint32_t a, uint16_t v) { *PTR(a16, a) = LE16(v); }
static inline void stu32(uint32_t a, uint32_t v) { *PTR(a32, a) = LE32(v); }
static inline void stu64(uint32_t a, uint64_t v) { stu32(a, (uint32_t)v); stu32(a + 4, (uint32_t)(v >> 32)); }

/* PowerPC moves bits between integer and FP registers through memory. The volatile slot makes each
 * move its own short trip; without it GCC tends to keep the whole variable in memory. */
static inline float    bits2f32(uint32_t v) {
    if (__builtin_constant_p(v)) { float f; memcpy(&f, &v, 4); return f; }
    volatile union { uint32_t u; float f; } t; t.u = v; return t.f;
}
static inline double   bits2f64(uint64_t v) { double f; memcpy(&f, &v, 8); return f; }
static inline uint32_t f2bits32(float f)  { volatile union { uint32_t u; float f; } t; t.f = f; return t.u; }
static inline uint64_t f2bits64(double f) { uint64_t v; memcpy(&v, &f, 8); return v; }
static inline float  ldf32(uint32_t a) { return bits2f32(ldu32(a)); }
static inline float half_to_float(uint32_t h) {
    uint32_t s = (h & 0x8000) << 16, e = h >> 10 & 31, m = h & 1023;
    if (e == 31) return bits2f32(s | 0x7f800000u | m << 13 | (m ? 0x400000u : 0));
    if (e) return bits2f32(s | (e + 112) << 23 | m << 13);
    float v = (float)m * 0x1p-24f;
    return s ? -v : v;
}
static inline uint32_t float_to_half(float f) {                  /* to nearest, ties to even */
    uint32_t v = f2bits32(f), s = v >> 16 & 0x8000, a = v & 0x7fffffffu;
    if (a > 0x7f800000u) return s | 0x7e00 | (a >> 13 & 0x1ff);
    if (a >= 0x477ff000u) return s | 0x7c00;
    if (a >= 0x38800000u) { a += 0xfff + (a >> 13 & 1); return s | ((a - 0x38000000u) >> 13); }
    uint32_t e = a >> 23, m = (a & 0x7fffffu) | 0x800000u, n = 126 - e;
    if (e < 102) return s;
    return s | ((m >> n) + ((m & ((1u << n) - 1)) + (m >> n & 1) > 1u << (n - 1)));
}
static inline double ldf64(uint32_t a) { return bits2f64(ldu64(a)); }
static inline void stf32(uint32_t a, float v)  { stu32(a, f2bits32(v)); }
static inline void stf64(uint32_t a, double v) { stu64(a, f2bits64(v)); }

#define SH(w) \
static inline uint##w##_t lsl##w(uint##w##_t v, unsigned n) { return v << n; } \
static inline uint##w##_t lsr##w(uint##w##_t v, unsigned n) { return v >> n; } \
static inline uint##w##_t asr##w(uint##w##_t v, unsigned n) { return (uint##w##_t)((int##w##_t)v >> n); } \
static inline uint##w##_t ror##w(uint##w##_t v, unsigned n) { return n ? v >> n | v << (w - n) : v; } \
static inline uint##w##_t extr##w(uint##w##_t h, uint##w##_t l, unsigned n) { return n ? l >> n | h << (w - n) : l; } \
static inline uint##w##_t udiv##w(uint##w##_t a, uint##w##_t b) { return b ? a / b : 0; } \
static inline uint##w##_t sdiv##w(uint##w##_t a, uint##w##_t b) { \
    return !b ? 0 : b == (uint##w##_t)-1 ? 0 - a : (uint##w##_t)((int##w##_t)a / (int##w##_t)b); }
SH(32) SH(64)

static inline uint32_t clz32(uint32_t v) { return v ? (uint32_t)__builtin_clz(v) : 32; }
static inline uint64_t clz64(uint64_t v) { return v ? (uint64_t)__builtin_clzll(v) : 64; }
static inline uint32_t rev_32(uint32_t v) { return __builtin_bswap32(v); }
static inline uint64_t rev_64(uint64_t v) { return __builtin_bswap64(v); }
static inline uint32_t rev16_32(uint32_t v) { return (v & 0xff00ff00u) >> 8 | (v & 0x00ff00ffu) << 8; }
static inline uint64_t rev16_64(uint64_t v) { return (uint64_t)rev16_32((uint32_t)(v >> 32)) << 32 | rev16_32((uint32_t)v); }
static inline uint32_t rbit_32(uint32_t v) {
    v = (v >> 1 & 0x55555555u) | (v & 0x55555555u) << 1;
    v = (v >> 2 & 0x33333333u) | (v & 0x33333333u) << 2;
    v = (v >> 4 & 0x0f0f0f0fu) | (v & 0x0f0f0f0fu) << 4;
    return __builtin_bswap32(v);
}
static inline uint64_t rbit_64(uint64_t v) { return (uint64_t)rbit_32((uint32_t)v) << 32 | rbit_32((uint32_t)(v >> 32)); }
static inline uint64_t umulh(uint64_t a, uint64_t b) {
    uint64_t al = (uint32_t)a, ah = a >> 32, bl = (uint32_t)b, bh = b >> 32;
    uint64_t m = ah * bl + (al * bl >> 32), n = al * bh + (uint32_t)m;
    return ah * bh + (m >> 32) + (n >> 32);
}
static inline uint64_t smulh(uint64_t a, uint64_t b) {
    return umulh(a, b) - ((int64_t)a < 0 ? b : 0) - ((int64_t)b < 0 ? a : 0);
}

/* nzcv: N=8 Z=4 C=2 V=1, as in the instruction's immediate */
#define FL(w) \
static inline uint32_t f_sub##w(uint##w##_t a, uint##w##_t b) { uint##w##_t r = a - b; \
    return (uint32_t)(r >> (w - 1)) << 3 | (r == 0) << 2 | (a >= b) << 1 | (uint32_t)(((a ^ b) & (a ^ r)) >> (w - 1)); } \
static inline uint32_t f_add##w(uint##w##_t a, uint##w##_t b) { uint##w##_t r = a + b; \
    return (uint32_t)(r >> (w - 1)) << 3 | (r == 0) << 2 | (r < a) << 1 | (uint32_t)((~(a ^ b) & (a ^ r)) >> (w - 1)); } \
static inline uint32_t f_logic##w(uint##w##_t a, uint##w##_t b) { (void)b; \
    return (uint32_t)(a >> (w - 1)) << 3 | (a == 0) << 2; }
FL(32) FL(64)
#define ADC(w) static inline uint32_t f_adc##w(uint##w##_t a, uint##w##_t b, uint32_t in) { \
    uint##w##_t t = a + b, r = t + in; \
    return (uint32_t)(r >> (w - 1)) << 3 | (r == 0) << 2 | (t < a || r < t) << 1 | (uint32_t)((~(a ^ b) & (a ^ r)) >> (w - 1)); }
ADC(32) ADC(64)
static inline uint32_t f_fcmp(double a, double b) { return a == b ? 6 : a < b ? 8 : a > b ? 2 : 3; }
static inline int cc_eq(uint32_t f) { return f >> 2 & 1; }
static inline int cc_hs(uint32_t f) { return f >> 1 & 1; }
static inline int cc_mi(uint32_t f) { return f >> 3 & 1; }
static inline int cc_vs(uint32_t f) { return f & 1; }
static inline int cc_hi(uint32_t f) { return (f & 6) == 2; }
static inline int cc_ge(uint32_t f) { return (f >> 3 & 1) == (f & 1); }
static inline int cc_gt(uint32_t f) { return !(f & 4) && cc_ge(f); }
static inline int cc_ne(uint32_t f) { return !cc_eq(f); }
static inline int cc_lo(uint32_t f) { return !cc_hs(f); }
static inline int cc_pl(uint32_t f) { return !cc_mi(f); }
static inline int cc_vc(uint32_t f) { return !cc_vs(f); }
static inline int cc_ls(uint32_t f) { return !cc_hi(f); }
static inline int cc_lt(uint32_t f) { return !cc_ge(f); }
static inline int cc_le(uint32_t f) { return !cc_gt(f); }

/* AArch64 saturates and turns NaN into 0; C leaves both undefined */
#if defined __powerpc__ || defined __PPC__   /* devkitPPC only has the second */
static inline uint32_t fcvtzs32(double v) {                       /* fctiwz saturates as ARM64 does, NaN aside */
    volatile union { double d; uint32_t w[2]; } t;
    double r;
    if (v != v) return 0;
    __asm__("fctiwz %0,%1" : "=d"(r) : "d"(v));
    t.d = r;
    return t.w[1];
}
#else
static inline uint32_t fcvtzs32(double v) { return v != v ? 0 : v >= 2147483647.0 ? 0x7fffffffu : v <= -2147483648.0 ? 0x80000000u : (uint32_t)(int32_t)v; }
#endif
static inline uint32_t fcvtzu32(double v) { return !(v > 0) ? 0 : v >= 4294967295.0 ? 0xffffffffu : (uint32_t)v; }
static inline uint64_t fcvtzs64(double v) { return v != v ? 0 : v >= 9223372036854775808.0 ? INT64_MAX : v <= -9223372036854775808.0 ? (uint64_t)INT64_MIN : (uint64_t)(int64_t)v; }
static inline uint64_t fcvtzu64(double v) { return !(v > 0) ? 0 : v >= 18446744073709551616.0 ? UINT64_MAX : (uint64_t)v; }
#define SNANf(v) (!(f2bits32(v) >> 22 & 1))                      /* a signalling NaN is never ignored, and comes out quiet */
#define SNAN(v) (!(f2bits64(v) >> 51 & 1))
#define MINMAX(sfx, T) \
static inline T g_fmin##sfx(T a, T b) { return a != a ? a : b != b ? b : a == b ? (__builtin_signbit(a) ? a : b) : a < b ? a : b; } \
static inline T g_fmax##sfx(T a, T b) { return a != a ? a : b != b ? b : a == b ? (__builtin_signbit(a) ? b : a) : a > b ? a : b; } \
static inline T g_fminnm##sfx(T a, T b) { return a != a ? (SNAN##sfx(a) ? a + a : b) : b != b ? (SNAN##sfx(b) ? b + b : a) : g_fmin##sfx(a, b); } \
static inline T g_fmaxnm##sfx(T a, T b) { return a != a ? (SNAN##sfx(a) ? a + a : b) : b != b ? (SNAN##sfx(b) ? b + b : a) : g_fmax##sfx(a, b); }
MINMAX(, double) MINMAX(f, float)
#define VSH(w) \
static inline uint##w##_t g_ushl##w(uint##w##_t v, int n) { \
    return n >= w || n <= -w ? 0 : n >= 0 ? (uint##w##_t)(v << n) : (uint##w##_t)(v >> -n); } \
static inline uint##w##_t g_sshl##w(uint##w##_t v, int n) { \
    return n >= w ? 0 : n >= 0 ? (uint##w##_t)(v << n) : (uint##w##_t)((int##w##_t)v >> (n <= -w ? w - 1 : -n)); }
VSH(8) VSH(16) VSH(32) VSH(64)
/* shift right and round: the bit below the result decides; written so that nothing overflows */
#define RSHR(w) \
static inline uint##w##_t g_rshr##w##_u(uint##w##_t v, int n) { return (uint##w##_t)((n >= w ? 0 : v >> n) + (v >> (n - 1) & 1)); } \
static inline int##w##_t g_rshr##w##_s(uint##w##_t v, int n) { \
    int##w##_t s = (int##w##_t)v; return (int##w##_t)((s >> (n >= w ? w - 1 : n)) + (s >> (n - 1) & 1)); }
RSHR(8) RSHR(16) RSHR(32) RSHR(64)
static inline int64_t g_absdiff(int64_t a, int64_t b) { return a > b ? a - b : b - a; }
static inline int64_t g_sat(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline uint64_t g_satu(uint64_t v, uint64_t hi) { return v > hi ? hi : v; }
static inline uint64_t g_uqadd64(uint64_t a, uint64_t b) { return a + b < a ? ~0ull : a + b; }
static inline uint64_t g_uqsub64(uint64_t a, uint64_t b) { return a < b ? 0 : a - b; }
static inline uint64_t g_sqadd64(uint64_t a, uint64_t b) { uint64_t r = a + b; return ~(a ^ b) & (a ^ r) & 1ull << 63 ? (a >> 63) + (~0ull >> 1) : r; }
static inline uint32_t g_sqadd32(uint32_t a, uint32_t b) { return (uint32_t)g_sat((int64_t)(int32_t)a + (int32_t)b, INT32_MIN, INT32_MAX); }
static inline uint32_t g_sqsub32(uint32_t a, uint32_t b) { return (uint32_t)g_sat((int64_t)(int32_t)a - (int32_t)b, INT32_MIN, INT32_MAX); }
static inline uint64_t g_suqadd64(uint64_t t, uint64_t u) { return u > (~0ull >> 1) - t ? ~0ull >> 1 : t + u; }
static inline uint64_t g_usqadd64(uint64_t t, uint64_t s) { return s >> 63 ? (t < 0 - s ? 0 : t + s) : t + s < t ? ~0ull : t + s; }
static inline uint64_t g_sqsub64(uint64_t a, uint64_t b) { uint64_t r = a - b; return (a ^ b) & (a ^ r) & 1ull << 63 ? (a >> 63) + (~0ull >> 1) : r; }

/* shift by n, right if negative; v is a lane of w bits, extended */
static inline uint64_t g_shift(uint64_t v, int n, int w, int sg, int rnd, int sat) {
    uint64_t neg = sg ? 0 - (v >> 63) : 0, r;
    if (n < 0) {
        if (n < -w) return rnd ? 0 : neg;
        r = n == -64 ? neg : v >> -n | (n == 0 ? 0 : neg << (64 + n));
        return r + (rnd ? v >> (-n - 1) & 1 : 0);
    }
    if (!sat) return n < w ? v << n : 0;
    uint64_t top = !sg ? ~0ull >> (64 - w) : (~0ull >> (65 - w)) ^ neg;
    if (!v) return 0;
    if (n >= w) return top;
    r = v << n;
    if (w == 64) return (sg ? r >> n | (n ? (0 - (r >> 63)) << (64 - n) : 0) : r >> n) == v ? r : top;
    return neg ? ((int64_t)r < (int64_t)top ? top : r) : r > top ? top : r;
}
static inline uint16_t g_pmul8(uint8_t a, uint8_t b) {           /* a product without carries */
    uint32_t r = 0;
    for (int i = 0; i < 8; i++) r ^= b >> i & 1 ? (uint32_t)a << i : 0;
    return (uint16_t)r;
}
#define FMULX(sfx, T) \
static inline T g_fmulx##sfx(T a, T b) { \
    T r = a * b; \
    return r != r && a == a && b == b ? __builtin_copysign##sfx(2, a) * __builtin_copysign##sfx(1, b) : r; } \
static inline T g_frecps##sfx(T a, T b) { \
    return a * b != a * b && a == a && b == b ? 2 : __builtin_fma##sfx(-a, b, 2); } \
static inline T g_frsqrts##sfx(T a, T b) {                        /* (3 - ab) / 2, rounded once */ \
    if (a * b != a * b && a == a && b == b) return (T)1.5; \
    return __builtin_fabs##sfx(a) > 1 ? __builtin_fma##sfx(-a / 2, b, (T)1.5) : __builtin_fma##sfx(-a, b / 2, (T)1.5); }
FMULX(, double) FMULX(f, float)
double g_frecpe(double v), g_frsqrte(double v);                  /* the 8-bit estimates every ARM gives */
float g_frecpef(float v), g_frsqrtef(float v);
uint32_t g_urecpe(uint32_t v), g_ursqrte(uint32_t v);

/* Load/store-exclusive: the store is a compare-and-swap against the value the load read. A 32-bit CPU
 * has no 64-bit swap, so those take a lock, as ordered 64-bit stores do; plain ones to the same address
 * do not, and are two stores. */
#define ACQUIRE __atomic_thread_fence(__ATOMIC_ACQUIRE)
#define RELEASE __atomic_thread_fence(__ATOMIC_RELEASE)
void host_relax(unsigned n);                                     /* the n-th time a lock was found taken */
int guest_cas32(uint32_t *p, uint32_t want, uint32_t v);         /* host byte order */
static inline uint64_t ldx64(uint32_t a) {                       /* both halves at once: only the FPU can */
#if defined __powerpc__ || defined __PPC__   /* devkitPPC only has the second */
    union { double d; uint64_t u; } v;
    __asm__("lfd%U1%X1 %0,%1" : "=d"(v.d) : "m"(*PTR(uint64_t, a)));
    return __builtin_bswap64(v.u);
#else
    return ldu64(a);
#endif
}
void stl64(uint32_t a, uint64_t v);                              /* store-release */
int stx64(uint32_t a, uint64_t want, uint64_t v);
static inline uint32_t ldx32(uint32_t a) { return ldu32(a); }
static inline uint32_t ldx16(uint32_t a) { return ldu16(a); }
static inline uint32_t ldx8(uint32_t a)  { return ldu8(a); }
static inline int stx32(uint32_t a, uint64_t want, uint32_t v) { return guest_cas32(PTR(uint32_t, a), LE32((uint32_t)want), LE32(v)); }
static inline int stx_part(uint32_t a, uint32_t want, uint32_t v, uint32_t mask) {
    unsigned sh = (a & 3) * 8;                                   /* the word as the guest sees it */
    uint32_t old = ldu32(a & ~3u);
    if ((old >> sh & mask) != want) return 0;
    return guest_cas32(PTR(uint32_t, a & ~3u), LE32(old), LE32((old & ~(mask << sh)) | (v & mask) << sh));
}
static inline int stx16(uint32_t a, uint64_t want, uint64_t v) { return stx_part(a, (uint32_t)want, (uint32_t)v, 0xffff); }
static inline int stx8(uint32_t a, uint64_t want, uint64_t v)  { return stx_part(a, (uint32_t)want, (uint32_t)v, 0xff); }

float g_sqrtf(float v);
double g_sqrt(double v);

/* runtime/guest.c */
/* The compiler saves registers with small functions of its library while r12 is in use. Farther than 32 MiB, the linker calls
   through a jump that changes r12; so every file has its own copy, always near. */
#if defined __WIIU__ && defined __PPC__
__asm__(".section .text\n.balign 4\n"
    "_savegpr_14: stw 14,-72(11)\n"
    "_savegpr_15: stw 15,-68(11)\n"
    "_savegpr_16: stw 16,-64(11)\n"
    "_savegpr_17: stw 17,-60(11)\n"
    "_savegpr_18: stw 18,-56(11)\n"
    "_savegpr_19: stw 19,-52(11)\n"
    "_savegpr_20: stw 20,-48(11)\n"
    "_savegpr_21: stw 21,-44(11)\n"
    "_savegpr_22: stw 22,-40(11)\n"
    "_savegpr_23: stw 23,-36(11)\n"
    "_savegpr_24: stw 24,-32(11)\n"
    "_savegpr_25: stw 25,-28(11)\n"
    "_savegpr_26: stw 26,-24(11)\n"
    "_savegpr_27: stw 27,-20(11)\n"
    "_savegpr_28: stw 28,-16(11)\n"
    "_savegpr_29: stw 29,-12(11)\n"
    "_savegpr_30: stw 30,-8(11)\n"
    "_savegpr_31: stw 31,-4(11)\n"
    "blr\n"
    "_restgpr_14: lwz 14,-72(11)\n"
    "_restgpr_15: lwz 15,-68(11)\n"
    "_restgpr_16: lwz 16,-64(11)\n"
    "_restgpr_17: lwz 17,-60(11)\n"
    "_restgpr_18: lwz 18,-56(11)\n"
    "_restgpr_19: lwz 19,-52(11)\n"
    "_restgpr_20: lwz 20,-48(11)\n"
    "_restgpr_21: lwz 21,-44(11)\n"
    "_restgpr_22: lwz 22,-40(11)\n"
    "_restgpr_23: lwz 23,-36(11)\n"
    "_restgpr_24: lwz 24,-32(11)\n"
    "_restgpr_25: lwz 25,-28(11)\n"
    "_restgpr_26: lwz 26,-24(11)\n"
    "_restgpr_27: lwz 27,-20(11)\n"
    "_restgpr_28: lwz 28,-16(11)\n"
    "_restgpr_29: lwz 29,-12(11)\n"
    "_restgpr_30: lwz 30,-8(11)\n"
    "_restgpr_31: lwz 31,-4(11)\n"
    "blr\n"
    "_restgpr_14_x: lwz 14,-72(11)\n"
    "_restgpr_15_x: lwz 15,-68(11)\n"
    "_restgpr_16_x: lwz 16,-64(11)\n"
    "_restgpr_17_x: lwz 17,-60(11)\n"
    "_restgpr_18_x: lwz 18,-56(11)\n"
    "_restgpr_19_x: lwz 19,-52(11)\n"
    "_restgpr_20_x: lwz 20,-48(11)\n"
    "_restgpr_21_x: lwz 21,-44(11)\n"
    "_restgpr_22_x: lwz 22,-40(11)\n"
    "_restgpr_23_x: lwz 23,-36(11)\n"
    "_restgpr_24_x: lwz 24,-32(11)\n"
    "_restgpr_25_x: lwz 25,-28(11)\n"
    "_restgpr_26_x: lwz 26,-24(11)\n"
    "_restgpr_27_x: lwz 27,-20(11)\n"
    "_restgpr_28_x: lwz 28,-16(11)\n"
    "_restgpr_29_x: lwz 29,-12(11)\n"
    "_restgpr_30_x: lwz 30,-8(11)\n"
    "_restgpr_31_x: lwz 31,-4(11)\n"
    "lwz 0,4(11)\nmtlr 0\nmr 1,11\nblr\n"
    "_savefpr_14: stfd 14,-144(11)\n"
    "_savefpr_15: stfd 15,-136(11)\n"
    "_savefpr_16: stfd 16,-128(11)\n"
    "_savefpr_17: stfd 17,-120(11)\n"
    "_savefpr_18: stfd 18,-112(11)\n"
    "_savefpr_19: stfd 19,-104(11)\n"
    "_savefpr_20: stfd 20,-96(11)\n"
    "_savefpr_21: stfd 21,-88(11)\n"
    "_savefpr_22: stfd 22,-80(11)\n"
    "_savefpr_23: stfd 23,-72(11)\n"
    "_savefpr_24: stfd 24,-64(11)\n"
    "_savefpr_25: stfd 25,-56(11)\n"
    "_savefpr_26: stfd 26,-48(11)\n"
    "_savefpr_27: stfd 27,-40(11)\n"
    "_savefpr_28: stfd 28,-32(11)\n"
    "_savefpr_29: stfd 29,-24(11)\n"
    "_savefpr_30: stfd 30,-16(11)\n"
    "_savefpr_31: stfd 31,-8(11)\n"
    "blr\n"
    "_restfpr_14: lfd 14,-144(11)\n"
    "_restfpr_15: lfd 15,-136(11)\n"
    "_restfpr_16: lfd 16,-128(11)\n"
    "_restfpr_17: lfd 17,-120(11)\n"
    "_restfpr_18: lfd 18,-112(11)\n"
    "_restfpr_19: lfd 19,-104(11)\n"
    "_restfpr_20: lfd 20,-96(11)\n"
    "_restfpr_21: lfd 21,-88(11)\n"
    "_restfpr_22: lfd 22,-80(11)\n"
    "_restfpr_23: lfd 23,-72(11)\n"
    "_restfpr_24: lfd 24,-64(11)\n"
    "_restfpr_25: lfd 25,-56(11)\n"
    "_restfpr_26: lfd 26,-48(11)\n"
    "_restfpr_27: lfd 27,-40(11)\n"
    "_restfpr_28: lfd 28,-32(11)\n"
    "_restfpr_29: lfd 29,-24(11)\n"
    "_restfpr_30: lfd 30,-16(11)\n"
    "_restfpr_31: lfd 31,-8(11)\n"
    "blr\n"
    "_restfpr_14_x: lfd 14,-144(11)\n"
    "_restfpr_15_x: lfd 15,-136(11)\n"
    "_restfpr_16_x: lfd 16,-128(11)\n"
    "_restfpr_17_x: lfd 17,-120(11)\n"
    "_restfpr_18_x: lfd 18,-112(11)\n"
    "_restfpr_19_x: lfd 19,-104(11)\n"
    "_restfpr_20_x: lfd 20,-96(11)\n"
    "_restfpr_21_x: lfd 21,-88(11)\n"
    "_restfpr_22_x: lfd 22,-80(11)\n"
    "_restfpr_23_x: lfd 23,-72(11)\n"
    "_restfpr_24_x: lfd 24,-64(11)\n"
    "_restfpr_25_x: lfd 25,-56(11)\n"
    "_restfpr_26_x: lfd 26,-48(11)\n"
    "_restfpr_27_x: lfd 27,-40(11)\n"
    "_restfpr_28_x: lfd 28,-32(11)\n"
    "_restfpr_29_x: lfd 29,-24(11)\n"
    "_restfpr_30_x: lfd 30,-16(11)\n"
    "_restfpr_31_x: lfd 31,-8(11)\n"
    "lwz 0,4(11)\nmtlr 0\nmr 1,11\nblr\n"
    ".previous\n");
#endif

/* ---- the translated parts do not use what follows, so changing it does not mean compiling them again (build.py) */
typedef struct { const char *name; uint32_t start, end, init_at, init_count; } GuestLib;
typedef struct { const char *name; uint32_t va; } GuestData;
extern const uint32_t guest_image_bytes, guest_import_count, guest_import_base, guest_lib_count, guest_data_count;
extern const GuestLib guest_libs[];                              /* side by side in the image */
extern const GuestData guest_exports[];                          /* the variables they export; functions are in guest_fns */
extern const GuestImport guest_imports[];
extern const uint32_t guest_reloc_count, guest_fn_count;
extern const uint8_t guest_image[];
extern const GuestReloc guest_relocs[];
extern const GuestFn guest_fns[];
extern uint8_t guest_hooks[65536];                               /* by bits 2 to 17 of a function's address */
int guest_hooked(Ctx *c, uint32_t va);                           /* 1: another function has run in its place */
uint32_t guest_hook(uint32_t site, uint32_t replacement);        /* both guest addresses; gives one for the original */
uint64_t guest_ticks(void);
int guest_place(void);                                           /* load and link; 0: not enough memory */
int guest_construct(const char *lib);                            /* run its constructors, once; NULL: all that have not run */
int guest_load(void);                                            /* 0: not enough memory */
void guest_missing(void (*say)(const char *name));               /* the imports nobody provides */
uint32_t guest_alloc(uint32_t size);                             /* zeroed, 16-byte aligned */
uint32_t guest_symbol(const GuestLib *lib, const char *name);      /* its address, or 0; lib NULL: in any */
/* From a host function that calls more than once, or goes on after: what is called leaves its own stack pointer in c, and
 * without this each call would begin lower than the one before, until it wrote below the stack. */
static inline void guest_callback(Ctx *c, uint32_t f) { const uint64_t sp = c->x[31]; guest_call(c, f); c->x[31] = sp; }
uint64_t guest_apply(Ctx *c, uint32_t f, int nargs, const uint64_t *args);   /* from a host function; at most 8 arguments */
void guest_first(Ctx *c);                                        /* for calls from the host's first thread */
uint64_t guest_run(const char *name, int nargs, const uint64_t *args);
#endif
