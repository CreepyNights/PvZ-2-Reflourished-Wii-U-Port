/* For the files that stand in for Android's libraries: a function reads its arguments from the guest's
 * registers and leaves its result there. Guest structs are 64-bit and little-endian; host ones never
 * cross over as they are. */
#ifndef HOST_H
#define HOST_H
#include "guest.h"
#define X(n) ((uint32_t)c->x[n])
#define P(n) PTR(void, X(n))
#define S(n) PTR(char, X(n))
#define RET(v) (c->x[0] = (uint64_t)(v))
#define RETP(p) RET((uint32_t)(uintptr_t)(p))
#define RETI(v) RET((uint32_t)(int32_t)(v))
#define RETL(v) RET((uint64_t)(int64_t)(v))
#define ADDR(p) ((uint32_t)(uintptr_t)(p))
#define I(name) static void i_##name(Ctx *c)
#define F(name) { #name, i_##name }
#define FF(name) F(name), F(name##f)
typedef struct { const char *name; void (*fn)(Ctx *); } HostFn;
extern const HostFn *const host_core, host_text[], host_file[], host_sys[], host_zlib[], host_threads[];
extern const HostFn host_gl[] __attribute__((weak));             /* only in programs that draw */
extern const unsigned host_gl_count __attribute__((weak));
extern const HostFn host_sound[] __attribute__((weak));          /* only in programs that sound */
extern const unsigned host_sound_count __attribute__((weak));
extern const HostFn host_throw[] __attribute__((weak));          /* only in programs with C++ exceptions */
extern const unsigned host_throw_count __attribute__((weak));
extern uint32_t host_thrown __attribute__((weak));               /* how many there have been */
extern const unsigned host_core_count, host_text_count, host_file_count, host_sys_count, host_zlib_count, host_threads_count;

void gl_frame(uint32_t n);                                       /* after frame n, counted from 1 */

uint32_t guest_block(uint32_t size, uint32_t align);             /* the guest's malloc and free */
void guest_unblock(uint32_t a);

/* Where variable arguments come from: a call's own registers and stack, or a va_list. */
typedef struct { Ctx *c; int gr, vr; uint32_t stack, list; } Args;
Args args_call(Ctx *c, int gr);                                  /* gr: how many named integer arguments */
Args args_list(uint32_t va_list);
uint64_t arg_int(Args *a);
double arg_double(Args *a);
double arg_quad(Args *a);                                        /* long double is 128 bits on Android */
double quad_to_double(uint64_t lo, uint64_t hi);
void double_to_quad(double v, uint64_t *lo, uint64_t *hi);

/* Formats into a new host string (free it); wide: the format is wchar_t. NULL: no memory. */
char *host_format(uint32_t fmt, int wide, Args *a, uint32_t *len);
typedef struct { int (*get)(void *); void (*unget)(void *, int); void *from; } Source;
int host_scan(Source *s, uint32_t fmt, int wide, Args *a);
uint32_t utf8_put(char *d, uint32_t cp);                         /* bytes written */

#define ERRNO_AT 128                                             /* where the guest's errno lives in its thread block */
int errno_linux(int host);                                       /* the numbers differ between C libraries */
#define host_errno_linux(e) stu32((uint32_t)c->tls + ERRNO_AT, (uint32_t)(e))
#define host_errno(e) host_errno_linux(errno_linux(e))
uint32_t host_data(const char *name);                            /* variables the guest imports; 0: unknown */
extern char guest_root[256];                                     /* the folder that is the guest's "/" */
extern void (*host_halt)(void);                                  /* what a thread does after a fatal error; NULL: abort */
void guest_where(uint32_t pc, uint32_t sp, int most);            /* says which guest functions a PowerPC stack is in */
void guest_asked(uint32_t block, int most);                      /* says what a thread asked of Android last */
void guest_note(uint32_t pc, uint32_t block, uint32_t who);      /* where the time goes: one look at a thread */
const char *guest_last(uint32_t block);                          /* what it asked of Android last */
void threads_brief(char *s, uint32_t n);                         /* the same of every thread, in a line */
#define NOTE_WAITS (1u << 31)                                    /* with who: it is not running */
void guest_noted(uint32_t looks, int most);                      /* says where the threads were most since the last time */
extern uint32_t threads_fixed, threads_fixed_to;                 /* the thread that runs this guest function is made for this core of the console */
uint32_t threads_block(uint32_t sp);                             /* the block of the thread with this PowerPC stack */
#define TLS_SIZE 512                                             /* that block: Android's part, ours from 128 on, and from 256 what it asked */
int host_readable(uint32_t a, uint32_t n);                       /* whether reading there is safe */
extern uint64_t host_read, host_read_time;                       /* bytes read from files so far, and nanoseconds in it */
extern uint32_t host_reads;                                      /* how many times */
int host_path(char *out, uint32_t size, const char *guest);      /* 0: too long */
void threads_init(uint32_t tls, uint32_t stack, uint32_t size);
uint32_t thread_id(Ctx *c);
void threads_report(void (*say)(const char *fmt, ...));
void threads_look(void);                                         /* notes what those that could go on are at: for a thread that interrupts them */
int guest_futex(Ctx *c);                                         /* 0: an operation that is not known */
void host_lock(void);                                            /* for the tables of files, mappings and variables */
void host_unlock(void);
void java_lock(void), java_unlock(void);                        /* for runtime/jni.c */
void time_to_guest(uint32_t tm, const void *host_tm);
#endif
