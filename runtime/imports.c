/* C library functions the guest imports, called with the guest's registers.
 * Only functions that read and write bytes, or numbers in registers: nothing here shares a struct. */
#include "host.h"
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* Blocks are 16-byte aligned, as ARM64 code expects, and have some room after them: Android's sizes go in steps, and the
 * game is known to write past the end of some. They begin empty, as on a recent Android, which hides what is read before
 * it is written; large ones are left as they are, for it takes long. */
uint32_t guest_block(uint32_t size, uint32_t align) {
    void *p = size > 0x7fffff00u ? 0 : memalign(align < 16 ? 16 : align, size + 16);
    static int told, large;
    if (size >= 8u << 20 && large++ < 40) {
        host_sayf("the game asks for %u KiB at once", (unsigned)size >> 10);
#ifdef __WIIU__
        guest_where(0, ADDR(__builtin_frame_address(0)), 8);
#endif
    }
    if (!p && told++ < 5) host_sayf("no memory left for %u bytes", (unsigned)size);
    if (p && size <= 1u << 20) memset(p, 0, size + 16);
    return p ? ADDR(p) : 0;
}
void guest_unblock(uint32_t a) { if (a) free(PTR(void, a)); }
I(malloc) { RET(c->x[0] >> 32 ? 0 : guest_block(X(0), 16)); }
I(calloc) {
    uint64_t n = c->x[0] * c->x[1];
    uint32_t a = n >> 32 ? 0 : guest_block((uint32_t)n, 16);
    if (a) memset(PTR(void, a), 0, (uint32_t)n);
    RET(a);
}
I(realloc) {
    uint32_t old = X(0), a = c->x[1] >> 32 ? 0 : guest_block(X(1), 16);
    if (a && old) {
        uint32_t had = (uint32_t)malloc_usable_size(PTR(void, old));
        memcpy(PTR(void, a), PTR(void, old), had < X(1) ? had : X(1));
        guest_unblock(old);
    }
    RET(a);
}
I(free) { guest_unblock(X(0)); }
I(memalign) { RET(guest_block(X(1), X(0))); }
I(posix_memalign) {
    uint32_t a = guest_block(X(2), X(1));
    if (a) stu64(X(0), a);
    RETI(a ? 0 : 12);
}

I(memcpy) { memcpy(P(0), P(1), X(2)); }
I(memmove) { memmove(P(0), P(1), X(2)); }
I(memset) { memset(P(0), (int)X(1), X(2)); }
I(memcmp) { RETI(memcmp(P(0), P(1), X(2))); }
I(memchr) { RETP(memchr(P(0), (int)X(1), X(2))); }
I(memrchr) {
    uint32_t a = X(0), n = X(2);
    while (n--) if (PTR(uint8_t, a)[n] == (uint8_t)X(1)) { RET(a + n); return; }
    RET(0);
}
I(strlen) { RET(strlen(S(0))); }
I(strcmp) { RETI(strcmp(S(0), S(1))); }
I(strncmp) { RETI(strncmp(S(0), S(1), X(2))); }
I(strcpy) { strcpy(S(0), S(1)); }
I(strncpy) { strncpy(S(0), S(1), X(2)); }
I(strcat) { strcat(S(0), S(1)); }
I(strchr) { RETP(strchr(S(0), (int)X(1))); }
I(strrchr) { RETP(strrchr(S(0), (int)X(1))); }
I(strstr) { RETP(strstr(S(0), S(1))); }

/* the comparison is guest code, so sort here: a heap sort, in place */
static int compare(Ctx *c, uint32_t f, uint32_t a, uint32_t b, uint64_t arg, int r) {
    c->x[0] = a; c->x[1] = b;
    if (r) c->x[2] = arg;
    guest_callback(c, f);
    return (int32_t)c->x[0];
}
static void swap(uint32_t a, uint32_t b, uint32_t n) {
    uint8_t *p = PTR(uint8_t, a), *q = PTR(uint8_t, b), t;
    while (n--) { t = *p; *p++ = *q; *q++ = t; }
}
I(qsort) {
    uint32_t base = X(0), n = X(1), size = X(2), f = X(3);
    for (uint32_t top = n, start = n / 2; top > 1;) {
        if (start) start--;
        else { top--; swap(base, base + top * size, size); }
        for (uint32_t i = start, k; (k = 2 * i + 1) < top; i = k) {
            if (k + 1 < top && compare(c, f, base + k * size, base + (k + 1) * size, 0, 0) < 0) k++;
            if (compare(c, f, base + i * size, base + k * size, 0, 0) >= 0) break;
            swap(base + i * size, base + k * size, size);
        }
    }
}

#define M1(name) I(name) { c->f[0].d = name(c->f[0].d); } I(name##f) { c->f[0].s = name##f(c->f[0].s); }
#define M2(name) I(name) { c->f[0].d = name(c->f[0].d, c->f[1].d); } I(name##f) { c->f[0].s = name##f(c->f[0].s, c->f[1].s); }
M1(sin) M1(cos) M1(tan) M1(asin) M1(acos) M1(atan) M1(exp) M1(log) M1(log10) M1(log2) M1(floor) M1(ceil) M1(sqrt) M1(round)
M1(sinh) M1(cosh) M1(tanh) M1(asinh) M1(acosh) M1(atanh) M1(exp2) M1(expm1) M1(log1p) M1(cbrt) M1(trunc) M1(rint) M1(nearbyint) M1(logb)
M2(pow) M2(fmod) M2(atan2) M2(hypot) M2(fmin) M2(fmax) M2(fdim) M2(remainder) M2(copysign) M2(nextafter)
/* long is 64 bits for the guest */
#define TOLONG(name) I(name) { RET((int64_t)name(c->f[0].d)); } I(name##f) { RET((int64_t)name##f(c->f[0].s)); }
TOLONG(llrint) TOLONG(llround)
I(ldexp) { c->f[0].d = ldexp(c->f[0].d, (int)X(0)); }
I(ldexpf) { c->f[0].s = ldexpf(c->f[0].s, (int)X(0)); }
I(scalbln) { int64_t n = (int64_t)c->x[0]; c->f[0].d = ldexp(c->f[0].d, n > 9999 ? 9999 : n < -9999 ? -9999 : (int)n); }
I(ilogb) { RETI(ilogb(c->f[0].d)); }
I(ilogbf) { RETI(ilogbf(c->f[0].s)); }
I(frexpf) { int e; c->f[0].s = frexpf(c->f[0].s, &e); stu32(X(0), (uint32_t)e); }
I(fma) { c->f[0].d = fma(c->f[0].d, c->f[1].d, c->f[2].d); }
I(fmaf) { c->f[0].s = fmaf(c->f[0].s, c->f[1].s, c->f[2].s); }
I(sincos) { double v = c->f[0].d; stf64(X(0), sin(v)); stf64(X(1), cos(v)); }
I(modf) { double w, r = modf(c->f[0].d, &w); stf64(X(0), w); c->f[0].d = r; }
I(modff) { float w, r = modff(c->f[0].s, &w); stf32(X(0), w); c->f[0].s = r; }
I(frexp) { int e; c->f[0].d = frexp(c->f[0].d, &e); stu32(X(0), (uint32_t)e); }
I(sincosf) { float v = c->f[0].s; stf32(X(0), sinf(v)); stf32(X(1), cosf(v)); }

/* setjmp itself is written into the function that calls it: see setjmp in recomp.py */
I(longjmp) {
    uint32_t j = X(0);
    stu32(j + 32, X(1) ? X(1) : 1);
    __builtin_longjmp(PTR(void *, j), 1);
}
I(setjmp) { (void)c; guest_stop("setjmp through a pointer or a jump"); }
/* int A64HookFunction(function, replacement, &original), 0 when done, void *A64HookFunctionV(function, replacement, room, size) */
I(A64HookFunction) { uint32_t to = X(2), at = guest_hook(X(0), X(1)); if (to) stu64(to, at ? at : X(0)); RET(!at); }
I(A64HookFunctionV) { RET(guest_hook(X(0), X(1))); }
I(abort) { (void)c; guest_stop("the guest called abort"); }
I(stack_chk) { (void)c; guest_stop("the guest's stack was overwritten"); }
I(zero) { RET(0); }

static const HostFn table[] = {
    F(malloc), F(calloc), F(realloc), F(free), F(memalign), F(posix_memalign),
    F(memcpy), F(memmove), F(memset), F(memcmp), F(memchr), F(memrchr), F(strlen), F(strcmp), F(strncmp), F(strcpy), F(strncpy),
    { "__memmove_chk", i_memmove }, { "__strlen_chk", i_strlen },
    F(strcat), F(strchr), F(strrchr), F(strstr), F(qsort),
    FF(sin), FF(cos), FF(tan), FF(asin), FF(acos), FF(atan), FF(exp), FF(log), FF(log10), FF(log2), FF(floor), FF(ceil),
    FF(sqrt), FF(round), FF(pow), FF(fmod), FF(atan2), FF(hypot), FF(frexp), FF(sinh), FF(cosh), FF(tanh), FF(asinh), FF(acosh), FF(atanh), FF(exp2),
    FF(expm1), FF(log1p), FF(cbrt), FF(trunc), FF(rint), FF(nearbyint), FF(logb), FF(fmin), FF(fmax), FF(fdim), FF(remainder), FF(copysign), FF(nextafter),
    FF(llrint), FF(llround), { "lrint", i_llrint }, { "lrintf", i_llrintf }, { "lround", i_llround }, { "lroundf", i_llroundf }, FF(ldexp),
    { "scalbn", i_ldexp }, { "scalbnf", i_ldexpf }, F(scalbln), FF(ilogb), FF(fma), F(modf), F(modff), FF(sincos),
    F(longjmp), { "_longjmp", i_longjmp }, { "siglongjmp", i_longjmp }, { "__longjmp_chk", i_longjmp },
    F(setjmp), { "_setjmp", i_setjmp }, { "sigsetjmp", i_setjmp }, { "__sigsetjmp", i_setjmp },
    F(A64HookFunction), F(A64HookFunctionV),
    F(abort), { "__stack_chk_fail", i_stack_chk }, { "__cxa_finalize", i_zero }, { "__cxa_atexit", i_zero },
};

const HostFn *const host_core = table;
const unsigned host_core_count = sizeof table / sizeof *table;

void (*guest_find_import(const char *name))(Ctx *) {
    const struct { const HostFn *t; unsigned n; } all[] = {
        { host_core, host_core_count }, { host_text, host_text_count }, { host_file, host_file_count },
        { &host_gl_count ? host_gl : 0, &host_gl_count ? host_gl_count : 0 }, { &host_sound_count ? host_sound : 0, &host_sound_count ? host_sound_count : 0 },
        { &host_throw_count ? host_throw : 0, &host_throw_count ? host_throw_count : 0 }, { host_sys, host_sys_count }, { host_zlib, host_zlib_count }, { host_threads, host_threads_count } };
    for (unsigned a = 0; a < sizeof all / sizeof *all; a++)
        for (unsigned k = 0; k < all[a].n; k++) if (!strcmp(all[a].t[k].name, name)) return all[a].t[k].fn;
    return 0;
}
