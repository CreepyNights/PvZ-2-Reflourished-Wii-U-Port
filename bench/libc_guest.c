/* ARM64 code that leans on the C library and writes down every answer. libctest.py runs it with a real
 * ARM64 libc and, recompiled, with runtime/. No headers: both sides must call the same plain names. */
typedef unsigned long size_t; typedef __builtin_va_list va_list; typedef __WCHAR_TYPE__ wchar_t;
typedef struct FILE FILE; typedef unsigned char u8; typedef unsigned int u32;
#define E extern
E int snprintf(char *, size_t, const char *, ...), sprintf(char *, const char *, ...), vsnprintf(char *, size_t, const char *, va_list), sscanf(const char *, const char *, ...);
E int vasprintf(char **, const char *, va_list), swprintf(wchar_t *, size_t, const wchar_t *, ...), swscanf(const wchar_t *, const wchar_t *, ...), vsscanf(const char *, const char *, va_list);
E size_t strlen(const char *), strspn(const char *, const char *), strcspn(const char *, const char *), wcslen(const wchar_t *), wcsspn(const wchar_t *, const wchar_t *);
E void *malloc(size_t), *calloc(size_t, size_t), *realloc(void *, size_t), free(void *), *memcpy(void *, const void *, size_t), *memset(void *, int, size_t), *memrchr(const void *, int, size_t);
E int memcmp(const void *, const void *, size_t), strcmp(const char *, const char *), strcasecmp(const char *, const char *), strncasecmp(const char *, const char *, size_t);
E char *strtok_r(char *, const char *, char **), *strsep(char **, const char *), *strpbrk(const char *, const char *), *strdup(const char *), *strncat(char *, const char *, size_t);
E long strtol(const char *, char **, int), wcstol(const wchar_t *, wchar_t **, int), atol(const char *); E unsigned long strtoul(const char *, char **, int); E int atoi(const char *);
E double strtod(const char *, char **), atof(const char *), wcstod(const wchar_t *, wchar_t **), modf(double, double *); E float strtof(const char *, char **); E long double strtold(const char *, char **);
E int isalpha(int), isspace(int), ispunct(int), isxdigit(int), iscntrl(int), isprint(int), toupper(int), tolower(int), iswalnum(u32), *__errno_location(void), *__errno(void);
E int wcscmp(const wchar_t *, const wchar_t *), wmemcmp(const wchar_t *, const wchar_t *, size_t); E wchar_t *wcschr(const wchar_t *, wchar_t), *wcscpy(wchar_t *, const wchar_t *), *wcsncpy(wchar_t *, const wchar_t *, size_t), *wmemset(wchar_t *, wchar_t, size_t);
E size_t mbrtowc(wchar_t *, const char *, size_t, void *), wcrtomb(char *, wchar_t, void *), mbsrtowcs(wchar_t *, const char **, size_t, void *), wcsnrtombs(char *, const wchar_t **, size_t, size_t, void *);
E FILE *fopen(const char *, const char *), *fdopen(int, const char *); E int fclose(FILE *), fseek(FILE *, long, int), fgetc(FILE *), ungetc(int, FILE *), fputs(const char *, FILE *), feof(FILE *), ferror(FILE *), fprintf(FILE *, const char *, ...), fscanf(FILE *, const char *, ...), fileno(FILE *), fflush(FILE *);
E long ftell(FILE *); E size_t fread(void *, size_t, size_t, FILE *), fwrite(const void *, size_t, size_t, FILE *); E char *fgets(char *, int, FILE *);
E int open(const char *, int, ...), close(int), stat(const char *, void *), fstat(int, void *), mkdir(const char *, u32), rmdir(const char *), unlink(const char *), remove(const char *), rename(const char *, const char *), access(const char *, int), chdir(const char *), munmap(void *, size_t), ftruncate(int, long);
E long read(int, void *, size_t), write(int, const void *, size_t), lseek(int, long, int); E void *mmap(void *, size_t, int, int, int, long), *opendir(const char *), *readdir(void *); E int closedir(void *);
E char *getenv(const char *), *setlocale(int, const char *), *basename(char *), *dirname(char *); E int setenv(const char *, const char *, int), unsetenv(const char *);
struct tm { int v[9]; long off; const char *zone; }; E struct tm *gmtime_r(const long *, struct tm *); E long timegm(struct tm *); E size_t strftime(char *, size_t, const char *, const struct tm *);
E unsigned long crc32(unsigned long, const void *, u32), adler32(unsigned long, const void *, u32);
typedef struct { const u8 *in; u32 nin; unsigned long tin; u8 *out; u32 nout; unsigned long tout; const char *msg; void *st, *za, *zf, *op; int type; unsigned long adler, res; } Z;
E int inflateInit2_(Z *, int, const char *, int), inflateInit_(Z *, const char *, int), inflate(Z *, int), inflateEnd(Z *), inflateReset(Z *), deflateInit2_(Z *, int, int, int, int, int, const char *, int), deflate(Z *, int), deflateEnd(Z *);
E void *gzopen(const char *, const char *); E int gzread(void *, void *, u32), gzclose(void *);

#ifdef ORACLE
#define ERR (*__errno_location())
#define basename __xpg_basename
E char *__xpg_basename(char *);
#else
#define ERR (*__errno())
#endif
static char *o; static const char *root;
static void put(const char *s) { while (*s) *o++ = *s++; *o = 0; }
static void fmt(const char *f, ...) { va_list a; __builtin_va_start(a, f); char *q; put(vasprintf(&q, f, a) < 0 ? "?" : q); __builtin_va_end(a); put("|\n"); free(q); }
static int scanlist(const char *s, const char *f, ...) { va_list a; __builtin_va_start(a, f); int r = vsscanf(s, f, a); __builtin_va_end(a); return r; }
static u32 rnd(u32 *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }

static void printing(void) {
    static const char *const ints[] = { "%d", "%5d", "%-7dx", "%+d", "% d", "%05d", "%.4d", "%8.3d", "%u", "%x", "%#X", "%o", "%#o", "%hhd", "%hd", "%hhu", "%i", "%.0d", "%+08d" };
    static const long nums[] = { 0, 1, -1, 42, -300, 70000, 2147483647, -2147483648l };
    for (int i = 0; i < 19; i++) for (int k = 0; k < 8; k++) fmt(ints[i], (int)nums[k]);
    fmt("%ld %lld %lx %zu %jd %td", -1234567890123l, 9223372036854775807ll, 0xfedcba9876543210ul, 99ul, -5l, 7l);
    fmt("%p %20p %-20p", (void *)0x12345678, (void *)0xabcd, (void *)0xff);
    static const char *const reals[] = { "%f", "%.0f", "%10.3f", "%-12.1fx", "%+e", "%.3E", "%g", "%.10g", "%#g", "%G", "%a", "%010.2f", "%.15g", "%.40f", "% .3f" };
    static const double d[] = { 0.0, -0.0, 1.0, -1.5, 0.1, 1e100, 1.7976931348623157e308, 5e-324, 123456789.125, 2.5, 1.0 / 3, 1e-5, __builtin_inf(), -__builtin_inf(), __builtin_nan("") };
    for (int i = 0; i < 15; i++) for (int k = 0; k < 15; k++) if (i != 10 || k != 7) fmt(reals[i], d[k]);   /* %a of a denormal: two right answers */
    fmt("%s|%10s|%-10s|%.2s|%10.3s|%c%c|%%|%5c|%-5c", "hola", "a", "b", "xyz", "abcdef", 'O', 'K', 'r', 'l');
    fmt("%*d|%-*d|%.*f|%*s|%.*s", 6, 42, 6, 42, 3, 3.14159, -8, "neg", 2, "cut");
    fmt("%ls|%8.3ls|%lc", L"ancho ñ€😀", L"añb", (u32)0x20ac);
    fmt("%Lf %.3Le %Lg", 1.25L, -123456.789L, 0.5L);
    fmt("%d %d %d %d %d %d %d %d %d %f %f %f %f %f %f %f %f %f %f %Lf %d", 1, 2, 3, 4, 5, 6, 7, 8, 9, 1., 2., 3., 4., 5., 6., 7., 8., 9., 10., 11.L, 12);   /* onto the stack */
    char b[16]; int n = snprintf(b, 8, "%s", "too long for it"); fmt("%d %s", n, b);
    n = snprintf(0, 0, "%d", 12345); fmt("%d", n); n = sprintf(b, "%03d-%s", 7, "z"); fmt("%d %s", n, b);
    wchar_t w[32]; n = swprintf(w, 32, L"%d %ls ñ %.2f %s", 5, L"wide", 1.5, "narrow"); fmt("%d %ls", n, w); n = swprintf(w, 4, L"%d", 123456); fmt("%d", n);
    u32 s = 7;
    for (int i = 0; i < 300; i++) { union { unsigned long u; double d; } v = { (unsigned long)rnd(&s) << 32 | rnd(&s) }; if (v.d == v.d) fmt("%.17g %e %Lg", v.d, v.d, (long double)v.d); }
}
static void scanning(void) {
    int a = -9, b = -9, n; long l = 0; short h = 0; signed char hh = 0; float f = 0; double d = 0; long double ld = 0; char s[32] = "", t[32] = ""; u32 x = 0; wchar_t w[16];
#define SHOW(call) do { a = b = -9; s[0] = t[0] = 0; n = 0; int r = call; fmt("%d: %d %d %s %s %d", r, a, b, s, t, n); } while (0)
    SHOW(sscanf("12 34", "%d%d", &a, &b)); SHOW(sscanf("12,x34", "%d,x%d%n", &a, &b, &n)); SHOW(sscanf("", "%d", &a)); SHOW(sscanf("   ", "%s", s)); SHOW(sscanf("abc", "%d", &a));
    SHOW(sscanf("0x1F 077 0b", "%i %i", &a, &b)); SHOW(sscanf("hello world", "%s %s", s, t)); SHOW(sscanf("key=value;", "%[^=]=%[a-z]", s, t)); SHOW(sscanf("12345", "%2d%3d", &a, &b));
    SHOW(sscanf("[x] y", "[%c] %c", s, t)); SHOW(sscanf("10%", "%d%%%n", &a, &n)); SHOW(sscanf("1 2 3", "%*d %d %d", &a, &b)); SHOW(sscanf("abcdef", "%3s%3s", s, t)); SHOW(sscanf("-7+8", "%d%d", &a, &b));
    SHOW(sscanf("ff", "%x", &x)); SHOW(sscanf("]a", "%[]a]", s)); SHOW(sscanf("5 ", "%d %d", &a, &b));
    n = sscanf("1.5 -2e3 3.25 70000 300 -5000000000", "%f %lf %Lf %hd %hhd %ld", &f, &d, &ld, &h, &hh, &l); fmt("%d %g %g %Lg %d %d %ld", n, f, d, ld, h, hh, l);
    n = sscanf("inf nan 0x1.8p3 .5e-1", "%f %lf %Lf", &f, &d, &ld); fmt("%d %g %g %Lg", n, f, d, ld);
    n = scanlist("8 nine", "%d %31s", &a, s); fmt("%d %d %s", n, a, s);
    n = swscanf(L"44 texto", L"%d %ls", &a, w); fmt("%d %d %ls", n, a, w);
    static const char *const v[] = { "0", "-1", "  42abc", "0x1f", "077", "zz", "", "9223372036854775808", "-9223372036854775809", "18446744073709551616", "+5", "- 5", "2147483648" };
    for (int i = 0; i < 13; i++) for (int base = 0; base <= 36; base += 10 - (base == 10) * 4 + (base == 16) * 10 + (base == 36)) {
        char *e; ERR = 0; long q = strtol(v[i], &e, base); int e1 = ERR; ERR = 0; unsigned long u = strtoul(v[i], 0, base); fmt("%s/%d %ld %d %d %lu %d", v[i], base, q, (int)(e - v[i]), e1, u, ERR); }
    static const char *const r[] = { "1", "-0", "3.14159265358979323846", "1e400", "1e-400", "-1.5e3x", "0x1.921fb54442d18p1", "inf", "INFINITY!", "nan", ".5", "5.", ".", "1e", "2.2250738585072011e-308", "abc" };
    for (int i = 0; i < 16; i++) { char *e; double q = strtod(r[i], &e); fmt("%s %.17g %d %.9g %.17Lg", r[i], q, (int)(e - r[i]), (double)strtof(r[i], 0), (long double)q); }
    wchar_t *we; const wchar_t *ws = L" -77ñ"; l = wcstol(ws, &we, 10); fmt("%ld %d", l, (int)(we - ws)); d = wcstod(L"2.5e1z", &we); fmt("%g %lc", d, (u32)*we);
    fmt("%d %ld %g", atoi("-12x"), atol("123456789012"), atof("1.25e2"));
    double ip, fp = modf(-3.75, &ip); fmt("%g %g", ip, fp);
}
static void strings(void) {
    for (int k = -1; k < 256; k++) { char q[12]; int m = !!isalpha(k) | !!isspace(k) << 1 | !!ispunct(k) << 2 | !!isxdigit(k) << 3 | !!iscntrl(k) << 4 | !!isprint(k) << 5; snprintf(q, 12, "%02x%02x%02x ", m, k < 128 ? toupper(k) & 255 : 0, k < 128 ? tolower(k) & 255 : 0); put(q); }
    put("\n"); char b[64] = "a,b;;c", *sv, *p = b; for (char *t = strtok_r(b, ",;", &sv); t; t = strtok_r(0, ",;", &sv)) fmt("%s", t);
    memcpy(b, "x::y", 5); while ((sv = strsep(&p, ":"))) fmt("<%s>", sv);
    fmt("%d %d %d", strcasecmp("HoLa", "hola"), strncasecmp("ABCx", "abcy", 3), strcasecmp("a", "B") < 0); fmt("%zu %zu %s", strspn("aabbc", "ab"), strcspn("hello", "lo"), strpbrk("hello", "ol"));
    char *c = strdup("copia"); c = realloc(c, 100); strncat(c, "XYZ", 2); fmt("%s %d", c, (int)((char *)memrchr(c, 'c', 7) - c)); free(c);
    wchar_t w[32]; wcscpy(w, L"aeiou"); fmt("%zu %d %d %ls %zu", wcslen(w), wcscmp(w, L"aeiov") < 0, wmemcmp(w, L"aexx", 2), wcschr(w, L'i'), wcsspn(w, L"iea")); wcsncpy(w, L"zz", 5); fmt("%ls %d", w, w[4]);
    char m[32]; const char *mb = "añ€😀z"; const wchar_t *wp = w; size_t n = mbsrtowcs(w, &mb, 32, 0); fmt("%zu %d", n, mb == 0); n = wcsnrtombs(m, &wp, 4, 32, 0); m[n] = 0; fmt("%zu %s %d", n, m, (int)(wp - w));
    static const char *const bad[] = { "\xff", "\xc3", "\xed\xa0\x80", "\xc0\x80", "\xe2\x82\xac", "" };
    for (int i = 0; i < 6; i++) { long st[2] = { 0, 0 }; w[0] = 0; n = mbrtowc(w, bad[i], strlen(bad[i]) + !bad[i][0], st); fmt("%ld %x", (long)n, w[0]); }
    long st[2] = { 0, 0 }; n = wcrtomb(m, 0x1f600, st); fmt("%zu", n);
}
static char path[600]; static const char *at(const char *p) { static char q[2][600]; static int k; k = !k; snprintf(q[k], 600, "%s%s", root, p); return q[k]; }
static void filing(void) {
    fmt("%d", mkdir(at("/d"), 0755)); int r = mkdir(at("/d"), 0755); fmt("%d %d", r, ERR); FILE *f = fopen(at("/d/nada"), "r"); fmt("%d %d", !f, ERR);
    f = fopen(at("/d/a.txt"), "wb"); fmt("%d", fprintf(f, "linea %d\n%s\n%f %x\n", 1, "dos", 2.5, 255)); fmt("%zu %d", fwrite("binario\0\1\2", 1, 10, f), fputs("fin", f) >= 0); fmt("%ld %d", ftell(f), fclose(f));
    f = fopen(at("/d/a.txt"), "rb"); char b[128]; fmt("%s", fgets(b, 128, f)); int c = fgetc(f); fmt("%c %d", c, ungetc(c, f)); fmt("%s", fgets(b, 3, f)); fgets(b, 128, f);
    double d; u32 x; r = fscanf(f, "%lf %x", &d, &x); fmt("%d %g %u", r, d, x); fmt("%d %ld", fseek(f, -3, 2), ftell(f)); size_t n = fread(b, 1, 100, f); b[n] = 0; fmt("%zu %s %d %d", n, b, !!feof(f), !!ferror(f)); fmt("%zu %d", fread(b, 4, 3, f), fseek(f, 0, 0)); n = fread(b, 7, 9, f); fmt("%zu %d", n, fgetc(f)); fclose(f);
    int fd = open(at("/d/b.bin"), 0102 | 01000, 0644); fmt("%d", fd > 2); u8 big[5000]; for (int i = 0; i < 5000; i++) big[i] = (u8)(i * 7); fmt("%ld %ld", write(fd, big, 5000), lseek(fd, 4000, 0)); u8 in[2000]; fmt("%ld %d", read(fd, in, 2000), memcmp(in, big + 4000, 1000));
    union { long l[20]; int i[40]; } st; fmt("%d %ld %o %d", fstat(fd, &st), st.l[6], st.i[4] & 0170000, st.l[11] > 1000000); u8 *m = mmap(0, 5000, 1, 2, fd, 0); fmt("%d %ld", memcmp(m, big, 5000), lseek(fd, 0, 1)); fmt("%d %d", m[5000], munmap(m, 5000));
    m = mmap(0, 65536, 3, 0x22, -1, 0); u32 sum = 0; for (int i = 0; i < 65536; i++) sum += m[i]; m[65535] = 9; fmt("%u %d %d %d", sum, (int)((unsigned long)m & 4095), munmap(m, 4096), munmap(m + 4096, 61440)); fmt("%d", ftruncate(fd, 10)); close(fd); r = close(fd); fmt("%d %d", r, ERR);
    fmt("%d %ld", stat(at("/d/b.bin"), &st), st.l[6]); fmt("%d %o", stat(at("/d"), &st), st.i[4] & 0170000); r = stat(at("/d/no"), &st); fmt("%d %d", r, ERR); r = open(at("/d/b.bin"), 0302, 0644); fmt("%d %d", r, ERR); r = open(at("/d/a.txt"), 040000); fmt("%d %d", r, ERR);
    fmt("%d %d", rename(at("/d/a.txt"), at("/d/b.bin")), access(at("/d/a.txt"), 0)); stat(at("/d/b.bin"), &st); fmt("%ld", st.l[6]); r = rmdir(at("/d")); fmt("%d %d", r, ERR);
    f = fopen(at("/d/c"), "ab"); fputs("uno", f); fclose(f); f = fopen(at("/d/c"), "ab"); fputs("dos", f); fclose(f); f = fopen(at("/d/c"), "r+b"); fseek(f, 1, 0); fputs("NN", f); fflush(f); fseek(f, 0, 0); fmt("%s", fgets(b, 99, f)); fclose(f);
    void *dir = opendir(at("/d")); int seen = 0, all = 0; for (char *e; (e = readdir(dir));) { all += e[19] != '.'; seen += strcmp(e + 19, "c") == 0 || strcmp(e + 19, "b.bin") == 0; } fmt("%d %d %d", seen, all, closedir(dir)); dir = opendir(at("/zz")); fmt("%d %d", !dir, ERR);
    fmt("%d %d %d", chdir(at("/d")), access("c", 0), access("../d/./c", 0)); chdir(at("/"));
    static const char *const names[] = { "/usr/lib", "/usr/", "usr", "/", ".", "", "a//b//" }; for (int i = 0; i < 7; i++) { char p[20], q[20]; snprintf(p, 20, "%s", names[i]); snprintf(q, 20, "%s", names[i]); fmt("%s %s", dirname(p), basename(q)); }
    fmt("%d %d %d", remove(at("/d/c")), unlink(at("/d/b.bin")), remove(at("/d")));
}
static void timing(void) {
    static const long t[] = { 0, -1, 86399, 951782400, 1709164800, 1893456000, 4102444799, -2208988800, 253402300799, 1000000000 };
    char b[128]; for (int i = 0; i < 10; i++) { struct tm m; gmtime_r(&t[i], &m); strftime(b, 128, "%Y-%m-%d %H:%M:%S %a %B %j %y %p %%", &m); fmt("%s %d %d %ld", b, m.v[6], m.v[7], timegm(&m)); }
    struct tm m = { { 75, 61, 25, 32, 13, 99, 0, 0, 0 }, 0, 0 }; long r = timegm(&m); fmt("%ld %d %d %d %d", r, m.v[5], m.v[4], m.v[3], m.v[6]);
    fmt("%d %s %d %s", setenv("PVZ", "uno", 1), getenv("PVZ"), setenv("PVZ", "dos", 0), getenv("PVZ")); unsetenv("PVZ"); fmt("%d", getenv("PVZ") == 0);
}
static void zipping(void) {
    u32 s = 5, n = 60000; u8 *a = malloc(n), *z = malloc(n * 2), *b = malloc(n); for (u32 i = 0; i < n; i++) a[i] = i % 11 ? (u8)(rnd(&s) % 7 + 'a') : ' ';
    fmt("%lx %lx %lx", crc32(0, a, n), adler32(1, a, n), crc32(0, 0, 0)); static const int bits[] = { 15, -15, 31 };
    for (int k = 0; k < 3; k++) { Z q; memset(&q, 0, sizeof q); int r = deflateInit2_(&q, 1 + k * 4, 8, bits[k], 8, 0, "1.2.11", 112); q.in = a; q.nin = n; q.out = z; q.nout = n * 2; r = r * 100 + deflate(&q, 4); u32 len = (u32)q.tout; fmt("%d %u %lx %d", r, len, crc32(0, z, len), deflateEnd(&q));
        memset(&q, 0, sizeof q); r = inflateInit2_(&q, k == 2 ? 47 : bits[k], "1.2.11", 112); u32 steps = 0; q.in = z; q.out = b; while (r == 0) { if (!q.nin) q.nin = len - q.tin > 1000 ? 1000 : len - (u32)q.tin; if (!q.nout) q.nout = n - q.tout > 777 ? 777 : n - (u32)q.tout; r = inflate(&q, 0); steps++; } fmt("%d %u %lu %lu %d %d", r, steps, q.tin, q.tout, memcmp(a, b, n), inflateEnd(&q));
        if (k == 2) { FILE *f = fopen(at("/z.gz"), "wb"); fwrite(z, 1, len, f); fclose(f); void *g = gzopen(at("/z.gz"), "rb"); memset(b, 0, n); fmt("%d %d %d", gzread(g, b, n), memcmp(a, b, n), gzclose(g)); unlink(at("/z.gz")); } }
    Z q; memset(&q, 0, sizeof q); inflateInit_(&q, "1.2.11", 112); q.in = a; q.nin = 100; q.out = b; q.nout = 100; int r = inflate(&q, 0); fmt("%d %s", r, q.msg); fmt("%d %d", inflateReset(&q), inflateEnd(&q)); free(a); free(z); free(b);
}
E int _setjmp(long *) __attribute__((returns_twice)); E void longjmp(long *, int) __attribute__((noreturn));
static long jumps[3][40]; static volatile int hops;
static __attribute__((noinline)) double fall(int n, long *to, double x) { double y = x * 1.5 + n; if (!n) longjmp(to, hops); y += fall(n - 1, to, y); return y * x; }
static __attribute__((noinline)) void leap(int seed) {               /* locals that live in saved registers, whole and floating */
    long a = seed * 3l, b = a ^ 0x123456789al, c = a + b, d = b * 7, e = c - d, g = e ^ a, h = g + 11; double p = seed * .5, q = p + 1.25, r = q * p, s = r - q; float t = (float)s * 3, u = t + 1; volatile int round = 0; char room[40]; snprintf(room, 40, "room %d", seed);
    int k = _setjmp(jumps[0]); round = round + 1; fmt("%d %d %lx %lx %lx %lx %lx %lx %lx %g %g %g %g %g %g %s", k, round, a, b, c, d, e, g, h, p, q, r, s, t, u, room);
    if (round < 4) { hops = round - 1; fall(round * 9, jumps[0], p); }
    for (int i = 0; i < 3; i++) { int m = _setjmp(jumps[1 + i % 2]); if (!m) { hops = i + 5; fall(i, jumps[1 + i % 2], q); } else fmt("%d %d %lx %g", i, m, a + e, r + u); }
}
static void jumping(void) { leap(5); leap(-77); for (int i = 0; i < 2000; i++) if (!_setjmp(jumps[2])) { hops = 1; fall(3, jumps[2], 1); } put("jumped|\n"); }
__attribute__((visibility("default"))) const char *libc_test(const char *where) {
    char *all = o = malloc(4 << 20); root = where; setlocale(6, "C.UTF-8");
    put("== printf\n"); printing(); put("== scanf\n"); scanning(); put("== strings\n"); strings(); put("== files\n"); filing(); put("== time\n"); timing(); put("== zlib\n"); zipping(); put("== setjmp\n"); jumping(); return all;
}
/* ---- threads: every answer is the same however the threads are interleaved */
typedef unsigned long T; typedef struct { long v[10]; } O;           /* room for any of the library's objects */
E int pthread_create(T *, const void *, void *(*)(void *), void *), pthread_join(T, void **), pthread_detach(T), pthread_equal(T, T), pthread_once(void *, void (*)(void)), sched_yield(void), usleep(u32); E T pthread_self(void); E void pthread_exit(void *) __attribute__((noreturn));
E int pthread_mutex_init(O *, const void *), pthread_mutex_lock(O *), pthread_mutex_trylock(O *), pthread_mutex_unlock(O *), pthread_mutexattr_init(O *), pthread_mutexattr_settype(O *, int);
E int pthread_cond_init(O *, const void *), pthread_cond_wait(O *, O *), pthread_cond_timedwait(O *, O *, const long *), pthread_cond_signal(O *), pthread_cond_broadcast(O *);
E int pthread_rwlock_init(O *, const void *), pthread_rwlock_rdlock(O *), pthread_rwlock_wrlock(O *), pthread_rwlock_unlock(O *), pthread_key_create(u32 *, void (*)(void *)), pthread_key_delete(u32), pthread_setspecific(u32, const void *); E void *pthread_getspecific(u32);
E int sem_init(O *, int, u32), sem_post(O *), sem_wait(O *), sem_trywait(O *), sem_timedwait(O *, const long *), sem_getvalue(O *, int *), clock_gettime(int, long *), pthread_attr_init(O *), pthread_attr_setdetachstate(O *, int), pthread_attr_setstacksize(O *, size_t); E long syscall(long, ...);
#define N 6
static O mu, cv, cv2, rw, sem, done; static long total, big64, pairs[2], ring[8]; static u32 n32, head, len, key, key2, dtors, onces, turn; static unsigned short n16; static u8 n8[4]; static volatile int spin, bad; static O once;
static void run(void *(*f)(void *), int n) { T t[8]; for (long i = 0; i < n; i++) if (pthread_create(&t[i], 0, f, (void *)i)) put("no thread\n"); for (int i = 0; i < n; i++) pthread_join(t[i], 0); }
static void later(long *t, long ms) { clock_gettime(0, t); t[1] += ms * 1000000; t[0] += t[1] / 1000000000; t[1] %= 1000000000; }
static long since(const long *t) { long n[2]; clock_gettime(1, n); return (n[0] - t[0]) * 1000 + (n[1] - t[1]) / 1000000; }
static void *f_mutex(void *a) { (void)a; for (int i = 0; i < 3000; i++) { pthread_mutex_lock(&mu); total = total + 1; if (!(i % 500)) sched_yield(); pthread_mutex_unlock(&mu); } return 0; }
static void *f_atomic(void *a) {
    for (int i = 0; i < 4000; i++) {
        __atomic_fetch_add(&n32, 3, 5); __atomic_fetch_add(&big64, 0x100000001l, 5); __atomic_fetch_add(&n16, 1, 5); __atomic_fetch_add(&n8[(long)a & 3], 1, 5);
        long o = __atomic_load_n(&pairs[0], 2); while (!__atomic_compare_exchange_n(&pairs[0], &o, o + 0x200000003l, 0, 4, 2)) { }
        __atomic_store_n(&pairs[1], ((long)a << 32 | (long)a) * 0x01010101l, 3); long r = __atomic_load_n(&pairs[1], 2); if ((u32)r != (u32)(r >> 32)) bad++;   /* never half of one and half of another */
        while (__atomic_exchange_n(&spin, 1, 2)) sched_yield(); total += 2; __atomic_store_n(&spin, 0, 3);
    }
    return 0;
}
static void *f_queue(void *a) {
    long sum = 0;
    if ((long)a < 2) { for (int i = 1; i <= 2000; i++) { pthread_mutex_lock(&mu); while (len == 8) pthread_cond_wait(&cv, &mu); ring[(head + len++) % 8] = i; pthread_cond_signal(&cv2); pthread_mutex_unlock(&mu); } return 0; }
    for (;;) { pthread_mutex_lock(&mu); while (!len) pthread_cond_wait(&cv2, &mu); long v = ring[head % 8]; if (v < 0) { total += sum; pthread_mutex_unlock(&mu); return 0; } head++; len--; pthread_cond_signal(&cv); pthread_mutex_unlock(&mu); sum += v; }
}
static void *f_end(void *a) { (void)a; f_queue((void *)0); f_queue((void *)1); pthread_mutex_lock(&mu); while (len) { pthread_mutex_unlock(&mu); sched_yield(); pthread_mutex_lock(&mu); } ring[head % 8] = -1; len = 1; pthread_cond_broadcast(&cv2); pthread_mutex_unlock(&mu); return 0; }
static void *f_rw(void *a) { for (int i = 0; i < 1500; i++) if ((long)a < 2) { pthread_rwlock_wrlock(&rw); pairs[0]++; pairs[1]++; pthread_rwlock_unlock(&rw); } else { pthread_rwlock_rdlock(&rw); if (pairs[0] != pairs[1]) bad++; pthread_rwlock_unlock(&rw); } return 0; }
static void *f_turns(void *a) { for (int i = 0; i < 200; i++) { pthread_mutex_lock(&mu); while (turn % N != (u32)(long)a) pthread_cond_wait(&cv, &mu); total = total * 31 + (long)a; turn++; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mu); } return 0; }
static void end1(void *v) { __atomic_fetch_add(&dtors, (u32)(long)v, 5); if ((long)v == 5) pthread_setspecific(key, (void *)100); }
static void first_time(void) { usleep(3000); onces++; }
static void *f_keys(void *a) { pthread_once(&once, first_time); if (onces != 1) bad++; if (pthread_getspecific(key)) bad++; pthread_setspecific(key, (char *)a + 1); pthread_setspecific(key2, (char *)a + 50); sched_yield(); if (pthread_getspecific(key) != (char *)a + 1) bad++; return 0; }
static void deep(long n) { char room[256]; memset(room, (int)n, 256); if (!n) pthread_exit((void *)(long)(77 + room[9])); deep(n - 1); total += room[3]; }
static void *f_exit(void *a) { deep((long)a); return 0; }
static void *f_alloc(void *a) { u32 s = (u32)(long)a + 1; u8 *p[16] = { 0 }; for (int i = 0; i < 3000; i++) { u32 k = rnd(&s) % 16; if (p[k]) { if (p[k][5] != (u8)(k + (long)a)) bad++; free(p[k]); } p[k] = malloc(8 + rnd(&s) % 900); p[k][5] = (u8)(k + (long)a); } for (int k = 0; k < 16; k++) free(p[k]); return 0; }
static void *f_loose(void *a) { usleep(2000); sem_post(a); return 0; }
static void *f_try(void *a) { (void)a; return (void *)(long)(pthread_mutex_trylock(&mu) * 1000 + pthread_mutex_unlock(&done)); }
static void *f_errno(void *a) { ERR = (int)(long)a; for (int i = 0; i < 20; i++) sched_yield(); if (ERR != (int)(long)a) bad++; return 0; }
static void *f_futex(void *a) { (void)a; for (int i = 0; i < 500; i++) { while (__atomic_load_n(&n32, 2) != 1) syscall(98, &n32, 128, 0, 0, 0, 0); total++; __atomic_store_n(&n32, 0, 3); syscall(98, &n32, 129, 1, 0, 0, 0); } return 0; }

static char progress[1 << 16];
__attribute__((visibility("default"))) const char *thread_progress(void) { return progress; }
__attribute__((visibility("default"))) const char *thread_test(void) {
    char *all = o = progress; O ma, at_; void *res; T t; long ts[2], t0[2]; int r, v; put("== threads\n");
    pthread_mutex_init(&mu, 0); pthread_cond_init(&cv, 0); pthread_cond_init(&cv2, 0); pthread_rwlock_init(&rw, 0); sem_init(&sem, 0, 0);
    run(f_mutex, N); fmt("mutex %ld", total); total = 0; run(f_atomic, N); fmt("atomic %u %lx %u %u %u %lx %ld %d", n32, big64, n16, n8[0], n8[3], pairs[0], total, bad);
    total = 0; { T w[4]; for (long i = 0; i < 3; i++) pthread_create(&w[i], 0, f_queue, (void *)2); pthread_create(&w[3], 0, f_end, 0); for (int i = 0; i < 4; i++) pthread_join(w[i], 0); } fmt("queue %ld", total);
    pairs[0] = pairs[1] = 0; run(f_rw, N); fmt("rwlock %ld %d", pairs[0], bad); total = 0; run(f_turns, N); fmt("turns %lx %u", total, turn);
    fmt("keys %d %d", pthread_key_create(&key, end1), pthread_key_create(&key2, 0)); run(f_keys, N); fmt("%u %u %d", dtors, onces, bad); fmt("%d %d %d", pthread_key_delete(key), pthread_setspecific(key, &t), pthread_getspecific(key2) == 0);
    pthread_create(&t, 0, f_exit, (void *)40); r = pthread_join(t, &res); fmt("exit %d %ld", r, (long)res); run(f_alloc, N); fmt("malloc %d", bad); run(f_errno, N); fmt("errno %d", bad);
    pthread_mutexattr_init(&ma); pthread_mutexattr_settype(&ma, 1); pthread_mutex_init(&mu, &ma); r = pthread_mutex_lock(&mu) + pthread_mutex_lock(&mu) + pthread_mutex_trylock(&mu); pthread_mutexattr_settype(&ma, 2); pthread_mutex_init(&done, &ma); v = pthread_mutex_lock(&done); fmt("types %d %d %d", r, v, pthread_mutex_lock(&done));
    pthread_create(&t, 0, f_try, 0); pthread_join(t, &res); fmt("%ld", (long)res); pthread_mutex_unlock(&mu); pthread_mutex_unlock(&mu); pthread_create(&t, 0, f_try, 0); pthread_join(t, &res); fmt("%ld", (long)res); r = pthread_mutex_unlock(&mu); fmt("%d %d", r, pthread_mutex_unlock(&mu));
    pthread_mutex_init(&mu, 0); pthread_mutex_lock(&mu); clock_gettime(1, t0); later(ts, 60); r = 0; while (!r) r = pthread_cond_timedwait(&cv, &mu, ts); long ms = since(t0); fmt("timed %d %d %d", r, ms >= 55, ms < 2000); pthread_mutex_unlock(&mu);
    clock_gettime(1, t0); later(ts, 40); r = sem_timedwait(&sem, ts); v = ERR; ms = since(t0); fmt("%d %d %d %d", r, v, ms >= 35, ms < 2000); r = sem_trywait(&sem); fmt("%d %d", r, ERR); later(ts, 5000); sem_post(&sem); fmt("%d", sem_timedwait(&sem, ts));
    pthread_attr_init(&at_); pthread_attr_setdetachstate(&at_, 1); pthread_attr_setstacksize(&at_, 65536); for (int k = 0; k < 40; k++) { r = pthread_create(&t, k & 1 ? &at_ : 0, f_loose, &sem); if (r) put("no thread\n"); else if (!(k & 1)) pthread_detach(t); if (k % 8 == 7) for (int q = 0; q < 8; q++) sem_wait(&sem); } sem_getvalue(&sem, &v); fmt("detached %d", v);
    n32 = 0; total = 0; pthread_create(&t, 0, f_futex, 0); for (int i = 0; i < 500; i++) { __atomic_store_n(&n32, 1, 3); syscall(98, &n32, 129, 1, 0, 0, 0); while (__atomic_load_n(&n32, 2)) syscall(98, &n32, 128, 1, 0, 0, 0); } pthread_join(t, 0); fmt("futex %ld", total);
    ts[0] = 0; ts[1] = 20000000; r = (int)syscall(98, &n32, 128, 0, ts, 0, 0); v = ERR; fmt("%d %d", r, v); r = (int)syscall(98, &n32, 128, 7, 0, 0, 0); fmt("%d %d", r, ERR); fmt("%d", pthread_equal(pthread_self(), pthread_self()) != 0); return all;
}
#ifdef ORACLE
E int puts(const char *);
int main(int c, char **v) { (void)c; puts(libc_test(v[1])); puts(thread_test()); return 0; }
#endif
