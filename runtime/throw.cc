/* C++ exceptions. After a throw, the original climbs its own stack by the return addresses it keeps there; here
 * it has neither. So the console's stack is climbed instead, by the machinery that any C++ program of the console uses: each
 * call of the game that an exception can come back from is in a try of the translated code (recomp/recomp.py),
 * and what lands there asks guest_caught() whether that place wants it, which the original's tables and classes
 * say. All else is the game's own code: what it throws, how it compares classes, when it frees them. */
#include <exception>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
extern "C" {
#include "host.h"
void guest_caught(Ctx *c, uint32_t table, uint32_t ask);
}
struct Up { uint32_t e; Ctx *c; };                               /* the exception on its way up, and whose registers were the last to be used */
#define UP(tls) PTR(Up, (uint32_t)(tls) + 152)                   /* it is in the thread's block, and after it, where it was thrown */
#define FROM(tls) PTR(uint32_t, (uint32_t)(tls) + 160)
#define FRAMES 12
uint32_t host_thrown;
namespace { struct Passing { }; }                                /* what the console's machinery sees go by */

/* An exception is known by the address of its _Unwind_Exception (class 0, cleanup 8). What its C++ library keeps before it moved
 * in NDK r22, when the first word stayed empty. After it comes the object, or, before it, a pointer to another's (rethrow_exception). */
struct Header {
    uint32_t e, object, type;
    int moved, ours;
    explicit Header(uint32_t at) : e(at) {
        uint64_t kind = ldu64(e);
        ours = kind >> 8 == 0x434c4e47432b2bull;                 /* "CLNGC++" */
        moved = ours && !ldu64(e - 96) ? 8 : 0;
        type = ours ? (uint32_t)ldu64(e - 88 + moved) : 0;
        object = ours && kind & 255 ? (uint32_t)ldu64(e - 96 + moved) : e + 32;
    }
    void handler(int64_t which, uint32_t table, uint32_t found) const {       /* for __cxa_begin_catch and __cxa_call_unexpected */
        if (!ours) return;
        stu32(e - 44 + moved, (uint32_t)which);
        stu64(e - 32 + moved, table);
        stu64(e - 16 + moved, found);
    }
};

/* whether a handler for one class takes another's object; then, where in it that class is */
static int takes(Ctx *c, uint32_t want, uint32_t have, uint32_t *object) {
    uint64_t at;
    stu64(ADDR(&at), *object);
    uint64_t args[] = { want, have, ADDR(&at) };
    int yes = (uint8_t)guest_apply(c, (uint32_t)ldu64((uint32_t)ldu64(want) + 32), 3, args);        /* can_catch, the fifth of its functions */
    if (yes) *object = (uint32_t)ldu64(ADDR(&at));
    return yes;
}

static uint64_t number(uint32_t *p, int sign) {
    uint64_t v = 0;
    unsigned shift = 0;
    uint8_t x;
    do { x = ldu8((*p)++); v |= (uint64_t)(x & 127) << shift; shift += 7; } while (x & 128);
    return sign && x & 64 && shift < 64 ? v | ~0ull << shift : v;
}
static uint32_t pointer(uint32_t p, int how) {                   /* one of the table, written in one of the ways it can be */
    int size = how & 7;
    uint64_t v = size == 3 ? how & 8 ? (uint64_t)(int64_t)lds32(p) : ldu32(p) : ldu64(p);
    if (!v) return 0;
    if ((how & 0x70) == 0x10) v += p;
    return (uint32_t)(how & 0x80 ? ldu64((uint32_t)v) : v);
}

/* Whether the place that asks this wants the exception, and what for: 0 to clean up, 1 and up for a class that it
 * handles, less than 0 for one that a function had promised not to throw. */
static int wanted(Ctx *c, const Header &h, uint32_t table, uint32_t ask, int64_t *which) {
    uint32_t p = table, types = 0, object;
    int how = ldu8(p++), clean = 0;
    if (how != 255) p += (how & 7) == 3 ? 4 : 8;
    how = ldu8(p++);
    if (how != 255) { uint32_t n = (uint32_t)number(&p, 0); types = p + n; }
    p++;
    uint32_t sites = (uint32_t)number(&p, 0);
    p += sites + ask - 1;
    auto type = [&](uint32_t k) { return pointer(types - k * ((how & 7) == 3 ? 4 : 8), how); };
    for (;;) {
        int64_t k = (int64_t)number(&p, 1);
        uint32_t here = p;
        int64_t next = (int64_t)number(&p, 1);
        object = h.object;
        int yes = !k;
        if (k > 0) { uint32_t t = type((uint32_t)k); yes = !t || (h.ours && takes(c, t, h.type, &object)); }
        else if (k < 0) {                                        /* a list of the classes it may throw */
            uint32_t q = types + (uint32_t)-k - 1, n;
            for (yes = 1; h.ours && yes && (n = (uint32_t)number(&q, 0));) { uint32_t o = h.object; yes = !takes(c, type(n), h.type, &o); }
        }
        if (yes && k) { *which = k; h.handler(k, table, object); return 1; }
        clean |= yes;
        if (!next) { *which = 0; return clean; }
        p = here + (uint32_t)next;
    }
}

static void __attribute__((noreturn)) up(Ctx *c, uint32_t e) {
    *UP(c->tls) = { e, c };
    throw Passing();
}

void guest_caught(Ctx *c, uint32_t table, uint32_t ask) {
    uint32_t e = UP(c->tls)->e;
    int64_t which = 0;
    if (ask && !wanted(c, Header(e), (uint32_t)GUEST(table), ask, &which)) up(c, e);
    UP(c->tls)->e = 0;
    c->x[0] = e; c->x[1] = (uint64_t)which;
}

/* What it is, for people: its class, and what() if that comes from std::exception by single bases, each at the start of the next. */
static int ours(uint32_t a) { return a >= guest_base && a - guest_base < guest_image_size - 32 && !(a & 7); }
static const char *name_of(uint32_t type) {                      /* a std::type_info: its functions, its name and, if it is of those classes, its base */
    uint32_t name = ours(type) ? (uint32_t)ldu64(type + 8) : 0;
    return ours(name & ~7u) ? PTR(char, name) : "";
}
static void describe(Ctx *c, uint32_t e, char *s, uint32_t size) {
    Header h(e);
    if (!h.type) { snprintf(s, size, "not of a C++ that is known here"); return; }
    const char *what = 0;
    for (uint32_t t = h.type, k = 0; k < 20 && *name_of(t); k++, t = (uint32_t)ldu64(t + 16)) {
        if (!strcmp(name_of(t), "St9exception")) {
            uint64_t args[] = { h.object };
            what = PTR(char, guest_apply(c, (uint32_t)ldu64((uint32_t)ldu64(h.object) + 16), 1, args));
            break;
        }
        uint32_t functions = (uint32_t)ldu64(t);                 /* before them is the type_info of its own class */
        if (!ours(functions) || strcmp(name_of((uint32_t)ldu64(functions - 8)), "N10__cxxabiv120__si_class_type_infoE")) break;
    }
    snprintf(s, size, "%s%s%.200s", name_of(h.type), what ? ": " : "", what ? what : "");
}

/* Some games throw all the time: each place that does it is told once. */
#define PLACES 24
static uint32_t places[PLACES], known;
static int new_place(Ctx *c) {
    uint32_t *from = FROM(c->tls), key = 1, n = 0;
#if defined __powerpc__ || defined __PPC__
    for (uint32_t sp = ADDR(__builtin_frame_address(0)), up; n < FRAMES; sp = up) {
        up = *PTR(uint32_t, sp);
        if (up <= sp || up - sp > 16u << 20 || up & 3) break;
        from[n++] = PTR(uint32_t, up)[1] - 4;
        if (n <= 7) key = (key ^ from[n - 1]) * 0x01000193u;     /* the first four or so are the way from the throw to here */
    }
#endif
    if (n < FRAMES) from[n] = 0;
    for (uint32_t k = 0; k < known && k < PLACES; k++) if (places[k] == key) return 0;
    uint32_t k = __atomic_fetch_add(&known, 1, __ATOMIC_RELAXED);
    if (k < PLACES) places[k] = key;
    return k < PLACES;
}

I(raise) {
    uint32_t e = X(0), n = __atomic_add_fetch(&host_thrown, 1, __ATOMIC_RELAXED);
    if (new_place(c)) {
        char s[300];
        describe(c, e, s, sizeof s);
        host_sayf("C++ exception %u, %s", (unsigned)n, s);
        guest_where(0, ADDR(__builtin_frame_address(0)), 6);
    }
    up(c, e);
}
I(resume) { up(c, X(0)); }
I(nothing) { RET(0); }                                           /* to whom looks at the stack for something else */

/* When nothing above would catch it, C++ gives up without climbing. Android ends the program too. */
static void nobody() {
    Up u = *UP(threads_block(ADDR(__builtin_frame_address(0))));
    char s[400] = "the C++ of the console gave up";
    if (u.e) {
        int n = snprintf(s, sizeof s, "nobody catches this C++ exception: ");
        UP(u.c->tls)->e = 0;
        describe(u.c, u.e, s + n, sizeof s - (unsigned)n);
        host_say("the last C++ exception of this thread was thrown here:");
        for (uint32_t *p = FROM(u.c->tls); p < FROM(u.c->tls) + FRAMES && *p; p++) guest_where(*p, 0, 1);
    }
    guest_stop(s);
}
static void __attribute__((constructor)) ready() { std::set_terminate(nobody); }

const HostFn host_throw[] = {
    { "_Unwind_RaiseException", i_raise }, { "_Unwind_Resume_or_Rethrow", i_raise }, { "_Unwind_Resume", i_resume },
    { "_Unwind_ForcedUnwind", i_nothing }, { "_Unwind_Backtrace", i_nothing },
};
const unsigned host_throw_count = sizeof host_throw / sizeof *host_throw;
