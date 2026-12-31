/* Files and folders. The guest sees a file system of its own: its "/" is the folder guest_root. */
#include "host.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

char guest_root[256];
static char cwd[512] = "/";
#define FAIL(e) do { host_errno_linux(e); RETL(-1); return; } while (0)
#define DONE(r) do { int r_ = (r); if (r_ < 0) host_errno(errno); RETL(r_); } while (0)

/* The absolute guest path, without "." or ".."; ".." at the top stays at the top. */
static int absolute(char *out, uint32_t size, const char *p) {
    uint32_t n = 0;
    for (int part = *p == '/'; part < 2; part++) {
        const char *s = part ? p : cwd;
        while (*s) {
            while (*s == '/') s++;
            uint32_t m = (uint32_t)strcspn(s, "/");
            if (m == 2 && s[0] == '.' && s[1] == '.') { while (n && out[--n] != '/') { } }
            else if (m && !(m == 1 && *s == '.')) {
                if (n + m + 2 > size) return 0;
                out[n++] = '/';
                memcpy(out + n, s, m);
                n += m;
            }
            s += m;
        }
    }
    if (!n) out[n++] = '/';
    out[n] = 0;
    return 1;
}
/* What Android's kernel tells through files is written to real ones when the guest first asks. The mod finds
 * the game in memory with /proc/self/maps; with a wrong or no answer it calls addresses that are nobody's. */
static int made_up(FILE *f, const char *p) {                         /* f NULL: only whether there is such a file */
    const char *own = !strncmp(p, "/proc/", 6) ? strchr(p + 6, '/') : 0;   /* /proc/self or /proc/<number> */
    if (own && !strcmp(own, "/maps")) {
        for (uint32_t k = 0; f && k < guest_lib_count; k++) fprintf(f, "%x-%x r-xp 00000000 fd:00 %u /data/app/game/lib/arm64/%s\n",
            (unsigned)(guest_base + guest_libs[k].start), (unsigned)(guest_base + guest_libs[k].end), 4000 + (unsigned)k, guest_libs[k].name);
    } else if (own && !strcmp(own, "/status")) {
        if (f) fputs("Name:\tapp_process64\nState:\tR (running)\nTgid:\t1000\nPid:\t1000\nPPid:\t1\nUid:\t10001\t10001\t10001\t10001\nTracerPid:\t0\nThreads:\t8\nVmRSS:\t  300000 kB\n", f);
    } else if (!strcmp(p, "/proc/cpuinfo")) {
        for (int k = 0; f && k < 3; k++) fprintf(f, "processor\t: %d\nFeatures\t: fp asimd\nCPU implementer\t: 0x41\nCPU architecture: 8\nCPU variant\t: 0x0\nCPU part\t: 0xd03\nCPU revision\t: 0\n\n", k);
    } else if (!strcmp(p, "/proc/meminfo")) {
        if (f) fputs("MemTotal:        1048576 kB\nMemFree:          524288 kB\nMemAvailable:     524288 kB\n", f);
    } else if (!strncmp(p, "/sys/devices/system/cpu/", 24) && (!strcmp(p + 24, "present") || !strcmp(p + 24, "possible") || !strcmp(p + 24, "online"))) {
        if (f) fputs("0-2\n", f);
    } else if (!strcmp(p, "/dev/urandom") || !strcmp(p, "/dev/random")) {
        uint64_t z = guest_ticks();
        for (int k = 0; f && k < 512; k++) { z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull + 0x9e3779b97f4a7c15ull; z ^= z >> 27; fwrite(&z, 1, 8, f); }
    } else return !strcmp(p, "/dev/null");
    return 1;
}
static void make_up(char *out, uint32_t root) {
    static uint32_t done[16], count;
    const char *p = out + root;
    if ((strncmp(p, "/proc/", 6) && strncmp(p, "/sys/", 5) && strncmp(p, "/dev/", 5)) || !made_up(0, p)) return;
    uint32_t h = 5381;
    for (const char *q = p; *q; q++) h = h * 33 + (uint8_t)*q;
    host_lock();
    uint32_t k = 0;
    while (k < count && done[k] != h) k++;
    if (k == count) {                                                /* once in each run: another thread may be reading it */
        for (char *q = out + root + 1; (q = strchr(q, '/')); *q++ = '/') { *q = 0; mkdir(out, 0777); }
        FILE *f = fopen(out, "wb");
        if (f) { made_up(f, p); fclose(f); if (count < 16) done[count++] = h; }
        else host_sayf("could not write %s", out);
    }
    host_unlock();
}
int host_path(char *out, uint32_t size, const char *guest) {
    uint32_t n = (uint32_t)strlen(guest_root);
    if (n + 2 > size) return 0;
    memcpy(out, guest_root, n);
    if (!absolute(out + n, size - n, guest)) return 0;
    make_up(out, n);
    return 1;
}
static void not_there(const char *guest) {                           /* the first files not found: what is missing on the card */
    static uint32_t n;
    int e = errno;
    if (e == ENOENT && __atomic_fetch_add(&n, 1, __ATOMIC_RELAXED) < 60) host_sayf("no file %s", guest);
    errno = e;
}
#define PATH(name, arg) char name[768]; \
    if (!S(arg)[0]) FAIL(2); \
    if (!host_path(name, sizeof name, S(arg))) FAIL(36)
#define PATH0(name, arg) char name[768]; \
    if (!S(arg)[0] || !host_path(name, sizeof name, S(arg))) { host_errno_linux(S(arg)[0] ? 36 : 2); RET(0); return; }

/* ---- FILE: a guest block of the size Android's has, holding a number of ours */
#define FILES 128
#define FSIZE 152
static FILE *files[FILES];
static uint32_t blocks[FILES], standard;
static uint32_t std_files(void) {                                    /* __sF[3] */
    if (!standard && (standard = guest_alloc(3 * FSIZE))) {
        files[0] = stdin; files[1] = stdout; files[2] = stderr;
        for (uint32_t k = 0; k < 3; k++) stu32(blocks[k] = standard + k * FSIZE, k);
    }
    return standard;
}
static FILE *file(uint32_t a) {
    std_files();
    uint32_t k = a ? ldu32(a) : FILES;
    if (k >= FILES || blocks[k] != a || !files[k]) guest_stop("a FILE that is not open");
    return files[k];
}
static uint32_t file_add(FILE *f) {
    std_files();
    for (uint32_t k = 3; f && k < FILES; k++) if (!blocks[k]) {
        uint32_t a = guest_block(FSIZE, 16);
        if (!a) break;
        memset(PTR(void, a), 0, FSIZE);
        stu32(a, k);
        files[k] = f; blocks[k] = a;
        return a;
    }
    if (f) { fclose(f); errno = EMFILE; }
    return 0;
}
static uint32_t file_new(FILE *f) { host_lock(); uint32_t a = file_add(f); host_unlock(); return a; }
static void opened(Ctx *c, FILE *f) { uint32_t a = file_new(f); if (!a) host_errno(errno); RET(a); }
I(fopen) { PATH0(p, 0) FILE *f = fopen(p, S(1)); if (!f) not_there(S(0)); opened(c, f); }
I(fdopen) { opened(c, fdopen((int)X(0), S(1))); }
I(fclose) {
    FILE *f = file(X(0));
    uint32_t k = ldu32(X(0));
    host_lock();
    files[k] = 0;
    if (k > 2) { blocks[k] = 0; guest_unblock(X(0)); }
    host_unlock();
    int r = fclose(f);
    DONE(r);
}
static uint32_t items(Ctx *c, uint32_t *size) {
    uint64_t t = c->x[1] * c->x[2];
    if (c->x[1] >> 32 || c->x[2] >> 32 || t >> 32) guest_stop("fread or fwrite of more than 4 GiB");
    *size = X(1);
    return (uint32_t)t;
}
uint64_t host_read, host_read_time;                              /* bytes, nanoseconds and how many times: only for reports */
uint32_t host_reads;
static void took(uint64_t since, uint32_t n) { host_read_time += guest_ticks() - since; host_read += n; host_reads++; }
I(fread) { uint32_t z, n = items(c, &z); FILE *f = file(X(3)); uint64_t t = guest_ticks(); n = n ? (uint32_t)fread(P(0), 1, n, f) : 0; took(t, n); RET(n / z); if (ferror(f)) host_errno(errno); }
I(fwrite) { uint32_t z, n = items(c, &z); FILE *f = file(X(3)); RET(n ? fwrite(P(0), 1, n, f) / z : 0); if (ferror(f)) host_errno(errno); }
I(fseek) { DONE(fseek(file(X(0)), (long)(int64_t)c->x[1], (int)X(2))); }
I(ftell) { DONE((int)ftell(file(X(0)))); }
I(fsetpos) { DONE(fseek(file(X(0)), (long)ldu64(X(1)), SEEK_SET)); }
I(fflush) { if (X(0)) DONE(fflush(file(X(0)))); else DONE(fflush(0)); }
I(feof) { RETI(feof(file(X(0))) != 0); }
I(ferror) { RETI(ferror(file(X(0))) != 0); }
I(clearerr) { clearerr(file(X(0))); }
I(fileno) { RETI(fileno(file(X(0)))); }
I(fgetc) { RETI(fgetc(file(X(0)))); }
I(ungetc) { RETI(ungetc((int)X(0), file(X(1)))); }
I(fputc) { RETI(fputc((int)X(0), file(X(1)))); }
I(fputs) { RETI(fputs(S(0), file(X(1))) < 0 ? -1 : 1); }
I(puts) { RETI(puts(S(0)) < 0 ? -1 : 1); }
I(putchar) { RETI(putchar((int)X(0))); }
I(fgets) { RETP(fgets(S(0), (int)X(1), file(X(2)))); }
I(setvbuf) { (void)file(X(0)); RETI(0); }                            /* the host's own buffer does */
I(setbuf) { (void)file(X(0)); }
I(fwide) { RETI((int32_t)X(1) > 0 ? 1 : (int32_t)X(1) < 0 ? -1 : 0); }
static void out(Ctx *c, FILE *f, uint32_t fmt, Args a) {
    uint32_t n = 0;
    char *s = host_format(fmt, 0, &a, &n);
    RETI(s && fwrite(s, 1, n, f) == n ? (int)n : -1);
    free(s);
}
I(printf) { out(c, stdout, X(0), args_call(c, 1)); }
I(fprintf) { out(c, file(X(0)), X(1), args_call(c, 2)); }
I(vfprintf) { out(c, file(X(0)), X(1), args_list(X(2))); }
static int next_char(void *f) { return fgetc(f); }
static void last_char(void *f, int ch) { ungetc(ch, f); }
I(fscanf) { Args a = args_call(c, 2); Source s = { next_char, last_char, file(X(0)) }; RETI(host_scan(&s, X(1), 0, &a)); }
I(perror) { host_sayf("%s: errno %u", X(0) ? S(0) : "", (unsigned)ldu32((uint32_t)c->tls + ERRNO_AT)); }

/* ---- descriptors: the host's own numbers */
static int flags(uint32_t g) {
    int f = (g & 3) == 0 ? O_RDONLY : (g & 3) == 1 ? O_WRONLY : O_RDWR;
    return f | (g & 0100 ? O_CREAT : 0) | (g & 0200 ? O_EXCL : 0) | (g & 01000 ? O_TRUNC : 0) | (g & 02000 ? O_APPEND : 0);
}
I(open) {
    PATH(p, 0);
    struct stat st;
    if (X(1) & 040000 && stat(p, &st) == 0 && !S_ISDIR(st.st_mode)) FAIL(20);
    int d = open(p, flags(X(1)), X(1) & 0100 ? (int)(X(2) & 0777) : 0);
    if (d < 0) not_there(S(0));
    DONE(d);
}
I(close) { DONE(close((int)X(0))); }
static uint32_t count(uint64_t n) { return n > 0x7ffff000 ? 0x7ffff000 : (uint32_t)n; }
I(read) { uint64_t t = guest_ticks(); int n = (int)read((int)X(0), P(1), count(c->x[2])); took(t, n > 0 ? (uint32_t)n : 0); DONE(n); }
I(write) { DONE((int)write((int)X(0), P(1), count(c->x[2]))); }
I(lseek) { DONE((int)lseek((int)X(0), (off_t)(int64_t)c->x[1], (int)X(2))); }
I(fsync) { DONE(fsync((int)X(0))); }
I(ftruncate) { DONE(ftruncate((int)X(0), (off_t)c->x[1])); }
I(truncate) {
    PATH(p, 0);
    int d = open(p, O_WRONLY), r = d < 0 ? -1 : ftruncate(d, (off_t)c->x[1]);
    DONE(r);
    if (d >= 0) close(d);
}
I(fcntl) { if (X(1) > 4) FAIL(22); RETI(0); }                        /* flags of a descriptor: nothing to keep */
I(sendfile) {
    char b[4096];
    uint64_t left = c->x[3], n = 0;
    int from = (int)X(1), r = 0;
    if (X(2) && lseek(from, (off_t)ldu64(X(2)), SEEK_SET) < 0) { DONE(-1); return; }
    while (n < left && (r = (int)read(from, b, left - n < sizeof b ? (uint32_t)(left - n) : sizeof b)) > 0) {
        if (write((int)X(0), b, (uint32_t)r) != r) { r = -1; break; }
        n += (uint32_t)r;
    }
    if (X(2)) stu64(X(2), ldu64(X(2)) + n);
    if (r < 0 && !n) DONE(-1); else RET(n);
}

/* ---- names */
static void stat_out(uint32_t d, const struct stat *s) {
    memset(PTR(void, d), 0, 128);
    stu64(d, (uint64_t)s->st_dev); stu64(d + 8, (uint64_t)s->st_ino);
    stu32(d + 16, (uint32_t)s->st_mode); stu32(d + 20, (uint32_t)s->st_nlink);
    stu32(d + 24, (uint32_t)s->st_uid); stu32(d + 28, (uint32_t)s->st_gid);
    stu64(d + 48, (uint64_t)s->st_size); stu32(d + 56, 4096); stu64(d + 64, ((uint64_t)s->st_size + 511) / 512);
    stu64(d + 72, (uint64_t)s->st_atime); stu64(d + 88, (uint64_t)s->st_mtime); stu64(d + 104, (uint64_t)s->st_ctime);
}
I(stat) { PATH(p, 0); struct stat s; int r = stat(p, &s); if (!r) stat_out(X(1), &s); DONE(r); }
I(fstat) { struct stat s; int r = fstat((int)X(0), &s); if (!r) stat_out(X(1), &s); DONE(r); }
I(access) { PATH(p, 0); struct stat s; DONE(stat(p, &s)); }
I(mkdir) { PATH(p, 0); DONE(mkdir(p, 0777)); }
I(rmdir) { PATH(p, 0); DONE(rmdir(p)); }
I(unlink) { PATH(p, 0); DONE(unlink(p)); }
I(remove) { PATH(p, 0); struct stat s; DONE(!stat(p, &s) && S_ISDIR(s.st_mode) ? rmdir(p) : unlink(p)); }
I(rename) {
    PATH(a, 0); PATH(b, 1);
    int r = rename(a, b);
#ifdef __WIIU__
    struct stat s, t;                                                /* the console refuses to replace a file; Android does it */
    if (r && strcmp(a, b) && !stat(a, &s) && !stat(b, &t) && !S_ISDIR(s.st_mode) && !S_ISDIR(t.st_mode) && !unlink(b)) r = rename(a, b);
#endif
    DONE(r);
}
I(chdir) {
    PATH(p, 0); struct stat s;
    char t[sizeof cwd];
    if (stat(p, &s)) { DONE(-1); return; }
    if (!S_ISDIR(s.st_mode)) FAIL(20);
    if (!absolute(t, sizeof t, S(0))) FAIL(36);
    strcpy(cwd, t);
    RETI(0);
}
I(getcwd) {
    uint32_t n = (uint32_t)strlen(cwd) + 1, d = X(0);
    if (d && c->x[1] < n) { host_errno_linux(34); RET(0); return; }
    if (!d) d = guest_block(n, 16);
    if (d) memcpy(PTR(void, d), cwd, n);
    RET(d);
}
I(realpath) {
    PATH0(p, 0) struct stat s;
    char t[768];
    uint32_t d = X(1);
    if (stat(p, &s)) { host_errno(errno); RET(0); return; }
    if (!absolute(t, sizeof t, S(0))) { host_errno_linux(36); RET(0); return; }
    if (!d) d = guest_block(4096, 16);
    if (d) strcpy(PTR(char, d), t);
    RET(d);
}
I(readlink) { PATH(p, 0); struct stat s; if (stat(p, &s)) { DONE(-1); return; } FAIL(22); }   /* there are no links */
I(accept_mode) { PATH(p, 0); struct stat s; DONE(stat(p, &s)); }     /* modes, owners and dates: checked for the name, not kept */
I(zero) { RETI(0); }
I(basename) {
    static uint32_t s;
    if (!s) s = guest_alloc(256);
    const char *p = X(0) && *S(0) ? S(0) : ".";
    uint32_t n = (uint32_t)strlen(p);
    while (n > 1 && p[n - 1] == '/') n--;
    uint32_t k = n;
    while (k && p[k - 1] != '/') k--;
    if (k == n) k = n - 1;
    n = n - k > 255 ? 255 : n - k;
    memmove(PTR(char, s), p + k, n); PTR(char, s)[n] = 0;
    RET(s);
}
I(dirname) {
    static uint32_t s;
    if (!s) s = guest_alloc(1024);
    const char *p = X(0) ? S(0) : "";
    uint32_t n = (uint32_t)strlen(p);
    while (n > 1 && p[n - 1] == '/') n--;
    while (n && p[n - 1] != '/') n--;
    while (n > 1 && p[n - 1] == '/') n--;
    if (!n) { p = "."; n = 1; }
    if (n > 1023) n = 1023;
    memmove(PTR(char, s), p, n); PTR(char, s)[n] = 0;
    RET(s);
}

/* ---- folders */
typedef struct { DIR *d; uint32_t entry; } Dir;
I(opendir) {
    PATH0(p, 0) DIR *d = opendir(p);
    Dir *g = d ? malloc(sizeof *g) : 0;
    if (!g) { host_errno(d ? ENOMEM : errno); if (d) closedir(d); RET(0); return; }
    g->d = d; g->entry = guest_alloc(280);
    RETP(g);
}
I(readdir) {
    Dir *g = P(0);
    struct dirent *e = readdir(g->d);
    if (!e) { RET(0); return; }
    memset(PTR(void, g->entry), 0, 280);
    stu64(g->entry, 1); stu16(g->entry + 16, 280);
    int type = 0;
#ifdef DT_DIR
    type = e->d_type == DT_DIR ? 4 : e->d_type == DT_REG ? 8 : 0;
#endif
    stu8(g->entry + 18, (uint8_t)type);
    snprintf(PTR(char, g->entry + 19), 256, "%s", e->d_name);
    RET(g->entry);
}
I(closedir) { Dir *g = P(0); DONE(closedir(g->d)); free(g); }        /* the entry block stays: guest_alloc never frees */
static int space(Ctx *c, struct statvfs *v) { char p[768]; return host_path(p, sizeof p, S(0)) ? statvfs(p, v) : (errno = ENAMETOOLONG, -1); }
I(statfs) {
    struct statvfs v; int r = space(c, &v); uint32_t d = X(1);
    if (!r) {
        memset(PTR(void, d), 0, 120);
        stu64(d, 0x4d44); stu64(d + 8, v.f_bsize); stu64(d + 16, v.f_blocks); stu64(d + 24, v.f_bfree); stu64(d + 32, v.f_bavail);
        stu64(d + 40, v.f_files); stu64(d + 48, v.f_ffree); stu64(d + 64, 255); stu64(d + 72, v.f_frsize);
    }
    DONE(r);
}
I(statvfs) {
    struct statvfs v; int r = space(c, &v); uint32_t d = X(1);
    if (!r) {
        memset(PTR(void, d), 0, 112);
        stu64(d, v.f_bsize); stu64(d + 8, v.f_frsize); stu64(d + 16, v.f_blocks); stu64(d + 24, v.f_bfree); stu64(d + 32, v.f_bavail);
        stu64(d + 40, v.f_files); stu64(d + 48, v.f_ffree); stu64(d + 56, v.f_ffree); stu64(d + 80, 255);
    }
    DONE(r);
}

/* ---- mmap: memory of our own, filled from the file. Writes to a shared mapping would be lost, so it is refused. */
#define MAPS 512
static struct { uint32_t at, size, left; } maps[MAPS];
static void map(Ctx *c) {
    uint32_t prot = X(2), fl = X(3), k = 0;
    int fd = (int)X(4);
    if (!c->x[1] || c->x[1] > 0x7ffff000) FAIL(c->x[1] ? 12 : 22);
    uint32_t n = (X(1) + 4095) & ~4095u;
    if (fl & 0x10) {                                                 /* MAP_FIXED: only over a mapping of ours */
        for (k = 0; k < MAPS && !(maps[k].size && X(0) >= maps[k].at && X(0) - maps[k].at + n <= maps[k].size); k++) { }
        if (k == MAPS || !(fl & 0x20)) FAIL(12);
        if (prot & 3) memset(P(0), 0, n);
        return;
    }
    if (!(fl & 0x20) && (fl & 1) && (prot & 2)) FAIL(19);
    while (k < MAPS && maps[k].size) k++;
    uint32_t a = k < MAPS ? guest_block(n, 4096) : 0;
    if (!a) FAIL(12);
    memset(PTR(void, a), 0, n);
    if (!(fl & 0x20)) {
        off_t was = lseek(fd, 0, SEEK_CUR);
        int r = lseek(fd, (off_t)c->x[5], SEEK_SET) < 0 ? -1 : 0, e;
        for (uint32_t got = 0; !r && got < X(1); got += (uint32_t)r, r = 0) if ((r = (int)read(fd, PTR(char, a + got), X(1) - got)) <= 0) break;
        e = errno;
        lseek(fd, was, SEEK_SET);
        if (r < 0) { guest_unblock(a); errno = e; DONE(-1); return; }
    }
    maps[k].at = a; maps[k].size = maps[k].left = n;
    RET(a);
}
I(mmap) { host_lock(); map(c); host_unlock(); }
I(munmap) {                                                          /* given back when every page of it has been */
    uint32_t n = (X(1) + 4095) & ~4095u;
    host_lock();
    for (uint32_t k = 0; k < MAPS; k++) if (maps[k].size && X(0) >= maps[k].at && X(0) - maps[k].at < maps[k].size) {
        maps[k].left = maps[k].left > n ? maps[k].left - n : 0;
        if (!maps[k].left) { guest_unblock(maps[k].at); maps[k].size = 0; }
        break;
    }
    host_unlock();
    RETI(0);
}
uint32_t host_data(const char *name) {
    static uint32_t zone;
    if (!strcmp(name, "__sF")) return std_files();
    static uint32_t std[3];
    const char *const names[] = { "stdin", "stdout", "stderr" };
    for (uint32_t k = 0; k < 3; k++) if (!strcmp(name, names[k])) {
        if (!std[k] && (std[k] = guest_alloc(16))) stu64(std[k], std_files() + k * FSIZE);
        return std[k];
    }
    if (!strncmp(name, "SL_IID_", 7)) {                          /* names of interfaces: only being different matters */
        static struct { char name[32]; uint32_t at; } ids[16];
        uint32_t k = 0;
        while (k < 15 && ids[k].at && strcmp(ids[k].name, name)) k++;
        if (!ids[k].at && (ids[k].at = guest_alloc(32))) { snprintf(ids[k].name, sizeof ids[k].name, "%s", name); stu64(ids[k].at, ids[k].at + 16); stu32(ids[k].at + 16, k + 1); }
        return ids[k].at;
    }
    if (!strcmp(name, "timezone")) return zone ? zone : (zone = guest_alloc(16));
    return 0;
}

const HostFn host_file[] = {
    /* the names ending in 64, and stdin, stdout and stderr below, are Linux's; Android's libraries do without */
    { "fopen64", i_fopen }, { "open64", i_open }, { "mmap64", i_mmap },
    F(fopen), F(fdopen), F(fclose), F(fread), F(fwrite), F(fseek), { "fseeko", i_fseek }, F(ftell), { "ftello", i_ftell }, F(fsetpos), F(fflush),
    F(feof), F(ferror), F(clearerr), F(fileno), F(fgetc), { "getc", i_fgetc }, F(ungetc), F(fputc), F(fputs), F(puts), F(putchar), F(fgets),
    F(setvbuf), F(setbuf), F(fwide), F(printf), F(fprintf), F(vfprintf), F(fscanf), F(perror),
    F(open), { "__open_2", i_open }, F(close), F(read), { "__read_chk", i_read }, F(write), F(lseek), F(fsync), F(ftruncate), F(truncate), F(fcntl), F(sendfile),
    F(stat), { "lstat", i_stat }, F(fstat), F(access), F(mkdir), F(rmdir), F(unlink), F(remove), F(rename), F(chdir), F(getcwd), F(realpath), F(readlink),
    { "chmod", i_accept_mode }, { "lchown", i_accept_mode }, { "utime", i_accept_mode }, { "fchmod", i_zero }, { "fchmodat", i_zero }, { "utimensat", i_zero },
    F(basename), F(dirname), F(opendir), F(readdir), F(closedir), F(statfs), F(statvfs), F(mmap), F(munmap),
    { "mprotect", i_zero }, { "madvise", i_zero }, { "mlock", i_zero },
};
const unsigned host_file_count = sizeof host_file / sizeof *host_file;
/* variables: DATA(__sF) DATA(timezone) */
