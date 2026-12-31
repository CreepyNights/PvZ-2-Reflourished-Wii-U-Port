#include "host.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define STACK (1u << 20)
uint32_t guest_base;
void (**guest_table)(Ctx *);
static uint32_t stack_top, tls;
static void (**bound)(Ctx *);

float g_sqrtf(float v) { return sqrtf(v); }
double g_sqrt(double v) { return sqrt(v); }

#ifdef __WIIU__
#include <coreinit/atomic.h>
int guest_cas32(uint32_t *p, uint32_t want, uint32_t v) {        /* the OS call works around a CPU erratum */
    return OSCompareAndSwapAtomic((volatile uint32_t *)p, want, v);
}
#else
int guest_cas32(uint32_t *p, uint32_t want, uint32_t v) {
    return __atomic_compare_exchange_n(p, &want, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
#endif

static uint32_t lock64;
static void lock(void) { for (unsigned n = 0; !guest_cas32(&lock64, 0, 1);) host_relax(++n); ACQUIRE; }
static void unlock(void) { RELEASE; __atomic_store_n(&lock64, 0, __ATOMIC_RELEASE); }
static void put64(uint32_t a, uint64_t v) {                      /* readers do not take the lock */
#if defined __powerpc__ || defined __PPC__   /* devkitPPC only has the second */
    union { double d; uint64_t u; } t = { .u = __builtin_bswap64(v) };
    __asm__("stfd%U0%X0 %1,%0" : "=m"(*PTR(uint64_t, a)) : "d"(t.d));
#else
    stu64(a, v);
#endif
}
void stl64(uint32_t a, uint64_t v) { lock(); put64(a, v); unlock(); }
int stx64(uint32_t a, uint64_t want, uint64_t v) {
    lock();
    int ok = ldx64(a) == want;
    if (ok) put64(a, v);
    unlock();
    return ok;
}

void guest_stop(const char *why) {
    fprintf(stderr, "guest stopped: %s\n", why);
    abort();
}

void guest_import(Ctx *c, uint32_t k) {
    if (!bound[k]) guest_stop(guest_imports[k].name);
    bound[k](c);
}

void guest_missing(void (*say)(const char *name)) {
    for (uint32_t k = 0; k < guest_import_count; k++) if (!bound[k] && !(guest_imports[k].kind && host_data(guest_imports[k].name))) say(guest_imports[k].name);
}

void guest_trap(uint32_t va) {
    fprintf(stderr, "guest trap at %#x\n", (unsigned)va);
    abort();
}

uint32_t guest_alloc(uint32_t size) {
    uint8_t *p = calloc(1, size + 16);
    return p ? ((uint32_t)(uintptr_t)p + 15) & ~15u : 0;
}

int guest_load(void) {
    uint8_t *p = calloc(1, guest_image_size + 4096);
    guest_table = calloc(guest_image_size / 4 + 1, sizeof *guest_table);
    uint32_t stack = guest_alloc(STACK);
    tls = guest_alloc(256);                                      /* the stack protector reads tls + 40 */
    if (!p || !guest_table || !stack || !tls) return 0;
    threads_init(tls, stack, STACK);
    guest_base = ((uint32_t)(uintptr_t)p + 4095) & ~4095u;       /* adrp works in 4 KiB pages */
    memcpy((void *)(uintptr_t)guest_base, guest_image, guest_image_bytes);
    for (uint32_t i = 0; i < guest_fn_count; i++) guest_table[guest_fns[i].va >> 2] = guest_fns[i].fn;
    bound = calloc(guest_import_count + 1, sizeof *bound);
    if (!bound) return 0;
    for (uint32_t k = 0; k < guest_import_count; k++) {
        bound[k] = guest_find_import(guest_imports[k].name);
        guest_table[(guest_import_base >> 2) + 4 * k] = guest_imports[k].stub;
    }
    for (uint32_t i = 0; i < guest_reloc_count; i++) {
        uint32_t t = guest_relocs[i].target, k = (t - guest_import_base) / 16;
        int absent = t >= guest_import_base && k < guest_import_count && guest_imports[k].kind == 2 && !bound[k];
        uint32_t data = t >= guest_import_base && k < guest_import_count && guest_imports[k].kind == 1 ? host_data(guest_imports[k].name) : 0;
        stu64(guest_base + guest_relocs[i].at, absent ? 0 : data ? data + (t - guest_import_base) % 16 : GUEST(t));   /* the guest tests optional ones for NULL */
    }
    stack_top = stack + STACK - 64;
    for (uint32_t k = 0; k < guest_init_count; k++) {            /* the library's constructors */
        uint32_t f = ldu32(guest_base + guest_init_at + 8 * k);
        Ctx c;
        memset(&c, 0, sizeof c);
        c.x[31] = stack_top;
        c.tls = tls;
        if (f && f != 0xffffffffu) guest_call(&c, f);
    }
    return 1;
}

uint64_t guest_run(const char *name, int nargs, const uint64_t *args) {
    for (uint32_t i = 0; i < guest_fn_count; i++) {
        if (!guest_fns[i].name || strcmp(guest_fns[i].name, name)) continue;
        Ctx c;
        memset(&c, 0, sizeof c);
        for (int k = 0; k < nargs; k++) c.x[k] = args[k];
        c.x[31] = stack_top;
        c.tls = tls;
        guest_fns[i].fn(&c);
        return c.x[0];
    }
    fprintf(stderr, "no guest function %s\n", name);
    abort();
}
