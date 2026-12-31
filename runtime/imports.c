/* C library functions the guest imports, called with the guest's registers.
 * Only functions that read and write bytes, or numbers in registers: nothing here shares a struct. */
#include "guest.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define X(n) ((uint32_t)c->x[n])
#define P(n) PTR(void, X(n))
#define S(n) PTR(char, X(n))
#define RET(v) (c->x[0] = (uint64_t)(v))
#define RETP(p) RET((uint32_t)(uintptr_t)(p))
#define RETI(v) RET((uint32_t)(int32_t)(v))
#define I(name) static void i_##name(Ctx *c)

/* blocks are 16-byte aligned, as ARM64 code expects; the word before says where the real one starts */
static uint32_t block(uint32_t size, uint32_t align) {
    if (align < 16) align = 16;
    if (size > 0x7fffff00u - align) return 0;
    uint8_t *p = malloc(size + align + 8);
    if (!p) return 0;
    uint32_t a = ((uint32_t)(uintptr_t)p + 8 + align - 1) & ~(align - 1);
    PTR(uint32_t, a)[-1] = (uint32_t)(uintptr_t)p;
    PTR(uint32_t, a)[-2] = size;
    return a;
}
static void unblock(uint32_t a) { if (a) free(PTR(void, PTR(uint32_t, a)[-1])); }
I(malloc) { RET(c->x[0] >> 32 ? 0 : block(X(0), 16)); }
I(calloc) {
    uint64_t n = c->x[0] * c->x[1];
    uint32_t a = n >> 32 ? 0 : block((uint32_t)n, 16);
    if (a) memset(PTR(void, a), 0, (uint32_t)n);
    RET(a);
}
I(realloc) {
    uint32_t old = X(0), a = c->x[1] >> 32 ? 0 : block(X(1), 16);
    if (a && old) {
        uint32_t had = PTR(uint32_t, old)[-2];
        memcpy(PTR(void, a), PTR(void, old), had < X(1) ? had : X(1));
        unblock(old);
    }
    RET(a);
}
I(free) { unblock(X(0)); }
I(memalign) { RET(block(X(1), X(0))); }
I(posix_memalign) {
    uint32_t a = block(X(2), X(1));
    if (a) stu64(X(0), a);
    RETI(a ? 0 : 12);
}

I(memcpy) { memcpy(P(0), P(1), X(2)); }
I(memmove) { memmove(P(0), P(1), X(2)); }
I(memset) { memset(P(0), (int)X(1), X(2)); }
I(memcmp) { RETI(memcmp(P(0), P(1), X(2))); }
I(memchr) { RETP(memchr(P(0), (int)X(1), X(2))); }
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
    guest_call(c, f);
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
M2(pow) M2(fmod) M2(atan2)

I(abort) { (void)c; guest_stop("the guest called abort"); }
I(stack_chk) { (void)c; guest_stop("the guest's stack was overwritten"); }
I(zero) { RET(0); }                                              /* one thread: a lock always succeeds */
I(no_thread) { RETI(11); }                                       /* EAGAIN */

#define F(name) { #name, i_##name }
#define FF(name) F(name), F(name##f)
static const struct { const char *name; void (*fn)(Ctx *); } table[] = {
    F(malloc), F(calloc), F(realloc), F(free), F(memalign), F(posix_memalign),
    F(memcpy), F(memmove), F(memset), F(memcmp), F(memchr), F(strlen), F(strcmp), F(strncmp), F(strcpy), F(strncpy),
    F(strcat), F(strchr), F(strrchr), F(strstr), F(qsort),
    FF(sin), FF(cos), FF(tan), FF(asin), FF(acos), FF(atan), FF(exp), FF(log), FF(log10), FF(log2), FF(floor), FF(ceil),
    FF(sqrt), FF(round), FF(pow), FF(fmod), FF(atan2),
    F(abort), { "__stack_chk_fail", i_stack_chk }, { "__cxa_finalize", i_zero }, { "__cxa_atexit", i_zero },
    { "pthread_mutex_init", i_zero }, { "pthread_mutex_lock", i_zero }, { "pthread_mutex_unlock", i_zero },
    { "pthread_mutex_destroy", i_zero }, { "pthread_cond_init", i_zero }, { "pthread_cond_destroy", i_zero },
    { "pthread_cond_signal", i_zero }, { "pthread_cond_broadcast", i_zero }, { "pthread_create", i_no_thread },
};

void (*guest_find_import(const char *name))(Ctx *) {
    for (unsigned k = 0; k < sizeof table / sizeof *table; k++) if (!strcmp(table[k].name, name)) return table[k].fn;
    return 0;
}
