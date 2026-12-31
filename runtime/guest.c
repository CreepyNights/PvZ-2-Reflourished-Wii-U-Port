#include "host.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define STACK (1u << 20)
uint32_t guest_base;
void (**guest_table)(Ctx *);
static uint32_t stack_top, tls;
static void (**bound)(Ctx *);

static void say_error(const char *l) { fprintf(stderr, "%s\n", l); }
void (*host_say)(const char *) = say_error;
void host_sayf(const char *fmt, ...) {
    char s[600];
    va_list v;
    va_start(v, fmt);
    vsnprintf(s, sizeof s, fmt, v);
    va_end(v);
    host_say(s);
}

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

/* ---- what to say when something goes wrong: addresses as library+offset, which is how the original's tools name them */
void (*host_halt)(void);
static const char *place(char *s, uint32_t n, uint32_t va) {
    for (const GuestLib *l = guest_libs; l < guest_libs + guest_lib_count; l++) if (va >= l->start && va < l->end) { snprintf(s, n, "%s+%#x", l->name, (unsigned)(va - l->start)); return s; }
    snprintf(s, n, "%#x, outside the game", (unsigned)(guest_base + va));
    return s;
}
static const GuestFn *translated(uint32_t at) {                  /* whose PowerPC code this is; NULL: the host's */
    const GuestFn *f = 0;
    for (uint32_t i = 0; i < guest_fn_count; i++) {
        uint32_t a = (uint32_t)(uintptr_t)guest_fns[i].fn;
        if (a <= at && at - a < 1u << 20 && (!f || a > (uint32_t)(uintptr_t)f->fn)) f = &guest_fns[i];
    }
    return f;
}
void guest_where(uint32_t pc, uint32_t sp) {
    char s[120];
    uint32_t last = 0;
    for (int n = 0, all = 0; n < 24 && all < 200; all++) {
        const GuestFn *f = translated(pc);
        if (f && f->va != last) { last = f->va; n++; host_sayf("  in %s %s", place(s, sizeof s, f->va), f->name ? f->name : ""); }
#if defined __powerpc__ || defined __PPC__
        if (!sp || sp & 3) break;
        uint32_t up = *PTR(uint32_t, sp);                        /* each frame begins with the address of its caller's, which keeps where to return */
        if (up <= sp || up - sp > 16u << 20 || up & 3) break;
        sp = up; pc = PTR(uint32_t, up)[1] - 4;
#else
        (void)sp;
        break;
#endif
    }
}
static void __attribute__((noreturn)) halt(void) {
    guest_where(0, (uint32_t)(uintptr_t)__builtin_frame_address(0));
    if (host_halt) host_halt();
    abort();
}

void guest_stop(const char *why) {
    host_sayf("guest stopped: %s", why);
    halt();
}

void guest_import(Ctx *c, uint32_t k) {
    if (!bound[k]) guest_stop(guest_imports[k].name);
    bound[k](c);
}

void guest_missing(void (*say)(const char *name)) {
    for (uint32_t k = 0; k < guest_import_count; k++) if (!bound[k] && !host_data(guest_imports[k].name)) say(guest_imports[k].name);
}

/* ---- functions of ours that the guest can call, after the image and its imports */
static uint32_t exported;
uint32_t guest_export(void (*fn)(Ctx *)) {
    uint32_t at = guest_image_size >> 2, k = 0;
    while (k < exported && guest_table[at + k] != fn) k++;
    if (k == HOST_FNS) guest_stop("too many exported functions");
    guest_table[at + k] = fn;
    if (k == exported) exported++;
    return guest_base + 4 * (at + k);
}

/* ---- replaced functions. The mod does this by writing a jump over their code; here each function that
 * could be replaced looks at a byte first. The original stays callable through an address of its own. */
#define HOOKS 1024
#define SKIP_AT 148                                              /* in the thread's block: the function not to replace once */
#define ORIGINALS (guest_image_size + 4 * HOST_FNS)
uint8_t guest_hooks[65536];
static struct { uint32_t va, to; } hooks[HOOKS];
static uint32_t hook_count;
uint32_t guest_hook(uint32_t site, uint32_t to) {
    uint32_t va = site - guest_base, k = 0;
    if (va >= guest_image_size || va & 3 || !guest_table[va >> 2]) { char s[120]; host_sayf("not replaced: %s: no function starts there", place(s, sizeof s, va)); return 0; }
    while (k < hook_count && hooks[k].va != va) k++;
    if (k == HOOKS) guest_stop("too many replaced functions");
    if (!hook_count) { char s[120]; host_sayf("the first replaced function: %s", place(s, sizeof s, va)); }
    hooks[k].va = va; hooks[k].to = to;
    if (k == hook_count) hook_count++;
    guest_hooks[va >> 2 & 0xffff] = 1;
    return guest_base + ORIGINALS + 4 * k;
}
int guest_hooked(Ctx *c, uint32_t va) {
    uint32_t *skip = PTR(uint32_t, (uint32_t)c->tls + SKIP_AT);
    for (uint32_t k = 0; k < hook_count; k++) if (hooks[k].va == va) {
        if (*skip == va) { *skip = 0; return 0; }
        guest_call(c, hooks[k].to);
        return 1;
    }
    return 0;
}
void guest_call_other(Ctx *c, uint32_t va) {
    uint32_t k = (va - ORIGINALS) / 4;
    if (va < ORIGINALS || va & 3 || k >= hook_count) {
        char s[120];
        host_sayf("guest stopped: a call to %s: no function starts there", place(s, sizeof s, va));
        halt();
    }
    *PTR(uint32_t, (uint32_t)c->tls + SKIP_AT) = hooks[k].va;
    guest_table[hooks[k].va >> 2](c);
}

uint64_t guest_ticks(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint32_t)t.tv_nsec;
}

void guest_trap(uint32_t va) {
    char s[120];
    host_sayf("guest stopped: a trap in %s", place(s, sizeof s, va));
    halt();
}

uint32_t guest_alloc(uint32_t size) {
    uint8_t *p = calloc(1, size + 16);
    return p ? ((uint32_t)(uintptr_t)p + 15) & ~15u : 0;
}

int guest_place(void) {
    uint8_t *p = calloc(1, guest_image_size + 4 * (HOST_FNS + HOOKS) + 4096);
    guest_table = calloc(guest_image_size / 4 + HOST_FNS, sizeof *guest_table);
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
        uint32_t data = t >= guest_import_base && k < guest_import_count && guest_imports[k].kind != 2 && !bound[k] ? host_data(guest_imports[k].name) : 0;
        stu64(guest_base + guest_relocs[i].at, absent ? 0 : data ? data + (t - guest_import_base) % 16 : GUEST(t));   /* the guest tests optional ones for NULL */
    }
    stack_top = stack + STACK - 64;
    return 1;
}

int guest_construct(const char *lib) {
    static uint8_t done[64];
    int found = 0;
    for (const GuestLib *l = guest_libs; l < guest_libs + guest_lib_count; l++) if (!lib || !strcmp(lib, l->name)) {
        found = 1;
        if (done[l - guest_libs]) continue;
        done[l - guest_libs] = 1;
        for (uint32_t k = 0; k < l->init_count; k++) {
            uint32_t f = ldu32(guest_base + l->init_at + 8 * k);
            Ctx c;
            guest_first(&c);
            if (f && f != 0xffffffffu) guest_call(&c, f);
        }
    }
    return found;
}
int guest_load(void) { return guest_place() && (guest_construct(0) || 1); }

void guest_first(Ctx *c) {
    memset(c, 0, sizeof *c);
    c->x[31] = stack_top;
    c->tls = tls;
}
uint64_t guest_apply(Ctx *c, uint32_t f, int n, const uint64_t *args) {
    Ctx d;
    memset(&d, 0, sizeof d);
    for (int k = 0; k < n; k++) d.x[k] = args[k];
    d.x[31] = c->x[31]; d.tls = c->tls;
    guest_call(&d, f);
    return d.x[0];
}

uint32_t guest_symbol(const GuestLib *l, const char *name) {
#define IN_LIB(at) (!l || ((at) >= l->start && (at) < l->end))
    for (uint32_t i = 0; i < guest_fn_count; i++) if (guest_fns[i].name && IN_LIB(guest_fns[i].va) && !strcmp(guest_fns[i].name, name)) return guest_base + guest_fns[i].va;
    for (uint32_t i = 0; i < guest_data_count; i++) if (IN_LIB(guest_exports[i].va) && !strcmp(guest_exports[i].name, name)) return guest_base + guest_exports[i].va;
    return 0;
}

uint64_t guest_run(const char *name, int nargs, const uint64_t *args) {
    uint32_t f = guest_symbol(0, name);
    Ctx c;
    if (!f) { host_sayf("no guest function %s", name); abort(); }
    guest_first(&c);
    return guest_apply(&c, f, nargs, args);
}
