/* Time, environment, locale, log, and what a console does not have: processes, users and, for now, the network. */
#include "host.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

int errno_linux(int e) {
    static const short map[][2] = { { ENAMETOOLONG, 36 }, { ENOSYS, 38 }, { ENOTEMPTY, 39 }, { ELOOP, 40 }, { EILSEQ, 84 }, { EOVERFLOW, 75 }, { ETIMEDOUT, 110 } };
    for (unsigned k = 0; k < sizeof map / sizeof *map; k++) if (map[k][0] == e) return map[k][1];
    return e > 0 && e <= 34 ? e : 5;                                 /* 1 to 34 are the same everywhere */
}
I(__errno) { RET((uint32_t)c->tls + ERRNO_AT); }

/* ---- time. The console's clock has no zone: local time is taken as UTC. */
static int64_t now(int monotonic, int32_t *ns) {
    struct timespec t = { 0, 0 };
    clock_gettime(monotonic ? CLOCK_MONOTONIC : CLOCK_REALTIME, &t);
    *ns = (int32_t)t.tv_nsec;
    return t.tv_sec;
}
I(time) { int32_t ns; int64_t t = now(0, &ns); if (X(0)) stu64(X(0), (uint64_t)t); RETL(t); }
I(clock_gettime) { int32_t ns; int64_t t = now(X(0) != 0 && X(0) != 5, &ns); stu64(X(1), (uint64_t)t); stu64(X(1) + 8, (uint64_t)ns); RETI(0); }
I(gettimeofday) { int32_t ns; int64_t t = now(0, &ns); if (X(0)) { stu64(X(0), (uint64_t)t); stu64(X(0) + 8, (uint64_t)(ns / 1000)); } RETI(0); }
I(clock) { static int64_t t0; int32_t ns; int64_t t = now(1, &ns); if (!t0) t0 = t; RETL((t - t0) * 1000000 + ns / 1000); }
/* the console's nanosleep writes to its second argument even if it is NULL */
static void nap(int64_t s, int64_t ns) { struct timespec t = { (time_t)s, (long)ns }, left; nanosleep(&t, &left); }
I(nanosleep) { nap((int64_t)ldu64(X(0)), (int64_t)ldu64(X(0) + 8)); if (X(1)) { stu64(X(1), 0); stu64(X(1) + 8, 0); } RETI(0); }
I(usleep) { nap(X(0) / 1000000, X(0) % 1000000 * 1000); RETI(0); }

static int64_t days(int64_t y, int m, int d) {                       /* since 1970; m from 1 */
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
static void split(int64_t t, struct tm *o) {
    int64_t d = t / 86400, s = t % 86400;
    if (s < 0) { s += 86400; d--; }
    int64_t z = d + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int m = (int)(mp < 10 ? mp + 3 : mp - 9);
    int64_t y = yoe + era * 400 + (m <= 2);
    memset(o, 0, sizeof *o);
    o->tm_sec = (int)(s % 60); o->tm_min = (int)(s / 60 % 60); o->tm_hour = (int)(s / 3600);
    o->tm_mday = (int)(doy - (153 * mp + 2) / 5 + 1); o->tm_mon = m - 1; o->tm_year = (int)(y - 1900);
    o->tm_wday = (int)(((d + 4) % 7 + 7) % 7); o->tm_yday = (int)(d - days(y, 1, 1));
}
void time_to_guest(uint32_t a, const void *host_tm) {
    const struct tm *t = host_tm;
    const int v[9] = { t->tm_sec, t->tm_min, t->tm_hour, t->tm_mday, t->tm_mon, t->tm_year, t->tm_wday, t->tm_yday, 0 };
    for (uint32_t k = 0; k < 9; k++) stu32(a + 4 * k, (uint32_t)v[k]);
    stu64(a + 40, 0); stu64(a + 48, ADDR("UTC"));
}
static void tm_in(uint32_t a, struct tm *t) {
    memset(t, 0, sizeof *t);
    t->tm_sec = lds32(a); t->tm_min = lds32(a + 4); t->tm_hour = lds32(a + 8); t->tm_mday = lds32(a + 12); t->tm_mon = lds32(a + 16);
    t->tm_year = lds32(a + 20); t->tm_wday = lds32(a + 24); t->tm_yday = lds32(a + 28);
}
static uint32_t shared_tm(void) { static uint32_t a; return a ? a : (a = guest_alloc(64)); }
I(gmtime_r) { struct tm t; split((int64_t)ldu64(X(0)), &t); time_to_guest(X(1), &t); RET(X(1)); }
I(gmtime) { struct tm t; split((int64_t)ldu64(X(0)), &t); time_to_guest(shared_tm(), &t); RET(shared_tm()); }
I(timegm) {
    struct tm t;
    tm_in(X(0), &t);
    int64_t mon = t.tm_mon, y = (int64_t)t.tm_year + 1900 + mon / 12;
    mon %= 12;
    if (mon < 0) { mon += 12; y--; }
    int64_t r = ((days(y, (int)mon + 1, 1) + t.tm_mday - 1) * 24 + t.tm_hour) * 3600 + (int64_t)t.tm_min * 60 + t.tm_sec;
    split(r, &t);
    time_to_guest(X(0), &t);
    RETL(r);
}
I(strftime) {
    struct tm t;
    tm_in(X(3), &t);
    RET(strftime(S(0), X(1), S(2), &t));
}
I(ctime) {
    static uint32_t s;
    struct tm t;
    if (!s) s = guest_alloc(64);
    split((int64_t)ldu64(X(0)), &t);
    strftime(PTR(char, s), 64, "%a %b %e %H:%M:%S %Y\n", &t);
    RET(s);
}

/* ---- environment */
static struct { char *name; uint32_t value; } env[32];
static int env_at(const char *n) { for (int k = 0; k < 32; k++) if (env[k].name && !strcmp(env[k].name, n)) return k; return -1; }
I(getenv) { host_lock(); int k = env_at(S(0)); RET(k < 0 ? 0 : env[k].value); host_unlock(); }
static void set_env(Ctx *c) {
    int k = env_at(S(0));
    if (!*S(0) || strchr(S(0), '=')) { host_errno_linux(22); RETI(-1); return; }
    if (k >= 0 && !X(2)) { RETI(0); return; }
    if (k < 0) for (k = 0; k < 32 && env[k].name; k++) { }
    uint32_t n = (uint32_t)strlen(S(1)) + 1, v = k < 32 ? guest_block(n, 16) : 0;
    if (v && !env[k].name && !(env[k].name = strdup(S(0)))) v = 0;
    if (!v) { host_errno_linux(12); RETI(-1); return; }
    memcpy(PTR(void, v), S(1), n);
    env[k].value = v;                                                /* the old text stays: someone may hold it */
    RETI(0);
}
I(setenv) { host_lock(); set_env(c); host_unlock(); }
I(unsetenv) { host_lock(); int k = env_at(S(0)); if (k >= 0) { free(env[k].name); env[k].name = 0; } host_unlock(); RETI(0); }

/* ---- locale: always "C", with UTF-8 characters, as on Android */
I(setlocale) { const char *n = X(1) ? S(1) : ""; if (*n && strcmp(n, "C") && strcmp(n, "POSIX") && !strstr(n, "UTF-8")) RET(0); else RETP("C"); }
I(newlocale) { RET(1); }
I(nothing) { (void)c; }
I(localeconv) {
    static uint32_t s;
    if (!s) {
        s = guest_alloc(96);
        for (uint32_t k = 0; k < 10; k++) stu64(s + 8 * k, ADDR(k ? "" : "."));
        memset(PTR(void, s + 80), 255, 14);
    }
    RET(s);
}

/* ---- log */
static void say(const char *tag, const char *text) { host_sayf("[%s] %s", tag, text); }
I(__android_log_print) { Args a = args_call(c, 3); uint32_t n; char *s = host_format(X(2), 0, &a, &n); say(X(1) ? S(1) : "", s ? s : ""); free(s); RETI(1); }
I(__android_log_write) { say(X(1) ? S(1) : "", S(2)); RETI(1); }
I(syslog) { Args a = args_call(c, 2); uint32_t n; char *s = host_format(X(1), 0, &a, &n); say("syslog", s ? s : ""); free(s); }
I(android_set_abort_message) { if (X(0)) say("abort", S(0)); }

/* ---- the system */
I(exit) { exit((int)X(0)); }
I(_exit) { fflush(0); _exit((int)X(0)); }
I(raise) { host_sayf("signal %u", (unsigned)X(0)); guest_stop("raise"); }
I(getpid) { RETI(1000); }
I(getppid) { RETI(1); }
I(sysconf) {                                                         /* Android's numbers */
    switch (X(0)) {
    case 0x06: RET(100); break;
    case 0x0b: RET(128); break;
    case 0x27: case 0x28: RET(4096); break;
    case 0x60: case 0x61: RET(3); break;
    case 0x62: RET(0x30000); break;                                  /* 768 MiB */
    default: host_errno_linux(22); RETL(-1);
    }
}
I(__system_property_get) { stu8(X(1), 0); RETI(0); }             /* what the phone is: nothing known */
I(getauxval) { RET(X(0) == 16 ? 3 : X(0) == 6 ? 4096 : 0); }         /* floating point and vectors; no crypto */
static uint64_t seed;
static uint32_t noise(void) {                                        /* splitmix64 from the clock: not for secrets */
    int32_t ns;
    if (!seed) { seed = (uint64_t)now(0, &ns) * 1000003u; seed ^= (uint64_t)(uint32_t)ns << 20 ^ ADDR(&seed); }
    uint64_t z = seed += 0x9e3779b97f4a7c15ull;
    z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull; z = (z ^ z >> 27) * 0x94d049bb133111ebull;
    return (uint32_t)(z ^ z >> 31);
}
I(getentropy) {
    if (c->x[1] > 256) { host_errno_linux(5); RETI(-1); return; }
    for (uint32_t k = 0; k < X(1); k++) PTR(uint8_t, X(0))[k] = (uint8_t)noise();
    RETI(0);
}
static uint64_t dice = 1;
I(srand) { dice = X(0); }
I(rand) { dice = dice * 6364136223846793005ull + 1; RETI(dice >> 33); }   /* 0 to 2^31 - 1; not Android's sequence */
I(syscall) {
    if (X(0) == 178) { RETI(thread_id(c)); return; }                 /* gettid */
    if (X(0) == 98 && guest_futex(c)) return;
    host_sayf("syscall %u refused", (unsigned)X(0));
    host_errno_linux(38); RETL(-1);
}
I(prctl) { RETI(0); }
I(gethostname) { if (c->x[1] < 5) { host_errno_linux(36); RETI(-1); return; } strcpy(S(0), "wiiu"); RETI(0); }
I(select) {                                                          /* there is nothing to wait for but the time */
    if (X(4)) nap((int64_t)ldu64(X(4)), (int64_t)ldu64(X(4) + 8) * 1000);
    for (int k = 1; k < 4; k++) if (X(k)) memset(P(k), 0, 128);
    RETI(0);
}
I(poll) { if ((int32_t)X(2) > 0) nap(X(2) / 1000, X(2) % 1000 * 1000000); RETI(0); }
I(__FD_SET_chk) { PTR(uint8_t, X(1))[X(0) / 8] |= (uint8_t)(1 << X(0) % 8); }
I(__FD_ISSET_chk) { RETI(PTR(uint8_t, X(1))[X(0) / 8] >> X(0) % 8 & 1); }
/* The game's own libraries are the only ones. A handle is a pointer to their entry; 0 looks in all. */
I(dlopen) {
    const char *n = X(0) ? S(0) : 0, *b = n ? strrchr(n, '/') : 0;
    if (!n) { RET(1); return; }
    for (uint32_t k = 0; k < guest_lib_count; k++) if (!strcmp(guest_libs[k].name, b ? b + 1 : n)) { RETP(&guest_libs[k]); return; }
    host_sayf("dlopen %s: not here", n);
    RET(0);
}
I(dlsym) {
    uint32_t h = X(0), a = guest_symbol(h >= ADDR(guest_libs) && h < ADDR(guest_libs + guest_lib_count) ? PTR(const GuestLib, h) : 0, S(1));
    if (!a) host_sayf("dlsym %s: not here", S(1));
    RET(a);
}
I(dl_iterate_phdr) {                                             /* struct: address 0, name 8, program headers 16, how many 24 */
    uint32_t f = X(0), sp = X(31), info = guest_block(64, 16);
    uint64_t arg = c->x[1];
    c->x[0] = 0;
    for (uint32_t k = 0; k < guest_lib_count && !X(0); k++) {
        uint32_t at = guest_base + guest_libs[k].start;
        memset(PTR(void, info), 0, 64);
        stu64(info, at); stu64(info + 8, ADDR(guest_libs[k].name));
        stu64(info + 16, at + ldu32(at + 32)); stu16(info + 24, ldu16(at + 56));
        c->x[0] = info; c->x[1] = 64; c->x[2] = arg; c->x[31] = sp;
        guest_call(c, f);
    }
    guest_unblock(info);
}
I(dlerror) { RETP("not available"); }
I(gai_strerror) { RETP("no network"); }
I(getaddrinfo) { RETI(4); }

/* refused with an error; answered with 0 or NULL */
#define NO(name, e) static void no_##name(Ctx *c) { host_errno_linux(e); RETL(-1); }
#define NOTHING(X_) X_(fork, 38) X_(execl, 38) X_(execv, 38) X_(waitpid, 10) X_(system, 38) X_(kill, 1) X_(ptrace, 1) X_(pipe, 38) X_(dup2, 38) \
    X_(symlink, 1) X_(link, 1) X_(mkfifo, 1) X_(mknod, 1) X_(ioctl, 25) X_(tcgetattr, 25) X_(tcsetattr, 25) X_(pathconf, 22) X_(sysinfo, 38) \
    X_(socket, 100) X_(socketpair, 100) X_(connect, 100) X_(bind, 100) X_(listen, 100) X_(accept, 100) X_(send, 100) X_(sendto, 100) X_(recv, 100) \
    X_(shutdown, 107) X_(getsockopt, 88) X_(setsockopt, 88) X_(getsockname, 88) X_(getpeername, 88)
NOTHING(NO)
#define ZERO(name) { #name, i_zero }
I(zero) { RET(0); }
#define ROW(name, e) { #name, no_##name },

const HostFn host_sys[] = {
    NOTHING(ROW)
    F(__errno), F(time), F(clock_gettime), F(gettimeofday), F(clock), F(nanosleep), F(usleep),
    F(gmtime_r), F(gmtime), { "localtime_r", i_gmtime_r }, { "localtime", i_gmtime }, F(timegm), { "mktime", i_timegm }, F(strftime), { "strftime_l", i_strftime }, F(ctime),
    F(getenv), F(setenv), F(unsetenv), F(setlocale), F(newlocale), { "uselocale", i_newlocale }, { "freelocale", i_nothing }, F(localeconv),
    F(__android_log_print), F(__android_log_write), F(syslog), { "openlog", i_nothing }, { "closelog", i_nothing }, F(android_set_abort_message),
    F(raise), F(exit), F(_exit), F(getpid), F(getppid), F(sysconf), F(getauxval), F(__system_property_get), { "__getauxval", i_getauxval }, { "__errno_location", i___errno }, F(getentropy), F(srand), F(rand), F(syscall), F(prctl), F(gethostname),
    F(select), F(poll), F(__FD_SET_chk), F(__FD_ISSET_chk), F(dlerror), F(gai_strerror), F(getaddrinfo), { "getnameinfo", i_getaddrinfo }, { "freeaddrinfo", i_nothing },
    ZERO(geteuid), ZERO(getpwnam), ZERO(getpwuid), ZERO(getpwuid_r), ZERO(getgrgid), ZERO(getgrnam), ZERO(gethostbyname), ZERO(if_nametoindex),
    ZERO(inet_pton), ZERO(inet_ntop), F(dlopen), F(dlsym), ZERO(dlclose), F(dl_iterate_phdr), ZERO(signal), ZERO(sigaction), ZERO(sigprocmask), ZERO(sigfillset), ZERO(sigdelset),
};
const unsigned host_sys_count = sizeof host_sys / sizeof *host_sys;
