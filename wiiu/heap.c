/* malloc and the rest. The C library's keeps its lists inside the blocks that were given back, looks through them one by
 * one, and trusts them: a program that wrote in one of them left a list without end, with the lock taken. Here the lists
 * are in the headers, each request takes the same short time, and a block that is given back twice, or whose neighbour
 * was written on, is told and left alone. Free blocks are in lists by size, 16 for each power of two. */
#include "heap.h"
#include "guest.h"
#include <coreinit/interrupts.h>
#include <coreinit/memexpheap.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <errno.h>
#include <malloc.h>
#include <reent.h>
#include <string.h>
#include <unistd.h>

typedef struct Block {
    uint32_t size;                                               /* with this header; the lowest bit: it is free */
    struct Block *before;                                        /* the one that ends where this begins */
    union { struct Block *next; uint32_t asked; };
    union { struct Block *prev; uint32_t seal; };
} Block;
_Static_assert(sizeof(Block) == 16, "what follows it is aligned to 16 bytes");
#define HEAD 16u
#define LEAST 32u
#define LARGE (256u << 10)                                       /* these go to the other end, so that the small ones do not cut up their places */
#define SEAL(b) ((uint32_t)(uintptr_t)(b) ^ 0xa110c8edu)
#define AT(b, n) ((Block *)((uintptr_t)(b) + (n)))
#define SIZE(b) ((b)->size & ~1u)
#define AFTER(b) AT(b, SIZE(b))
static Block *lists[24][16], *first, *last;                      /* last: an empty one in use, which ends it all */
static uint32_t rows, row[24], used, peak, whole, free_n;

/* ---- one thread at a time. The interrupts stop first: whoever is in can not lose its turn, and who waits lets the others go on */
static uint32_t holder;
static BOOL had;                                                 /* whether that thread had interrupts */
static volatile OSTime since;
static OSTime longest;
static void lock(void) {
    const uint32_t me = (uint32_t)(uintptr_t)OSGetCurrentThread();
    for (unsigned n = 1;; n++) {
        const BOOL was = OSDisableInterrupts();
        if (guest_cas32(&holder, 0, me)) { __atomic_thread_fence(__ATOMIC_SEQ_CST); had = was; since = OSGetSystemTime(); return; }
        OSRestoreInterrupts(was);
        if (n % 256 == 0 && was) OSSleepTicks(OSMicrosecondsToTicks(50));
    }
}
static void unlock(void) {
    const BOOL was = had;
    const OSTime t = OSGetSystemTime() - since;
    if (t > longest) longest = t;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&holder, 0, __ATOMIC_SEQ_CST);
    OSRestoreInterrupts(was);
}
const void *heap_holder(unsigned *seconds) {
    const uint32_t t = __atomic_load_n(&holder, __ATOMIC_RELAXED);
    const OSTime s = OSTicksToSeconds(OSGetSystemTime() - since);
    *seconds = t && s > 0 && s < 1 << 20 ? (unsigned)s : 0;
    return (const void *)(uintptr_t)t;
}
int heap_let_go(void) {
    if (holder != (uint32_t)(uintptr_t)OSGetCurrentThread()) return 0;
    __atomic_store_n(&holder, 0, __ATOMIC_SEQ_CST);
    return 1;
}

/* ---- what is wrong */
enum { TWICE, NOT_ONE, PAST, LIST, WRONGS };
static struct { uint32_t n, at, asked, by; uint32_t words[4]; } wrong[WRONGS];
static void tell(int k, const Block *b, const Block *shown, const void *by) {   /* the last of each kind is kept */
    wrong[k].n++; wrong[k].at = (uint32_t)(uintptr_t)b + HEAD; wrong[k].asked = b->asked; wrong[k].by = (uint32_t)(uintptr_t)by;
    memcpy(wrong[k].words, shown, 16);
}
void heap_tell(void (*say)(const char *fmt, ...)) {
    static const char *const what[] = { "given back twice", "given back, and it is not a block", "was written past its end", "a list of free blocks is broken" };
    static uint32_t told[WRONGS];
    for (int k = 0; k < WRONGS; k++) if (wrong[k].n != told[k]) {
        told[k] = wrong[k].n;
        say("memory: %s: %u times, the last %#x of %u bytes, by %#x; %08x %08x %08x %08x", what[k], (unsigned)told[k], (unsigned)wrong[k].at, (unsigned)wrong[k].asked, (unsigned)wrong[k].by,
            (unsigned)wrong[k].words[0], (unsigned)wrong[k].words[1], (unsigned)wrong[k].words[2], (unsigned)wrong[k].words[3]);
    }
    uint32_t most = 0;
    lock();
    for (int f = 23; f >= 0 && !most; f--) if (row[f]) for (const Block *b = lists[f][31 - __builtin_clz(row[f])]; b; b = b->next) if (SIZE(b) > most) most = SIZE(b);
    const OSTime t = longest;
    const uint32_t n = free_n;
    unlock();
    longest = 0;
    say("memory: %u MiB at most, %u free pieces, the largest of %u KiB; %u us the longest request", (unsigned)peak >> 20, (unsigned)n, (unsigned)most >> 10, (unsigned)OSTicksToMicroseconds(t));
}

/* ---- the lists */
static void class_of(uint32_t size, int *f, int *s) {
    if (size < 256) { *f = 0; *s = (int)(size >> 4); return; }
    const int top = 31 - __builtin_clz(size);
    *f = top - 7; *s = (int)(size >> (top - 4) & 15);
}
static void put(Block *b, uint32_t size) {
    int f, s;
    class_of(size, &f, &s);
    b->size = size | 1;
    b->prev = 0; b->next = lists[f][s];
    if (b->next) b->next->prev = b;
    lists[f][s] = b;
    row[f] |= 1u << s; rows |= 1u << f;
    AFTER(b)->before = b;
    free_n++;
}
static void drop(Block *b) {
    int f, s;
    class_of(SIZE(b), &f, &s);
    if (b->next) b->next->prev = b->prev;
    if (b->prev) b->prev->next = b->next; else lists[f][s] = b->next;
    if (!lists[f][s] && !(row[f] &= ~(1u << s))) rows &= ~(1u << f);
    free_n--;
}
static int whole_one(const Block *b) { return b >= first && b < last && !((uintptr_t)b & 15) && b->size & 1 && SIZE(b) >= LEAST && SIZE(b) <= (uintptr_t)last - (uintptr_t)b && !(SIZE(b) & 15) && AFTER(b)->before == b; }
static int mine(const Block *b) { return b >= first && b < last && !((uintptr_t)b & 15) && b->seal == SEAL(b) && !(b->size & 1); }
/* Where in a free block: its header's place, or 0. What is left at each side is nothing, or enough for a block */
static Block *place(const Block *b, uint32_t size, uint32_t align) {
    const uintptr_t start = (uintptr_t)b, end = start + SIZE(b);
    if (end - start < size) return 0;
    uintptr_t at = size >= LARGE ? ((end - size + HEAD) & -(uintptr_t)align) - HEAD : ((start + HEAD + align - 1) & -(uintptr_t)align) - HEAD;
    if (size >= LARGE) { while (at > start && at - start < LEAST) at -= align; }
    else while (at > start && at - start < LEAST) at += align;
    return at >= start && at < end && end - at >= size ? (Block *)at : 0;
}
static void begin(void) {                                        /* all the memory that there is */
    char *p = sbrk(0);
    uint32_t n = MEMGetSizeForMBlockExpHeap(p) & ~0xffffu;
    while (n && sbrk((ptrdiff_t)n) == (void *)-1) n -= 0x10000;
    const uintptr_t start = ((uintptr_t)p + 15) & ~(uintptr_t)15, end = ((uintptr_t)p + n) & ~(uintptr_t)15;
    if (end - start < 4096) return;
    first = (Block *)start; last = (Block *)(end - HEAD);
    last->size = HEAD; last->seal = SEAL(last); last->asked = 0;
    first->before = 0;
    whole = (uint32_t)(end - start);
    put(first, (uint32_t)((uintptr_t)last - start));
}
static Block *find(uint32_t size, uint32_t align, Block **at) {
    int f, s, g, t;
    const uint32_t sure = align > 16 ? size + align + LEAST : size;
    class_of(size, &f, &s);
    /* any of this class and above is enough; those below it, from the one of the size itself, have to be looked at */
    class_of(sure < 256 ? sure : sure + (1u << (27 - __builtin_clz(sure))) - 1, &g, &t);
    while (f < g || (f == g && s < t)) {
        int n = 0;
        for (Block *b = lists[f][s]; b && n < 32; b = b->next, n++) if ((*at = place(b, size, align))) return b;
        if (++s == 16) { s = 0; f++; }
    }
    uint32_t some = row[g] & (~0u << t);
    if (!some) {
        const uint32_t above = rows & (~0u << g << 1);
        if (!above) return 0;
        g = __builtin_ctz(above); some = row[g];
    }
    Block *b = lists[g][__builtin_ctz(some)];
    return (*at = place(b, size, align)) ? b : 0;
}
static void *take(uint32_t asked, uint32_t align, const void *by) {
    if (align < 16) align = 16;
    if (align & (align - 1) || asked > 0x3f000000u || align > 0x01000000u) return 0;
    uint32_t size = (asked + HEAD + 15) & ~15u;
    if (size < LEAST) size = LEAST;
    void *p = 0;
    lock();
    if (!first) begin();
    Block *at = 0, *b = first ? find(size, align, &at) : 0;
    while (b && !whole_one(b)) {                                 /* somebody wrote on its header: what is after it in the list is lost */
        int f = 0, s = 0;
        tell(LIST, b, b, by);
        for (int k = 0; k < 24 * 16; k++) if (lists[k / 16][k % 16] == b) { f = k / 16; s = k % 16; }
        lists[f][s] = 0;
        if (!(row[f] &= ~(1u << s))) rows &= ~(1u << f);
        b = find(size, align, &at);
    }
    if (b) {
        const uint32_t ahead = (uint32_t)((uintptr_t)at - (uintptr_t)b), all = SIZE(b), rest = all - ahead - size;
        Block *before = b->before;
        drop(b);
        at->size = rest >= LEAST ? size : size + rest;
        if (ahead) { at->before = b; put(b, ahead); } else at->before = before;
        if (rest >= LEAST) { Block *r = AT(at, size); r->before = at; put(r, rest); } else AFTER(at)->before = at;
        at->asked = asked; at->seal = SEAL(at);
        used += at->size;
        if (used > peak) peak = used;
        p = AT(at, HEAD);
    }
    unlock();
    return p;
}
static void give(void *p, const void *by) {
    if (!p) return;
    Block *b = AT(p, -HEAD);
    lock();
    if (!mine(b)) tell(whole_one(b) ? TWICE : NOT_ONE, b >= first && b < last ? b : last, b >= first && b < last ? b : last, by);
    else {
        uint32_t size = b->size;
        Block *n = AFTER(b), *l = b->before;
        const int good = n > b && n <= last && n->before == b && (n == last || mine(n) || whole_one(n));
        if (!good) tell(PAST, b, n > b && n <= last ? n : b, by);   /* it stays in use: nothing may be built on it */
        else {
            used -= size;
            b->seal = 0;
            if (n != last && n->size & 1) { drop(n); size += SIZE(n); }
            if (l && l->size & 1 && whole_one(l)) { drop(l); size += SIZE(l); b = l; }
            put(b, size);
        }
    }
    unlock();
}
#define BY __builtin_return_address(0)
static void *none(struct _reent *r) { r->_errno = ENOMEM; return 0; }
void *_malloc_r(struct _reent *r, size_t n) { void *p = take(n, 16, BY); return p ? p : none(r); }
void *_memalign_r(struct _reent *r, size_t align, size_t n) { void *p = take(n, align, BY); return p ? p : none(r); }
void _free_r(struct _reent *r, void *p) { (void)r; give(p, BY); }
void *_calloc_r(struct _reent *r, size_t a, size_t b) {
    size_t n;
    void *p = __builtin_mul_overflow(a, b, &n) ? 0 : take(n, 16, BY);
    return p ? memset(p, 0, n) : none(r);
}
size_t _malloc_usable_size_r(struct _reent *r, void *p) { (void)r; return p && mine(AT(p, -HEAD)) ? AT(p, -HEAD)->size - HEAD : 0; }
void *_realloc_r(struct _reent *r, void *old, size_t n) {
    if (!old) { void *p = take(n, 16, BY); return p ? p : none(r); }
    if (!n) { give(old, BY); return 0; }
    const size_t room = _malloc_usable_size_r(r, old);
    if (n <= room && n + HEAD >= room / 2) return old;
    void *p = take(n, 16, BY);
    if (!p) return n <= room ? old : none(r);
    memcpy(p, old, room < n ? room : n);
    give(old, BY);
    return p;
}
struct mallinfo _mallinfo_r(struct _reent *r) {
    (void)r;
    return (struct mallinfo){ .arena = whole, .uordblks = used, .fordblks = whole - used, .usmblks = peak, .ordblks = free_n };
}
void *_valloc_r(struct _reent *r, size_t n) { return _memalign_r(r, 4096, n); }
void *_pvalloc_r(struct _reent *r, size_t n) { return _memalign_r(r, 4096, (n + 4095) & ~(size_t)4095); }
int _mallopt_r(struct _reent *r, int what, int to) { (void)r; (void)what; (void)to; return 0; }
int _malloc_trim_r(struct _reent *r, size_t n) { (void)r; (void)n; return 0; }
void _malloc_stats_r(struct _reent *r) { (void)r; }
