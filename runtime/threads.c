/* Threads. Everything that waits (mutexes, conditions, semaphores...) is built on one futex: sleep while
 * a word in memory has a value. The console and Linux differ only in the "host" part below.
 * The guest's objects are used in place; one filled with zeros is valid, as on Android. */
#include "host.h"
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

/* ---- host */
#ifdef __WIIU__
#include <coreinit/event.h>
#include <coreinit/memorymap.h>
#include <coreinit/mutex.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <malloc.h>
typedef OSMutex Lock;
typedef OSEvent Event;
typedef struct { OSThread os; } Host;
#define lock_init OSInitMutex
#define lock_on OSLockMutex
#define lock_off OSUnlockMutex
static void event_init(Event *e) { OSInitEvent(e, FALSE, OS_EVENT_MODE_AUTO); }
static void event_set(Event *e) { OSSignalEvent(e); }
static void event_end(Event *e) { (void)e; }
static void event_wait(Event *e, int64_t us) { if (us < 0) OSWaitEvent(e); else OSWaitEventWithTimeout(e, us * 1000); }   /* nanoseconds, whatever its type says */
/* Threads of equal priority never interrupt each other unless they have a quantum. */
#define QUANTUM 5000
/* The console starts threads with the FPU's non-IEEE mode on: results below 2^-1022 become 0. ARM64 keeps them. */
static void float_mode(void) {                                   /* not with mtfsb0, which Cemu does not know */
    union { double d; uint64_t u; } v;
    __asm__ volatile("mffs %0" : "=d"(v.d));
    v.u &= ~4ull;
    __asm__ volatile("mtfsf 0xff,%0" : : "d"(v.d));
}
void host_relax(unsigned n) { if (n % 64) OSYieldThread(); else OSSleepTicks((OSTime)OSMicrosecondsToTicks(20)); }
#else
#include <errno.h>
#include <pthread.h>
#include <sched.h>
static void float_mode(void) { }
typedef pthread_mutex_t Lock;
typedef struct { pthread_mutex_t m; pthread_cond_t c; int set; } Event;
typedef struct { pthread_t os; } Host;
static void lock_init(Lock *l) { pthread_mutex_init(l, 0); }
#define lock_on pthread_mutex_lock
#define lock_off pthread_mutex_unlock
static void event_init(Event *e) { pthread_mutex_init(&e->m, 0); pthread_cond_init(&e->c, 0); e->set = 0; }
static void event_set(Event *e) { pthread_mutex_lock(&e->m); e->set = 1; pthread_cond_signal(&e->c); pthread_mutex_unlock(&e->m); }
static void event_end(Event *e) { pthread_mutex_destroy(&e->m); pthread_cond_destroy(&e->c); }
static void event_wait(Event *e, int64_t us) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    int64_t ns = t.tv_nsec + (us > 0 ? us % 1000000 * 1000 : 0);
    t.tv_sec += (time_t)((us > 0 ? us / 1000000 : 0) + ns / 1000000000);
    t.tv_nsec = (long)(ns % 1000000000);
    pthread_mutex_lock(&e->m);
    while (!e->set) if (us < 0) pthread_cond_wait(&e->c, &e->m); else if (pthread_cond_timedwait(&e->c, &e->m, &t) == ETIMEDOUT) break;
    pthread_mutex_unlock(&e->m);
}
void host_relax(unsigned n) { (void)n; sched_yield(); }
#endif

/* ---- futex. Words hold values in the host's byte order, unless the guest itself reads them. */
#define FENCE __atomic_thread_fence(__ATOMIC_SEQ_CST)
#define WORD(a) PTR(uint32_t, a)
enum { WOKEN, CHANGED, TIMEOUT };
typedef struct Waiter { struct Waiter *next; uint32_t at, value; int woken; Event ev; } Waiter;
#define BUCKETS 64
static struct { Lock l; Waiter *first; } buckets[BUCKETS];
#define BUCKET(a) &buckets[((a) >> 2 ^ (a) >> 8 ^ (a) >> 14) % BUCKETS]

static uint32_t get(uint32_t a) { return __atomic_load_n(WORD(a), __ATOMIC_SEQ_CST); }
static uint32_t change(uint32_t a, uint32_t add, uint32_t set, int swap) {      /* returns the old value */
    uint32_t v;
    FENCE;
    do v = get(a); while (!guest_cas32(WORD(a), v, swap ? set : v + add));
    FENCE;
    return v;
}
#define ADD(a, n) change(a, (uint32_t)(n), 0, 0)
#define SWAP(a, v) change(a, 0, v, 1)
static int cas(uint32_t a, uint32_t want, uint32_t v) { FENCE; int ok = guest_cas32(WORD(a), want, v); FENCE; return ok; }

static int futex_wait(uint32_t a, uint32_t value, int64_t us) {              /* us < 0: for ever */
    __typeof__(BUCKET(a)) b = BUCKET(a);
    Waiter w = { 0 }, **p;
    lock_on(&b->l);
    if (get(a) != value) { lock_off(&b->l); return CHANGED; }
    w.at = a; w.value = value;
    event_init(&w.ev);
    for (p = &b->first; *p; p = &(*p)->next) { }
    *p = &w;
    lock_off(&b->l);
    event_wait(&w.ev, us);
    lock_on(&b->l);                                                  /* the waker is done with w once we have this */
    if (!w.woken) { for (p = &b->first; *p != &w; p = &(*p)->next) { } *p = w.next; }
    lock_off(&b->l);
    event_end(&w.ev);
    return w.woken ? WOKEN : TIMEOUT;
}
static uint32_t futex_wake(uint32_t a, uint32_t n) {
    __typeof__(BUCKET(a)) b = BUCKET(a);
    uint32_t done = 0;
    lock_on(&b->l);
    for (Waiter **p = &b->first; *p && done < n;) {
        Waiter *w = *p;
        if (w->at != a) { p = &w->next; continue; }
        *p = w->next;
        w->woken = 1;
        event_set(&w->ev);
        done++;
    }
    lock_off(&b->l);
    return done;
}

/* microseconds until an absolute time; long waits are cut to a day, and the callers wait again */
#define DAY 86400000000ll
static int64_t until(uint32_t ts, int monotonic) {
    struct timespec n;
    clock_gettime(monotonic ? CLOCK_MONOTONIC : CLOCK_REALTIME, &n);
    int64_t s = (int64_t)ldu64(ts) - (int64_t)n.tv_sec;
    if (s > 86400) return DAY;
    if (s < -1) return 0;
    int64_t us = s * 1000000 + ((int64_t)ldu64(ts + 8) - n.tv_nsec + 999) / 1000;
    return us < 0 ? 0 : us > DAY ? DAY : us;
}

/* ---- threads. pthread_t is the address of the thread's block, which is also its tpidr_el0. */
#define KEYS 128
#define THREAD_AT 136                                            /* in the block: our Thread */
#define DEFAULT_STACK 0xfc000u
typedef struct Dtor { struct Dtor *next; uint32_t fn; uint64_t arg; } Dtor;
typedef struct Thread {
    struct Thread *next, *dead;
    uint32_t tls, stack, stack_size, own_stack, fn, id;
    int detached, joined, finished;
    uint64_t arg, result, keys[KEYS];
    Dtor *dtors;
    jmp_buf leave;
    void *host_stack;
    uint32_t host_size, cxx[2];
    Host host;
} Thread;
static Lock big, files_lock, java;
static Thread *threads, *dead, first;                            /* the living, and those to be freed */
static struct { int used; uint32_t dtor; } keys[KEYS];
static uint32_t next_id = 1001;

void host_lock(void) { lock_on(&files_lock); }
void host_unlock(void) { lock_off(&files_lock); }
void java_lock(void) { lock_on(&java); }
void java_unlock(void) { lock_off(&java); }
void jni_thread_end(uint32_t tls) __attribute__((weak));         /* only programs that use Java have it */
#define ME(c) PTR(Thread, *WORD((uint32_t)(c)->tls + THREAD_AT))
uint32_t thread_id(Ctx *c) { return ME(c)->id; }
#ifdef __WIIU__
/* What the console's C++ library remembers of the exceptions of each thread. Its own version of this has one
 * place for all of them, and two threads that threw at once would spoil it. */
#define CXX_AT OS_THREAD_SPECIFIC_13
void *__cxa_get_globals(void) { static uint32_t others[2]; void *mine = OSGetThreadSpecific(CXX_AT); return mine ? mine : others; }
void *__cxa_get_globals_fast(void) { return __cxa_get_globals(); }
#endif

void threads_init(uint32_t tls, uint32_t stack, uint32_t size) {
    lock_init(&big); lock_init(&files_lock); lock_init(&java);
    for (int k = 0; k < BUCKETS; k++) lock_init(&buckets[k].l);
    first.tls = tls; first.stack = stack; first.stack_size = size; first.id = 1000;
    *WORD(tls + THREAD_AT) = ADDR(&first);
    threads = &first;
    float_mode();
#ifdef __WIIU__
    OSSetThreadRunQuantum(OSGetCurrentThread(), QUANTUM);
    OSSetThreadSpecific(CXX_AT, first.cxx);
#endif
}

uint32_t threads_fixed, threads_fixed_to;
static void thread_free(Thread *t) {
    if (jni_thread_end && t->tls) jni_thread_end(t->tls);
    guest_unblock(t->tls);
    if (t->own_stack) guest_unblock(t->stack);
    free(t->host_stack);
    free(t);
}
static void host_join(Thread *t) {
#ifdef __WIIU__
    int r;
    OSJoinThread(&t->host.os, &r);
#else
    pthread_join(t->host.os, 0);
#endif
}
static void bury(void) {                                         /* free the detached threads that ended */
    lock_on(&big);
    Thread *t = dead, *n;
    dead = 0;
    lock_off(&big);
    for (; t; t = n) { n = t->dead; host_join(t); thread_free(t); }
}
static Thread *find(uint32_t id) {                               /* with "big" held */
    Thread *t = threads;
    while (t && t->tls != id) t = t->next;
    return t;
}

static void context(Ctx *c, Thread *t) {
    memset(c, 0, sizeof *c);
    c->x[31] = (t->stack + t->stack_size - 64) & ~15u;
    c->tls = t->tls;
}
static void thread_run(Thread *t) {
    float_mode();
    if (!setjmp(t->leave)) {
        Ctx c;
        context(&c, t);
        c.x[0] = t->arg;
        guest_call(&c, t->fn);
        t->result = c.x[0];
    }
    Ctx c;
    for (Dtor *d; (d = t->dtors);) { t->dtors = d->next; context(&c, t); c.x[0] = d->arg; guest_call(&c, d->fn); free(d); }
    for (int round = 0, more = 1; more && round < 4; round++) {
        more = 0;
        for (int k = 0; k < KEYS; k++) {
            uint64_t v = t->keys[k];
            uint32_t f = keys[k].used ? keys[k].dtor : 0;
            if (!v || !f) continue;
            t->keys[k] = 0;
            more = 1;
            context(&c, t);
            c.x[0] = v;
            guest_call(&c, f);
        }
    }
    lock_on(&big);
    Thread **p = &threads;
    t->finished = 1;
    if (t->detached) {
        while (*p != t) p = &(*p)->next;
        *p = t->next;
        t->dead = dead; dead = t;                                /* the host thread is still using its stack */
    }
    lock_off(&big);
}
#ifdef __WIIU__
static int entry(int n, void *t) { (void)n; OSSetThreadSpecific(CXX_AT, ((Thread *)t)->cxx); thread_run(t); return 0; }
static int host_start(Thread *t, uint32_t size) {
    const uint32_t where = t->fn == threads_fixed ? 1u << threads_fixed_to : OS_THREAD_ATTRIB_AFFINITY_ANY;
    t->host_stack = memalign(16, t->host_size = size);
    if (!t->host_stack || !OSCreateThread(&t->host.os, (OSThreadEntryPointFn)entry, 0, (void *)t, (uint8_t *)t->host_stack + size, size, 16, (OSThreadAttributes)where)) return 0;
    OSSetThreadRunQuantum(&t->host.os, QUANTUM);
    OSResumeThread(&t->host.os);
    return 1;
}
#else
static void *entry(void *t) { thread_run(t); return 0; }
static int host_start(Thread *t, uint32_t size) {
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, size);
    int r = pthread_create(&t->host.os, &a, entry, t);
    pthread_attr_destroy(&a);
    return !r;
}
#endif

uint32_t threads_block(uint32_t sp) {
    for (Thread *t = threads; t; t = t->next) if (t->host_stack && sp - ADDR(t->host_stack) < t->host_size) return t->tls;
    return first.tls;
}
int host_readable(uint32_t a, uint32_t n) {
#ifdef __WIIU__
    return OSIsAddressValid(a) && OSIsAddressValid(a + n - 1);
#else
    return a >= guest_base && a - guest_base < guest_image_size - n;
#endif
}

/* For a program that seems stuck: what every thread is doing. Reads without locks. */
void threads_report(void (*say)(const char *fmt, ...)) {
    for (Thread *t = threads; t; t = t->next) {
#ifdef __WIIU__
        const OSThread *o = t == &first ? 0 : &t->host.os;
        say("thread %u: fn %x finished %d; os state %d suspended %d pc %x lr %x", (unsigned)t->id, (unsigned)(t->fn ? t->fn - guest_base : 0), t->finished,
            o ? (int)o->state : -1, o ? (int)o->suspendCounter : 0, o ? (unsigned)o->context.srr0 : 0, o ? (unsigned)o->context.lr : 0);
        if (o && !t->finished && host_readable(o->context.gpr[1], 8)) guest_where(o->context.srr0, o->context.gpr[1], 20);
#else
        say("thread %u: fn %x finished %d", (unsigned)t->id, (unsigned)(t->fn ? t->fn - guest_base : 0), t->finished);
#endif
        guest_asked(t->tls, 3);
    }
    for (int k = 0; k < BUCKETS; k++) for (Waiter *w = buckets[k].first; w; w = w->next)
        say("waiting at %x (image + %x) while %x; now %x", (unsigned)w->at, (unsigned)(w->at - guest_base), (unsigned)w->value, (unsigned)*WORD(w->at));
}

void threads_brief(char *s, uint32_t n) {                        /* without locks */
    uint32_t used = 0;
    for (Thread *t = threads; t && used < n; t = t->next) if (!t->finished)
        used += (uint32_t)snprintf(s + used, n - used, " %u %s%s", (unsigned)t->id, guest_last(t->tls), t->next ? "," : "");
}

void threads_look(void) {
#ifdef __WIIU__
    if (!threads || !OSTryLockMutex(&big)) return;               /* before there are any, there is no lock either */
    for (Thread *t = threads; t; t = t->next) if (t != &first && !t->finished) {
        if (t->host.os.state == OS_THREAD_STATE_READY) guest_note(t->host.os.context.srr0, t->tls, t->id);
        else if (t->host.os.state == OS_THREAD_STATE_WAITING && t->fn == threads_fixed) guest_note(0, t->tls, t->id | NOTE_WAITS);   /* and what the one that draws waits for */
    }
    OSUnlockMutex(&big);                                         /* one that runs on another core is not READY: what is known of it is old */
#endif
}

/* pthread_attr_t: flags 0, stack base 8, stack size 16, guard size 24, policy 32, priority 36 */
I(attr_init) { memset(P(0), 0, 56); stu64(X(0) + 16, DEFAULT_STACK); stu64(X(0) + 24, 4096); RETI(0); }
I(attr_setdetachstate) { if (X(1) > 1) { RETI(22); return; } stu32(X(0), (ldu32(X(0)) & ~1u) | X(1)); RETI(0); }
I(attr_setstacksize) { if (c->x[1] < 16384 || c->x[1] >> 31) { RETI(22); return; } stu64(X(0) + 16, c->x[1]); RETI(0); }
I(attr_setstack) { if (c->x[2] < 16384 || c->x[2] >> 31) { RETI(22); return; } stu64(X(0) + 8, X(1)); stu64(X(0) + 16, c->x[2]); RETI(0); }
I(attr_getstack) { stu64(X(1), ldu64(X(0) + 8)); stu64(X(2), ldu64(X(0) + 16)); RETI(0); }
I(attr_setschedpolicy) { stu32(X(0) + 32, X(1)); RETI(0); }
I(attr_setschedparam) { stu32(X(0) + 36, ldu32(X(1))); RETI(0); }
I(attr_getschedparam) { stu32(X(1), ldu32(X(0) + 36)); RETI(0); }
I(getattr_np) {
    uint32_t a = X(1);
    lock_on(&big);
    Thread *t = find(X(0));
    if (t) {
        memset(PTR(void, a), 0, 56);
        stu32(a, (uint32_t)t->detached); stu64(a + 8, t->stack); stu64(a + 16, t->stack_size); stu64(a + 24, 4096);
    }
    lock_off(&big);
    RETI(t ? 0 : 3);
}

I(pthread_create) {
    uint32_t a = X(1), want = a ? ldu32(a + 16) : DEFAULT_STACK;
    bury();
    Thread *t = calloc(1, sizeof *t);
    if (!t) { RETI(11); return; }
    t->stack = a ? ldu32(a + 8) : 0;
    t->stack_size = want;
    if (!t->stack) { t->stack = guest_block(want, 16); t->own_stack = 1; }
    t->tls = guest_block(TLS_SIZE, 16);
    if (!t->stack || !t->tls) { thread_free(t); RETI(11); return; }
    memset(PTR(void, t->tls), 0, TLS_SIZE);
    memcpy(PTR(void, t->tls + 40), PTR(void, (uint32_t)c->tls + 40), 8);         /* the stack protector's value */
    *WORD(t->tls + THREAD_AT) = ADDR(t);
    t->fn = X(2); t->arg = c->x[3];
    t->detached = a ? ldu32(a) & 1 : 0;
    stu64(X(0), t->tls);                                         /* before it starts: it may read it */
    lock_on(&big);
    t->id = next_id++;
    t->next = threads; threads = t;
    /* recompiled code keeps its registers and calls on the host's stack too */
    int ok = host_start(t, want < 1u << 20 ? 1u << 20 : (want + 15) & ~15u);
    if (!ok) threads = t->next;
    lock_off(&big);
    if (!ok) thread_free(t);
    RETI(ok ? 0 : 11);
}
I(pthread_join) {
    uint32_t out = X(1);
    int e = 0;
    lock_on(&big);
    Thread *t = find(X(0));
    if (!t) e = 3; else if (t == ME(c)) e = 35; else if (t->detached || t->joined || t == &first) e = 22; else t->joined = 1;
    lock_off(&big);
    if (e) { RETI(e); return; }
    host_join(t);
    if (out) stu64(out, t->result);
    lock_on(&big);
    Thread **p = &threads;
    while (*p != t) p = &(*p)->next;
    *p = t->next;
    lock_off(&big);
    thread_free(t);
    RETI(0);
}
I(pthread_detach) {
    int e = 0;
    lock_on(&big);
    Thread *t = find(X(0)), **p = &threads;
    if (!t) e = 3; else if (t->detached || t->joined) e = 22;
    else {
        t->detached = 1;
        if (t->finished) { while (*p != t) p = &(*p)->next; *p = t->next; t->dead = dead; dead = t; }
    }
    lock_off(&big);
    RETI(e);
}
I(pthread_exit) {
    Thread *t = ME(c);
    if (t == &first) guest_stop("pthread_exit in the main thread");
    t->result = c->x[0];
    longjmp(t->leave, 1);
}
I(pthread_self) { RET((uint32_t)c->tls); }
I(pthread_equal) { RETI(X(0) == X(1)); }
I(sched_yield) { host_relax(1); RETI(0); }
I(gettid) { RETI(thread_id(c)); }
I(getschedparam) { if (X(1)) stu32(X(1), 0); if (X(2)) stu32(X(2), 0); RETI(0); }
I(priority_max) { RETI(X(0) == 1 || X(0) == 2 ? 99 : 0); }
I(priority_min) { RETI(X(0) == 1 || X(0) == 2); }
I(zero) { RET(0); }

/* ---- values of each thread. A key has its top bit set, as on Android, so that 0 is never one. */
#define KEY(v) ((v) ^ 1u << 31)
I(pthread_key_create) {
    uint32_t k = 0;
    lock_on(&big);
    while (k < KEYS && keys[k].used) k++;
    if (k < KEYS) {
        for (Thread *t = threads; t; t = t->next) t->keys[k] = 0;
        keys[k].dtor = X(1); keys[k].used = 1;
        stu32(X(0), KEY(k));
    }
    lock_off(&big);
    RETI(k < KEYS ? 0 : 11);
}
I(pthread_key_delete) {
    uint32_t k = KEY(X(0));
    lock_on(&big);
    int ok = k < KEYS && keys[k].used;
    if (ok) keys[k].used = 0;
    lock_off(&big);
    RETI(ok ? 0 : 22);
}
I(pthread_getspecific) { uint32_t k = KEY(X(0)); RET(k < KEYS && keys[k].used ? ME(c)->keys[k] : 0); }
I(pthread_setspecific) { uint32_t k = KEY(X(0)); int ok = k < KEYS && keys[k].used; if (ok) ME(c)->keys[k] = c->x[1]; RETI(ok ? 0 : 22); }
I(__cxa_thread_atexit_impl) {                                    /* C++ thread_local destructors; the main thread's never run */
    Dtor *d = malloc(sizeof *d);
    if (!d) { RETI(-1); return; }
    d->fn = X(0); d->arg = c->x[1]; d->next = ME(c)->dtors;
    ME(c)->dtors = d;
    RETI(0);
}
I(pthread_once) {
    uint32_t a = X(0), f = X(1), s;
    for (;;) {
        if ((s = get(a)) == 2) break;
        if (!s && cas(a, 0, 1)) { guest_callback(c, f); SWAP(a, 2); futex_wake(a, 0xffffffffu); break; }
        if (s == 1) futex_wait(a, 1, -1);
    }
    ACQUIRE;
    RETI(0);
}

/* ---- mutex: type << 14 at 0 (Android's static initialisers), state 4 (0 free, 1 taken, 2 with waiters), owner 8, count 12 */
enum { NORMAL, RECURSIVE, ERRORCHECK };
#define TYPE(m) (ldu32(m) >> 14 & 3)
static void take(uint32_t m, uint32_t me) {
    if (!cas(m + 4, 0, 1)) while (SWAP(m + 4, 2)) futex_wait(m + 4, 2, -1);
    __atomic_store_n(WORD(m + 8), me, __ATOMIC_RELAXED);
}
static void release(uint32_t m) {
    __atomic_store_n(WORD(m + 8), 0, __ATOMIC_RELAXED);
    if (SWAP(m + 4, 0) == 2) futex_wake(m + 4, 1);
}
#define OWNER(m) __atomic_load_n(WORD((m) + 8), __ATOMIC_RELAXED)
I(mutexattr_init) { stu64(X(0), 0); RETI(0); }
I(mutexattr_settype) { if (X(1) > 2) { RETI(22); return; } stu64(X(0), X(1)); RETI(0); }
I(pthread_mutex_init) { uint32_t t = X(1) ? ldu32(X(1)) & 3 : 0; memset(P(0), 0, 40); stu32(X(0), t << 14); RETI(0); }
I(pthread_mutex_lock) {
    uint32_t m = X(0), me = (uint32_t)c->tls, t = TYPE(m);
    if (t && OWNER(m) == me) { if (t == ERRORCHECK) { RETI(35); return; } ++*WORD(m + 12); RETI(0); return; }
    take(m, me);
    RETI(0);
}
I(pthread_mutex_trylock) {
    uint32_t m = X(0), me = (uint32_t)c->tls;
    if (TYPE(m) == RECURSIVE && OWNER(m) == me) { ++*WORD(m + 12); RETI(0); return; }
    int ok = cas(m + 4, 0, 1);
    if (ok) __atomic_store_n(WORD(m + 8), me, __ATOMIC_RELAXED);
    RETI(ok ? 0 : 16);
}
I(pthread_mutex_unlock) {
    uint32_t m = X(0), t = TYPE(m);
    if (t) {
        if (OWNER(m) != (uint32_t)c->tls) { RETI(1); return; }
        if (*WORD(m + 12)) { --*WORD(m + 12); RETI(0); return; }
    }
    release(m);
    RETI(0);
}

/* ---- condition: a number that every signal changes. Times are of the real clock. */
I(cond_init) { memset(P(0), 0, 48); RETI(0); }
static int cond_wait(Ctx *c, uint32_t v, uint32_t m, uint32_t ts) {
    uint32_t me = (uint32_t)c->tls, n = get(v), depth = *WORD(m + 12);
    if (TYPE(m) && OWNER(m) != me) return 1;
    int64_t us = ts ? until(ts, 0) : -1;
    if (ts && ldu64(ts + 8) >= 1000000000) return 22;
    *WORD(m + 12) = 0;
    release(m);
    int r = futex_wait(v, n, us);
    take(m, me);
    *WORD(m + 12) = depth;
    return r == TIMEOUT && us < DAY ? 110 : 0;
}
I(pthread_cond_wait) { RETI(cond_wait(c, X(0), X(1), 0)); }
I(pthread_cond_timedwait) { RETI(cond_wait(c, X(0), X(1), X(2))); }
I(pthread_cond_signal) { ADD(X(0), 1); futex_wake(X(0), 1); RETI(0); }
I(pthread_cond_broadcast) { ADD(X(0), 1); futex_wake(X(0), 0xffffffffu); RETI(0); }

/* ---- read-write lock: state 0 (readers, or WRITER), waiters 4 */
#define WRITER 0xffffffffu
I(rwlock_init) { memset(P(0), 0, 56); RETI(0); }
I(pthread_rwlock_rdlock) {
    uint32_t a = X(0), s;
    while ((s = get(a)) == WRITER || !cas(a, s, s + 1)) if (s == WRITER) { ADD(a + 4, 1); futex_wait(a, s, -1); ADD(a + 4, -1); }
    RETI(0);
}
I(pthread_rwlock_wrlock) {
    uint32_t a = X(0), s;
    while ((s = get(a)) || !cas(a, 0, WRITER)) if (s) { ADD(a + 4, 1); futex_wait(a, s, -1); ADD(a + 4, -1); }
    RETI(0);
}
I(pthread_rwlock_unlock) {
    uint32_t a = X(0), s;
    do if (!(s = get(a))) { RETI(1); return; } while (!cas(a, s, s == WRITER ? 0 : s - 1));
    if (get(a + 4)) futex_wake(a, 0xffffffffu);                  /* also when readers remain: a writer waits for this very number */
    RETI(0);
}

/* ---- semaphore: the count at 0 */
I(sem_init) { if (X(2) >> 31) { host_errno_linux(22); RETI(-1); return; } *WORD(X(0)) = X(2); FENCE; RETI(0); }
I(sem_post) { ADD(X(0), 1); futex_wake(X(0), 1); RETI(0); }
I(sem_getvalue) { stu32(X(1), get(X(0))); RETI(0); }
static int sem_take(uint32_t a) { uint32_t v; while ((v = get(a))) if (cas(a, v, v - 1)) return 1; return 0; }
I(sem_trywait) { if (sem_take(X(0))) { RETI(0); return; } host_errno_linux(11); RETI(-1); }
I(sem_wait) { while (!sem_take(X(0))) futex_wait(X(0), 0, -1); RETI(0); }
I(sem_timedwait) {
    while (!sem_take(X(0))) {
        int64_t us = until(X(1), 0);
        if (!us) { host_errno_linux(110); RETI(-1); return; }
        futex_wait(X(0), 0, us);
    }
    RETI(0);
}

/* ---- the system call itself, which newer C++ libraries use. Here the word is the guest's own. */
int guest_futex(Ctx *c) {
    uint32_t a = X(1), op = X(2) & 127, ts = X(4);
    if (op == 1 || op == 10) { RET(futex_wake(a, X(3))); return 1; }
    if (op != 0 && op != 9) return 0;
    int64_t us = -1;
    if (ts && op == 9) us = until(ts, !(X(2) & 256));
    else if (ts) { uint64_t s = ldu64(ts); us = s >= 86400 ? DAY : (int64_t)(s * 1000000 + (ldu64(ts + 8) + 999) / 1000); }
    int r = futex_wait(a, LE32(X(3)), us);
    if (r == WOKEN || (r == TIMEOUT && us == DAY)) { RET(0); return 1; }
    host_errno_linux(r == CHANGED ? 11 : 110);
    RETL(-1);
    return 1;
}

const HostFn host_threads[] = {
    F(pthread_create), F(pthread_join), F(pthread_detach), F(pthread_exit), F(pthread_self), F(pthread_equal), F(sched_yield), F(gettid),
    { "pthread_attr_init", i_attr_init }, { "pthread_attr_destroy", i_zero }, { "pthread_attr_setdetachstate", i_attr_setdetachstate },
    { "pthread_attr_setstacksize", i_attr_setstacksize }, { "pthread_attr_setstack", i_attr_setstack }, { "pthread_attr_getstack", i_attr_getstack },
    { "pthread_attr_setschedpolicy", i_attr_setschedpolicy }, { "pthread_attr_setschedparam", i_attr_setschedparam },
    { "pthread_attr_getschedparam", i_attr_getschedparam }, { "pthread_getattr_np", i_getattr_np },
    { "pthread_getschedparam", i_getschedparam }, { "pthread_setschedparam", i_zero }, { "pthread_setname_np", i_zero },
    { "sched_get_priority_max", i_priority_max }, { "sched_get_priority_min", i_priority_min },
    { "pthread_atfork", i_zero }, { "__register_atfork", i_zero },
    F(pthread_key_create), F(pthread_key_delete), F(pthread_getspecific), F(pthread_setspecific), F(__cxa_thread_atexit_impl), F(pthread_once),
    { "pthread_mutexattr_init", i_mutexattr_init }, { "pthread_mutexattr_destroy", i_zero }, { "pthread_mutexattr_settype", i_mutexattr_settype },
    { "pthread_mutexattr_setpshared", i_zero },
    F(pthread_mutex_init), { "pthread_mutex_destroy", i_zero }, F(pthread_mutex_lock), F(pthread_mutex_trylock), F(pthread_mutex_unlock),
    { "pthread_condattr_init", i_mutexattr_init }, { "pthread_condattr_destroy", i_zero },
    { "pthread_cond_init", i_cond_init }, { "pthread_cond_destroy", i_zero }, F(pthread_cond_wait), F(pthread_cond_timedwait), F(pthread_cond_signal), F(pthread_cond_broadcast),
    { "pthread_rwlock_init", i_rwlock_init }, { "pthread_rwlock_destroy", i_zero }, F(pthread_rwlock_rdlock), F(pthread_rwlock_wrlock), F(pthread_rwlock_unlock),
    F(sem_init), { "sem_destroy", i_zero }, F(sem_post), F(sem_getvalue), F(sem_trywait), F(sem_wait), F(sem_timedwait),
};
const unsigned host_threads_count = sizeof host_threads / sizeof *host_threads;
