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
    for (int i = 0; i < 15; i++) for (int k = 0; k < 15; k++) fmt(reals[i], d[k]);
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
__attribute__((visibility("default"))) const char *libc_test(const char *where) {
    char *all = o = malloc(4 << 20); root = where; setlocale(6, "C.UTF-8");
    put("== printf\n"); printing(); put("== scanf\n"); scanning(); put("== strings\n"); strings(); put("== files\n"); filing(); put("== time\n"); timing(); put("== zlib\n"); zipping(); return all;
}
#ifdef ORACLE
E int puts(const char *);
int main(int c, char **v) { (void)c; puts(libc_test(v[1])); return 0; }
#endif
