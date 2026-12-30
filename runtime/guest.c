#include "guest.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

uint32_t guest_base;
void (**guest_table)(Ctx *);
static uint32_t stack_top, tls;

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
static void lock(void) { while (!guest_cas32(&lock64, 0, 1)) { } ACQUIRE; }
static void unlock(void) { RELEASE; __atomic_store_n(&lock64, 0, __ATOMIC_RELEASE); }
uint64_t ldx64(uint32_t a) { lock(); uint64_t v = ldu64(a); unlock(); return v; }
int stx64(uint32_t a, uint64_t want, uint64_t v) {
    lock();
    int ok = ldu64(a) == want;
    if (ok) stu64(a, v);
    unlock();
    return ok;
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
    uint32_t stack = guest_alloc(256 << 10);
    tls = guest_alloc(256);                                      /* the stack protector reads tls + 40 */
    if (!p || !guest_table || !stack || !tls) return 0;
    guest_base = ((uint32_t)(uintptr_t)p + 4095) & ~4095u;       /* adrp works in 4 KiB pages */
    memcpy((void *)(uintptr_t)guest_base, guest_image, guest_image_size);
    for (uint32_t i = 0; i < guest_reloc_count; i++)
        stu64(guest_base + guest_relocs[i].at, GUEST(guest_relocs[i].target));
    for (uint32_t i = 0; i < guest_fn_count; i++) guest_table[guest_fns[i].va >> 2] = guest_fns[i].fn;
    stack_top = stack + (256 << 10) - 64;
    return 1;
}

uint64_t guest_run(const char *name, int nargs, const uint64_t *args) {
    for (uint32_t i = 0; i < guest_fn_count; i++) {
        if (strcmp(guest_fns[i].name, name)) continue;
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
