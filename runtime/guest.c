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

/* 1/x and 1/sqrt(x) to 8 bits, which programs then refine: every ARM gives these exact bits */
static uint32_t recip(uint32_t a) { return ((1u << 19) / (a * 2 + 1) + 1) / 2; }          /* 256..511 -> 256..511 */
static uint32_t rsqrt(uint32_t a) {                                                         /* 128..511 -> 256..511 */
    a = a < 256 ? a * 2 + 1 : (a | 1) * 2;
    uint32_t b = (uint32_t)sqrt(268435456.0 / a);
    while (a * b * b >= 1u << 28) b--;
    while (a * (b + 1) * (b + 1) < 1u << 28) b++;
    return (b + 1) / 2;
}
#define ESTIMATES(sfx, w, T, M, E)                               /* M bits after the point, exponents up to E */ \
T g_frecpe##sfx(T v) { \
    uint##w##_t u = f2bits##w(v), sign = u & (uint##w##_t)1 << (w - 1), m = u & (((uint##w##_t)1 << M) - 1); \
    int e = (int)(u >> M & E); \
    if (v != v) return v + v; \
    if (e == E) return bits2f##w(sign); \
    if (!e && !(m >> (M - 2))) return bits2f##w(sign | (uint##w##_t)E << M);  /* too small: infinite */ \
    if (!e) { e = m >> (M - 1) ? 0 : -1; m = m << (1 - e) & (((uint##w##_t)1 << M) - 1); } \
    uint##w##_t r = (uint##w##_t)(recip(256 | (uint32_t)(m >> (M - 8))) & 255) << (M - 8); \
    e = E - 2 - e;                                       /* 253 or 2045, less the exponent */ \
    if (e < 1) r = (r | (uint##w##_t)1 << M) >> (1 - e), e = 0; \
    return bits2f##w(sign | (uint##w##_t)e << M | r); \
} \
T g_frsqrte##sfx(T v) { \
    uint##w##_t u = f2bits##w(v), m = u & (((uint##w##_t)1 << M) - 1); \
    int e = (int)(u >> M & E); \
    if (v != v) return v + v; \
    if (v == 0) return bits2f##w((u & (uint##w##_t)1 << (w - 1)) | (uint##w##_t)E << M); \
    if (v < 0) return bits2f##w(((uint##w##_t)E * 2 + 1) << (M - 1)); \
    if (e == E) return 0; \
    if (!e) { while (!(m >> (M - 1))) m <<= 1, e--; m = m << 1 & (((uint##w##_t)1 << M) - 1); } \
    uint32_t a = 256 | (uint32_t)(m >> (M - 8)); \
    uint##w##_t r = (uint##w##_t)(rsqrt(e & 1 ? a >> 1 : a) & 255) << (M - 8); \
    return bits2f##w((uint##w##_t)((E / 2 * 3 - 1 - e) / 2) << M | r); \
}
ESTIMATES(, 64, double, 52, 2047) ESTIMATES(f, 32, float, 23, 255)
uint32_t g_urecpe(uint32_t v) { return v >> 31 ? recip(v >> 23) << 23 : ~0u; }
uint32_t g_ursqrte(uint32_t v) { return v >> 30 ? rsqrt(v >> 23) << 23 : ~0u; }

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
static uint32_t translated_end(void) {                           /* the calls to the host are linked right after what is translated */
    static uint32_t end;
    if (!end) {
        uint32_t last = 0, calls = guest_import_count ? (uint32_t)(uintptr_t)guest_imports[0].stub : 0;
        for (uint32_t i = 0; i < guest_fn_count; i++) if ((uint32_t)(uintptr_t)guest_fns[i].fn > last) last = (uint32_t)(uintptr_t)guest_fns[i].fn;
        end = calls > last ? calls : ~0u;
    }
    return end;
}
static const GuestFn *translated(uint32_t at) {                  /* whose PowerPC code this is; NULL: the host's */
    const GuestFn *f = 0;
    if (at >= translated_end()) return 0;
    for (uint32_t i = 0; i < guest_fn_count; i++) {
        uint32_t a = (uint32_t)(uintptr_t)guest_fns[i].fn;
        if (a <= at && at - a < 1u << 20 && (!f || a > (uint32_t)(uintptr_t)f->fn)) f = &guest_fns[i];
    }
    return f;
}
void guest_where(uint32_t pc, uint32_t sp, int most) {
    char s[120];
    uint32_t last = 0;
    for (int n = 0, all = 0; n < most && all < 200; all++) {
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
/* What each thread asked of Android last, in a ring in its block: how many times, and 15 of them. */
#define ASKED_AT 256
typedef struct { uint32_t k, x[3]; } Asked;
static int text(char *s, uint32_t n, uint32_t a) {               /* what an argument points to, if that is text */
    uint32_t k = 0;
    if (a < 4096 || !host_readable(a, n)) return 0;
    for (const char *p = PTR(char, a); k + 1 < n && p[k] >= ' ' && p[k] < 127; k++) s[k] = p[k];
    s[k] = 0;
    return k > 3;
}
void guest_asked(uint32_t block, int most) {
    const Asked *a = PTR(Asked, block + ASKED_AT);
    for (uint32_t n = a->k, k = 0; k < n && k < 15 && (int)k < most; k++) {
        const Asked *e = a + 1 + (n - k) % 15;
        char s[2][60] = { "", "" };
        int t0 = text(s[0], sizeof s[0], e->x[0]), t1 = text(s[1], sizeof s[1], e->x[1]);
        if (e->k < guest_import_count) host_sayf("  %s %s(%x, %x, %x)%s%s%s%s", k ? "before that" : "last call", guest_imports[e->k].name, (unsigned)e->x[0], (unsigned)e->x[1], (unsigned)e->x[2], t0 ? "  " : "", t0 ? s[0] : "", t1 ? "  " : "", t1 ? s[1] : "");
    }
}
const char *guest_last(uint32_t block) {
    const Asked *a = PTR(Asked, block + ASKED_AT);
    const uint32_t k = a->k ? a[1 + a->k % 15].k : ~0u;
    return k < guest_import_count ? guest_imports[k].name : "?";
}
/* Where the time goes: somebody looks many times a second at the threads that could go on, and notes what each was at; now and
 * then another thread sums it up. Each has its own half of the notes. */
#define NOTES 4096
#define HOST (1u << 31)
static struct Note { uint32_t at, who, asked; } notes[2][NOTES];
static volatile uint32_t noted[2], noting;
void guest_note(uint32_t pc, uint32_t block, uint32_t who) {
    const Asked *a = PTR(Asked, block + ASKED_AT);
    const uint32_t h = noting, n = noted[h];
    if (n == NOTES) return;
    notes[h][n] = (struct Note){ pc, who, a->k ? a[1 + a->k % 15].k : HOST - 1 };
    noted[h] = n + 1;
}
static int by_place(const void *a, const void *b) {
    const struct Note *x = a, *y = b;
    return x->at != y->at ? (x->at < y->at ? -1 : 1) : x->who < y->who ? -1 : x->who > y->who;
}
static void places(struct Note *v, uint32_t n) {                 /* from addresses to functions, with one look at each function */
    static uint32_t from[NOTES];                                 /* the function, plus one, that begins right before this note */
    memset(from, 0, sizeof from);
    qsort(v, n, sizeof *v, by_place);
#define BEGINS(f) ((uint32_t)(uintptr_t)guest_fns[(f) - 1].fn)
    for (uint32_t f = 1; f <= guest_fn_count; f++) {
        uint32_t k = 0, to = n;
        while (k < to) { const uint32_t m = (k + to) / 2; if (v[m].at < BEGINS(f)) k = m + 1; else to = m; }
        if (k < n && (!from[k] || BEGINS(f) > BEGINS(from[k]))) from[k] = f;
    }
    for (uint32_t k = 0, f = 0; k < n; k++) {
        if (from[k]) f = from[k];
        const int game = f && v[k].at < translated_end() && v[k].at - BEGINS(f) < 1u << 20;
        v[k].at = game ? f - 1 : HOST | v[k].asked;              /* in the console's code or this program's: what the game asked for */
    }
    qsort(v, n, sizeof *v, by_place);
}
void guest_noted(uint32_t looks, int most) {                     /* each as a part of the times that somebody looked */
    const uint32_t h = noting, n = noted[h];
    struct Note *v = notes[h];
    char s[1600], p[120];
    int used = snprintf(s, sizeof s, "of %u looks at the threads:", (unsigned)looks);
    noting = !h;
    if (n && looks) places(v, n);
    for (int k = 0; k < most && looks; k++) {
        uint32_t best = 0, which = 0;
        for (uint32_t a = 0, b; a < n; a = b) {
            for (b = a; b < n && !by_place(&v[a], &v[b]); b++) { }
            if (v[a].asked != ~0u && b - a > best) { best = b - a; which = a; }
        }
        if (!best || used + 160 > (int)sizeof s) break;
        const uint32_t f = v[which].at;
        if (!(f & HOST)) place(p, sizeof p, guest_fns[f].va);
        used += snprintf(s + used, sizeof s - (size_t)used, "%s %u.%u%% %s%s (%u)", k ? "," : "", (unsigned)(best * 100 / looks), (unsigned)(best * 1000 / looks % 10),
            !(f & HOST) ? p : (f & ~HOST) < guest_import_count ? guest_imports[f & ~HOST].name : "?", v[which].who & NOTE_WAITS ? " WAITING" : "", (unsigned)(v[which].who & ~NOTE_WAITS));
        v[which].asked = ~0u;                                    /* this one is said */
    }
    noted[h] = 0;
    if (n) host_say(s);
}
static void __attribute__((noreturn)) halt(void) {
    uint32_t sp = (uint32_t)(uintptr_t)__builtin_frame_address(0);
    guest_where(0, sp, 24);
    guest_asked(threads_block(sp), 15);
    if (host_halt) host_halt();
    abort();
}

void guest_stop(const char *why) {
    host_sayf("guest stopped: %s", why);
    halt();
}

void guest_import(Ctx *c, uint32_t k) {
    Asked *a = PTR(Asked, (uint32_t)c->tls + ASKED_AT), *e = a + 1 + ++a->k % 15;
    e->k = k; e->x[0] = (uint32_t)c->x[0]; e->x[1] = (uint32_t)c->x[1]; e->x[2] = (uint32_t)c->x[2];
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
    tls = guest_alloc(TLS_SIZE);                                 /* the stack protector reads tls + 40 */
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
