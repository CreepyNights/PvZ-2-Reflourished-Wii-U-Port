/* printf, scanf, numbers, characters, C strings and wide strings. wchar_t is 32 bits, little-endian. */
#include "host.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* ---- variable arguments (AAPCS64) */
Args args_call(Ctx *c, int gr) { return (Args){ c, gr, 0, X(31), 0 }; }
Args args_list(uint32_t l) { return (Args){ 0, 0, 0, 0, l }; }       /* { stack, gr_top, vr_top, gr_offs, vr_offs } */

uint64_t arg_int(Args *a) {
    if (a->list) {
        int32_t off = lds32(a->list + 24);
        if (off < 0) { stu32(a->list + 24, (uint32_t)(off + 8)); return ldu64(ldu32(a->list + 8) + (uint32_t)off); }
        uint32_t s = ldu32(a->list);
        stu64(a->list, s + 8);
        return ldu64(s);
    }
    if (a->gr < 8) return a->c->x[a->gr++];
    a->stack += 8;
    return ldu64(a->stack - 8);
}
static int arg_vector(Args *a, uint64_t *lo, uint64_t *hi, int quad) {
    uint32_t at;
    if (a->list) {
        int32_t off = lds32(a->list + 28);
        if (off < 0) { stu32(a->list + 28, (uint32_t)(off + 16)); at = ldu32(a->list + 16) + (uint32_t)off; }
        else {
            at = ldu32(a->list);
            if (quad) at = (at + 15) & ~15u;
            stu64(a->list, at + (quad ? 16 : 8));
        }
    } else if (a->vr < 8) { *lo = a->c->f[a->vr].q[0]; *hi = a->c->f[a->vr++].q[1]; return 1; }
    else {
        if (quad) a->stack = (a->stack + 15) & ~15u;
        at = a->stack;
        a->stack += quad ? 16 : 8;
    }
    *lo = ldu64(at);
    *hi = quad ? ldu64(at + 8) : 0;
    return 1;
}
double arg_double(Args *a) { uint64_t lo, hi; arg_vector(a, &lo, &hi, 0); return bits2f64(lo); }
double arg_quad(Args *a) { uint64_t lo, hi; arg_vector(a, &lo, &hi, 1); return quad_to_double(lo, hi); }

double quad_to_double(uint64_t lo, uint64_t hi) {
    int e = (int)(hi >> 48 & 0x7fff);
    uint64_t m = hi & 0xffffffffffffull, sign = hi >> 63 << 63;
    if (e == 0x7fff) return bits2f64(sign | 0x7ffull << 52 | (m | lo ? 1ull << 51 : 0));
    if (!e) return bits2f64(sign);
    uint64_t top = 1ull << 63 | m << 15 | lo >> 49;                  /* 64 bits, the last one sticky */
    if (lo << 15) top |= 1;
    /* round to 53 bits by hand: a uint64_t to double conversion on a 32-bit host may round twice */
    int drop = 11, ex = e - 16383 + 1023;
    if (ex <= 0) drop += 1 - ex;
    if (drop > 64) return bits2f64(sign);
    uint64_t keep = drop == 64 ? 0 : top >> drop, rest = drop == 64 ? top : top << (64 - drop), half = 1ull << 63;
    if (rest > half || (rest == half && (keep & 1))) keep++;
    uint64_t r = ex <= 0 ? keep : ((uint64_t)(ex - 1) << 52) + keep;
    if (r >= 0x7ffull << 52) r = 0x7ffull << 52;
    return bits2f64(sign | r);
}
void double_to_quad(double v, uint64_t *lo, uint64_t *hi) {
    uint64_t b = f2bits64(v), m = b & ((1ull << 52) - 1), sign = b >> 63 << 63;
    int e = (int)(b >> 52 & 0x7ff);
    if (!e && !m) { *lo = 0; *hi = sign; return; }
    if (e == 0x7ff) e = 0x7fff;
    else {
        if (!e) { e = 1; while (!(m >> 52)) { m <<= 1; e--; } m &= (1ull << 52) - 1; }
        e += 16383 - 1023;
    }
    *lo = m << 60;
    *hi = sign | (uint64_t)e << 48 | m >> 4;
}

/* ---- UTF-8 */
uint32_t utf8_put(char *d, uint32_t u) {
    if (u < 0x80) { d[0] = (char)u; return 1; }
    if (u < 0x800) { d[0] = (char)(0xc0 | u >> 6); d[1] = (char)(0x80 | (u & 63)); return 2; }
    if (u < 0x10000) { d[0] = (char)(0xe0 | u >> 12); d[1] = (char)(0x80 | (u >> 6 & 63)); d[2] = (char)(0x80 | (u & 63)); return 3; }
    d[0] = (char)(0xf0 | (u >> 18 & 7)); d[1] = (char)(0x80 | (u >> 12 & 63)); d[2] = (char)(0x80 | (u >> 6 & 63)); d[3] = (char)(0x80 | (u & 63));
    return 4;
}
/* bytes read; -1 malformed, -2 cut short */
static int utf8_get(const uint8_t *s, uint32_t n, uint32_t *u) {
    if (!n) return -2;
    if (s[0] < 0x80) { *u = s[0]; return 1; }
    int len = s[0] >= 0xf0 && s[0] < 0xf5 ? 4 : s[0] >= 0xe0 && s[0] < 0xf0 ? 3 : s[0] >= 0xc2 && s[0] < 0xe0 ? 2 : 0;
    if (!len) return -1;
    uint32_t v = s[0] & (0x7fu >> len);
    for (int k = 1; k < len; k++) {
        if ((uint32_t)k >= n) return -2;
        if ((s[k] & 0xc0) != 0x80) return -1;
        v = v << 6 | (s[k] & 63);
    }
    if (v < (len == 3 ? 0x800u : len == 4 ? 0x10000u : 0) || v > 0x10ffff || (v >= 0xd800 && v < 0xe000)) return -1;
    *u = v;
    return len;
}
static uint32_t wlen(uint32_t w) { uint32_t n = 0; while (ldu32(w + 4 * n)) n++; return n; }
static char *narrow(uint32_t w, uint32_t max) {                      /* wide guest string to host UTF-8 */
    uint32_t n = 0, k = 0;
    while (n < max && ldu32(w + 4 * n)) n++;
    char *s = malloc(4 * n + 1);
    if (!s) return 0;
    for (uint32_t i = 0; i < n; i++) k += utf8_put(s + k, ldu32(w + 4 * i));
    s[k] = 0;
    return s;
}

/* ---- printf */
typedef struct { char *s; uint32_t n, cap; int bad; } Buf;
static void add(Buf *b, const char *s, uint32_t n) {
    if (b->n + n + 1 > b->cap) {
        uint32_t cap = (b->n + n + 1) * 2 + 64;
        char *p = realloc(b->s, cap);
        if (!p) { b->bad = 1; return; }
        b->s = p; b->cap = cap;
    }
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = 0;
}
static void pad(Buf *b, int n) { while (n-- > 0) add(b, " ", 1); }

char *host_format(uint32_t fmt, int wide, Args *a, uint32_t *len) {
    Buf b = { 0, 0, 0, 0 };
    char *own = wide ? narrow(fmt, 0xffffffffu) : 0;
    const char *f = wide ? own : PTR(char, fmt);
    add(&b, "", 0);
    while (f && *f) {
        const char *pct = strchr(f, '%');
        if (!pct) { add(&b, f, (uint32_t)strlen(f)); break; }
        add(&b, f, (uint32_t)(pct - f));
        f = pct + 1;
        char spec[48] = "%";
        int k = 1, left = 0, width = -1, prec = -1, l = 0, h = 0, big = 0;
        for (; *f && strchr("-+ #0", *f); f++) { if (*f == '-') left = 1; if (k < 8) spec[k++] = *f; }
        if (*f == '*') {
            width = (int32_t)arg_int(a); f++;
            if (width < 0) { left = 1; width = -width; spec[k++] = '-'; }
        } else if (isdigit((uint8_t)*f)) for (width = 0; isdigit((uint8_t)*f); f++) width = width * 10 + *f - '0';
        if (*f == '.') {
            f++; prec = 0;
            if (*f == '*') { prec = (int32_t)arg_int(a); f++; } else for (; isdigit((uint8_t)*f); f++) prec = prec * 10 + *f - '0';
        }
        for (;; f++) {
            if (*f == 'l' || *f == 'j' || *f == 'z' || *f == 't' || *f == 'q') l++;
            else if (*f == 'h') h++;
            else if (*f == 'L') big = 1;
            else break;
        }
        char conv = *f ? *f++ : 0, small[64], *out = small;
        if (width >= 0) k += snprintf(spec + k, 12, "%d", width);
        if (prec >= 0) k += snprintf(spec + k, 12, ".%d", prec);
        int n = 0;
        switch (conv) {
        case '%': add(&b, "%", 1); continue;
        case 'd': case 'i': {
            int64_t v = (int64_t)arg_int(a);
            v = l ? v : h == 1 ? (int16_t)v : h > 1 ? (int8_t)v : (int32_t)v;
            memcpy(spec + k, "lld", 4);
            n = snprintf(small, sizeof small, spec, (long long)v);
            if (n >= (int)sizeof small && (out = malloc((uint32_t)n + 1))) snprintf(out, (uint32_t)n + 1, spec, (long long)v);
            break; }
        case 'u': case 'x': case 'X': case 'o': case 'p': {
            uint64_t v = arg_int(a);
            if (conv == 'p') { l = 1; conv = 'x'; memmove(spec + 2, spec + 1, (uint32_t)k); spec[1] = '#'; k++; }
            v = l ? v : h == 1 ? (uint16_t)v : h > 1 ? (uint8_t)v : (uint32_t)v;
            memcpy(spec + k, "ll", 2); spec[k + 2] = conv; spec[k + 3] = 0;
            if (!v && spec[1] == '#' && f[-1] == 'p') {              /* bionic and glibc differ on NULL; bionic says 0x0 */
                n = snprintf(small, sizeof small, left ? "%-*s" : "%*s", width < 0 ? 0 : width > 60 ? 60 : width, "0x0");
                break;
            }
            n = snprintf(small, sizeof small, spec, (unsigned long long)v);
            if (n >= (int)sizeof small && (out = malloc((uint32_t)n + 1))) snprintf(out, (uint32_t)n + 1, spec, (unsigned long long)v);
            break; }
        case 'a': case 'A': case 'e': case 'E': case 'f': case 'F': case 'g': case 'G': {
            double v = big ? arg_quad(a) : arg_double(a);
            spec[k] = conv; spec[k + 1] = 0;
            n = snprintf(small, sizeof small, spec, v);
            if (n >= (int)sizeof small && (out = malloc((uint32_t)n + 1))) snprintf(out, (uint32_t)n + 1, spec, v);
            break; }
        case 'c': case 'C': {
            uint32_t v = (uint32_t)arg_int(a), m = 1;
            if (l || conv == 'C' || (wide && !h)) m = utf8_put(small, v); else small[0] = (char)v;
            if (!left) pad(&b, width - (int)m);
            add(&b, small, m);
            if (left) pad(&b, width - (int)m);
            continue; }
        case 's': case 'S': {
            uint32_t p = (uint32_t)arg_int(a), m = 0;
            char *w = p && (l || conv == 'S') ? narrow(p, prec < 0 ? 0xffffffffu : (uint32_t)prec) : 0;
            const char *s = w ? w : p ? PTR(char, p) : "(null)";
            while ((prec < 0 || m < (uint32_t)prec) && s[m]) m++;
            if (!left) pad(&b, width - (int)m);
            add(&b, s, m);
            if (left) pad(&b, width - (int)m);
            free(w);
            continue; }
        default: guest_stop("printf: a conversion that is not supported");
        }
        if (!out) b.bad = 1; else add(&b, out, (uint32_t)n);
        if (out != small) free(out);
    }
    free(own);
    if (b.bad) { free(b.s); return 0; }
    *len = b.n;
    return b.s;
}

static void finish(Ctx *c, char *s, uint32_t n, uint32_t d, uint32_t cap) {
    if (!s) { RETI(-1); return; }
    if (cap) { uint32_t m = n < cap ? n : cap - 1; memcpy(PTR(void, d), s, m); PTR(char, d)[m] = 0; }
    free(s);
    RETI(n);
}
static uint32_t cap64(uint64_t n) { return n >> 32 ? 0xffffffffu : (uint32_t)n; }
#define PRINT(name, fmt, args, d, cap) I(name) { Args a = args; uint32_t n = 0; char *s = host_format(X(fmt), 0, &a, &n); finish(c, s, n, X(d), cap); }
PRINT(sprintf, 1, args_call(c, 2), 0, 0xffffffffu)
PRINT(vsprintf, 1, args_list(X(2)), 0, 0xffffffffu)
PRINT(snprintf, 2, args_call(c, 3), 0, cap64(c->x[1]))
PRINT(vsnprintf, 2, args_list(X(3)), 0, cap64(c->x[1]))
PRINT(__vsnprintf_chk, 4, args_list(X(5)), 0, cap64(c->x[1]))
I(vasprintf) {
    Args a = args_list(X(2));
    uint32_t n = 0, d = 0;
    char *s = host_format(X(1), 0, &a, &n);
    if (s) d = guest_block(n + 1, 16);
    if (d) { stu64(X(0), d); finish(c, s, n, d, n + 1); } else { free(s); RETI(-1); }
}
static void wide_print(Ctx *c, Args a) {
    uint32_t n = 0, d = X(0), cap = cap64(c->x[1]), k = 0, u;
    char *s = host_format(X(2), 1, &a, &n);
    if (!s) { RETI(-1); return; }
    for (uint32_t i = 0; i < n;) {
        int m = utf8_get((uint8_t *)s + i, n - i, &u);
        if (m < 1) { m = 1; u = (uint8_t)s[i]; }
        if (k < cap) stu32(d + 4 * k, u);
        k++; i += (uint32_t)m;
    }
    free(s);
    if (k < cap) { stu32(d + 4 * k, 0); RETI(k); } else { if (cap) stu32(d + 4 * (cap - 1), 0); RETI(-1); }
}
I(swprintf) { wide_print(c, args_call(c, 3)); }
I(vswprintf) { wide_print(c, args_list(X(3))); }

/* ---- scanf */
int host_scan(Source *s, uint32_t fmt, int wide, Args *a) {
    char *own = wide ? narrow(fmt, 0xffffffffu) : 0;
    const char *f = wide ? own : PTR(char, fmt);
    int done = 0, pos = 0, ch = 0;
#define GET() (ch = s->get(s->from), ch >= 0 ? pos++ : 0, ch)
#define BACK() (ch >= 0 ? (s->unget(s->from, ch), pos--) : 0)
    for (; f && *f; f++) {
        if (isspace((uint8_t)*f)) { while (isspace(GET())) { } BACK(); continue; }
        if (*f != '%') { if (GET() != (uint8_t)*f) { BACK(); goto end; } continue; }
        f++;
        int skip = 0, width = 0, l = 0, h = 0, big = 0;
        if (*f == '*') { skip = 1; f++; }
        for (; isdigit((uint8_t)*f); f++) width = width * 10 + *f - '0';
        for (;; f++) { if (strchr("ljztq", *f) && *f) l++; else if (*f == 'h') h++; else if (*f == 'L') big = 1; else break; }
        char conv = *f, buf[512];
        int n = 0, max = width && width < 511 ? width : 511;
        if (!conv) break;
        if (conv == 'n') { uint32_t d = skip ? 0 : (uint32_t)arg_int(a); if (d) { if (l) stu64(d, (uint64_t)pos); else stu32(d, (uint32_t)pos); } continue; }
        if (conv != 'c' && conv != '[') { while (isspace(GET())) { } BACK(); }
        if (conv == '%') { if (GET() != '%') { BACK(); goto end; } continue; }
        if (strchr("csS[", conv)) {
            uint8_t set[256];
            memset(set, conv == '[' ? 0 : 1, sizeof set);
            if (conv == '[') {
                int neg = f[1] == '^';
                if (neg) f++;
                f++;
                for (int first = 1; *f && (*f != ']' || first); f++, first = 0) {
                    uint8_t lo = (uint8_t)*f, hi = lo;
                    if (f[1] == '-' && f[2] && f[2] != ']') { hi = (uint8_t)f[2]; f += 2; }
                    for (unsigned q = lo; q <= hi; q++) set[q] = 1;
                }
                if (neg) for (int q = 0; q < 256; q++) set[q] = !set[q];
            } else if (conv != 'c') for (int q = 0; q < 256; q++) set[q] = !isspace(q);
            int lim = conv == 'c' ? (width ? width : 1) : width ? width : 0x7fffffff;
            uint32_t d = skip ? 0 : (uint32_t)arg_int(a), wd = l || conv == 'S';
            while (n < lim) {
                if (GET() < 0) break;
                if (!set[ch]) { BACK(); break; }
                if (d) { if (wd) stu32(d + 4 * (uint32_t)n, (uint32_t)ch); else stu8(d + (uint32_t)n, (uint8_t)ch); }
                n++;
            }
            if (!n || (conv == 'c' && n < lim)) { if (ch < 0 && !done) done = -1; goto end; }
            if (d && conv != 'c') { if (wd) stu32(d + 4 * (uint32_t)n, 0); else stu8(d + (uint32_t)n, 0); }
            done += !skip;
            continue;
        }
        int real = strchr("aAeEfFgG", conv) != 0, base = conv == 'd' || conv == 'u' ? 10 : conv == 'x' || conv == 'X' || conv == 'p' ? 16 : conv == 'o' ? 8 : 0;
        if (!real && !strchr("diuxXpo", conv)) guest_stop("scanf: a conversion that is not supported");
        int seen = 0, dot = 0, ex = 0, hex = 0;
        while (n < max && GET() >= 0) {                              /* the longest prefix that can be a number */
            int prev = n ? buf[n - 1] : 0, ok;
            if (ch == '+' || ch == '-') ok = n == 0 || (ex && strchr(hex ? "pP" : "eE", prev));
            else if ((ch == 'x' || ch == 'X') && seen == 1 && prev == '0' && (real || base == 16 || !base) && !hex) { hex = 1; seen = 0; ok = 1; }
            else if (real && ch == '.' && !dot && !ex) dot = ok = 1;
            else if (real && seen && !ex && strchr(hex ? "pP" : "eE", ch)) ex = ok = 1;
            else if (real && !hex && isalpha(ch) && (n == 0 || isalpha(prev) || prev == '-' || prev == '+') && !seen) ok = strchr("infatyINFATY", ch) != 0;
            else {
                int v = isdigit(ch) ? ch - '0' : isalpha(ch) ? tolower(ch) - 'a' + 10 : 99, lim = real ? (hex && !ex ? 16 : 10) : hex ? 16 : base ? base : buf[0] == '0' || ((buf[0] == '-' || buf[0] == '+') && n > 1 && buf[1] == '0') ? 8 : 10;
                if (n == 0 && !base && !real) lim = 10;
                ok = v < lim;
                seen += ok;
            }
            if (!ok) { BACK(); break; }
            buf[n++] = (char)ch;
        }
        buf[n] = 0;
        char *e = buf;
        double dv = 0;
        uint64_t iv = 0;
        if (real) dv = strtod(buf, &e); else iv = conv == 'd' || conv == 'i' ? (uint64_t)strtoll(buf, &e, base) : strtoull(buf, &e, base);
        if (e == buf) { if (!n && ch < 0 && !done) done = -1; goto end; }
        if (skip) continue;
        uint32_t d = (uint32_t)arg_int(a);
        if (real) {
            if (big) { uint64_t lo, hi; double_to_quad(dv, &lo, &hi); stu64(d, lo); stu64(d + 8, hi); }
            else if (l) stf64(d, dv); else stf32(d, strtof(buf, 0));
        } else if (l || conv == 'p') stu64(d, iv); else if (h > 1) stu8(d, (uint8_t)iv); else if (h) stu16(d, (uint16_t)iv); else stu32(d, (uint32_t)iv);
        done++;
    }
end:
    free(own);
    return done;
}
static int get8(void *p) { const uint8_t **s = p; return **s ? *(*s)++ : -1; }
static void unget(void *p, int ch) { (void)ch; --*(const uint8_t **)p; }
static void scan(Ctx *c, Args a) { const uint8_t *s = P(0); Source src = { get8, unget, &s }; RETI(host_scan(&src, X(1), 0, &a)); }
I(sscanf) { scan(c, args_call(c, 2)); }
I(vsscanf) { scan(c, args_list(X(2))); }
I(swscanf) {
    char *t = narrow(X(0), 0xffffffffu);
    const uint8_t *s = (uint8_t *)t;
    Args a = args_call(c, 2);
    Source src = { get8, unget, &s };
    RETI(t ? host_scan(&src, X(1), 1, &a) : -1);
    free(t);
}

/* ---- numbers. long is 64 bits for the guest. */
#include <errno.h>
#define TO(name, T, call) I(name) { char *e; errno = 0; T v = call; if (X(1)) stu64(X(1), ADDR(e)); if (errno) host_errno(errno); RESULT; }
#define RESULT RET(v)
TO(strtol, long long, strtoll(S(0), &e, (int)X(2)))
TO(strtoul, unsigned long long, strtoull(S(0), &e, (int)X(2)))
#undef RESULT
#define RESULT c->f[0].d = v
TO(strtod, double, strtod(S(0), &e))
#undef RESULT
#define RESULT c->f[0].s = v
TO(strtof, float, strtof(S(0), &e))
#undef RESULT
#define RESULT double_to_quad(v, &c->f[0].q[0], &c->f[0].q[1])       /* the precision of a double */
TO(strtold, double, strtod(S(0), &e))
#undef RESULT
I(atoi) { RETI((int32_t)strtoll(S(0), 0, 10)); }
I(atol) { RETL(strtoll(S(0), 0, 10)); }
I(atof) { c->f[0].d = strtod(S(0), 0); }
/* wide numbers: numbers are ASCII, so an offset in the copy is an offset in the original */
#define WTO(name, T, call, set) I(name) { char *t = narrow(X(0), 0xffffffffu), *e = t; if (!t) { RET(0); return; } errno = 0; T v = call; \
    uint32_t n = 0; for (char *q = t; q < e; q++) n += (*q & 0xc0) != 0x80; \
    if (X(1)) { stu64(X(1), X(0) + 4 * n); } \
    if (errno) { host_errno(errno); } \
    free(t); set; }
WTO(wcstol, long long, strtoll(t, &e, (int)X(2)), RET(v))
WTO(wcstoul, unsigned long long, strtoull(t, &e, (int)X(2)), RET(v))
WTO(wcstod, double, strtod(t, &e), c->f[0].d = v)
WTO(wcstof, float, strtof(t, &e), c->f[0].s = v)
WTO(wcstold, double, strtod(t, &e), double_to_quad(v, &c->f[0].q[0], &c->f[0].q[1]))

/* ---- characters: the C locale, whatever the guest asks for */
#define CT(name, e) I(name) { int ch = (int)X(0); RETI(e); }
#define IN(lo, hi) (ch >= (lo) && ch <= (hi))
CT(isalpha, IN('a', 'z') || IN('A', 'Z')) CT(isdigit, IN('0', '9')) CT(isalnum, IN('a', 'z') || IN('A', 'Z') || IN('0', '9'))
CT(isupper, IN('A', 'Z')) CT(islower, IN('a', 'z')) CT(isspace, ch == ' ' || IN(9, 13)) CT(isblank, ch == ' ' || ch == 9)
CT(iscntrl, IN(0, 31) || ch == 127) CT(isprint, IN(32, 126)) CT(ispunct, IN(33, 47) || IN(58, 64) || IN(91, 96) || IN(123, 126))
CT(isxdigit, IN('0', '9') || IN('a', 'f') || IN('A', 'F'))
CT(toupper, IN('a', 'z') ? ch - 32 : ch) CT(tolower, IN('A', 'Z') ? ch + 32 : ch)

/* ---- strings */
I(strcasecmp) { RETI(strcasecmp(S(0), S(1))); }
I(strncasecmp) { RETI(strncasecmp(S(0), S(1), cap64(c->x[2]))); }
I(strcspn) { RET(strcspn(S(0), S(1))); }
I(strspn) { RET(strspn(S(0), S(1))); }
I(strpbrk) { RETP(strpbrk(S(0), S(1))); }
I(strncat) { strncat(S(0), S(1), X(2)); }
I(strdup) { uint32_t n = (uint32_t)strlen(S(0)) + 1, d = guest_block(n, 16); if (d) memcpy(PTR(void, d), S(0), n); RET(d); }
I(strlcpy) {
    uint32_t n = (uint32_t)strlen(S(1)), cap = cap64(c->x[2]);
    if (cap) { uint32_t m = n < cap ? n : cap - 1; memcpy(S(0), S(1), m); S(0)[m] = 0; }
    RET(n);
}
static uint32_t token(char *s, const char *set, uint32_t *next) {
    if (s) s += strspn(s, set);
    if (!s || !*s) { *next = 0; return 0; }
    char *e = s + strcspn(s, set);
    *next = *e ? ADDR(e) + 1 : 0;
    *e = 0;
    return ADDR(s);
}
I(strtok_r) { uint32_t at = X(0) ? X(0) : ldu32(X(2)), next, r = token(PTR(char, at), S(1), &next); stu64(X(2), next); RET(r); }
I(strtok) { static uint32_t at; if (X(0)) at = X(0); RET(token(PTR(char, at), S(1), &at)); }
I(strsep) {
    uint32_t at = ldu32(X(0));
    if (!at) { RET(0); return; }
    char *s = PTR(char, at), *e = s + strcspn(s, S(1));
    stu64(X(0), *e ? ADDR(e) + 1 : 0);
    *e = 0;
    RET(at);
}
I(strcoll_l) { RETI(strcmp(S(0), S(1))); }
I(strxfrm_l) { uint32_t n = (uint32_t)strlen(S(1)); if (n < c->x[2]) memcpy(S(0), S(1), n + 1); RET(n); }
static const struct { short n; const char *s; } messages[] = {
    { 0, "Success" }, { 1, "Operation not permitted" }, { 2, "No such file or directory" }, { 4, "Interrupted system call" }, { 5, "I/O error" },
    { 9, "Bad file descriptor" }, { 11, "Try again" }, { 12, "Out of memory" }, { 13, "Permission denied" }, { 17, "File exists" },
    { 20, "Not a directory" }, { 21, "Is a directory" }, { 22, "Invalid argument" }, { 28, "No space left on device" }, { 34, "Math result not representable" },
    { 38, "Function not implemented" }, { 39, "Directory not empty" }, { 110, "Connection timed out" }, { 111, "Connection refused" } };
static void message(char *d, uint32_t n, int e) {
    for (unsigned k = 0; k < sizeof messages / sizeof *messages; k++) if (messages[k].n == e) { snprintf(d, n, "%s", messages[k].s); return; }
    snprintf(d, n, "Unknown error %d", e);
}
I(strerror) { static uint32_t s; if (!s) s = guest_alloc(64); message(PTR(char, s), 64, (int)X(0)); RET(s); }
I(strerror_r) { if (X(2)) message(S(1), X(2), (int)X(0)); RETI(0); }

/* ---- wide strings */
#define W(a, i) ldu32((a) + 4 * (i))
I(wcslen) { RET(wlen(X(0))); }
static int wcmp(uint32_t a, uint32_t b, uint32_t n, int stop) {
    for (uint32_t i = 0; i < n; i++) {
        int32_t x = (int32_t)W(a, i), y = (int32_t)W(b, i);
        if (x != y) return x < y ? -1 : 1;
        if (stop && !x) break;
    }
    return 0;
}
I(wcscmp) { RETI(wcmp(X(0), X(1), 0xffffffffu, 1)); }
I(wcsncmp) { RETI(wcmp(X(0), X(1), cap64(c->x[2]), 1)); }
I(wmemcmp) { RETI(wcmp(X(0), X(1), X(2), 0)); }
I(wcscpy) { memcpy(P(0), P(1), 4 * wlen(X(1)) + 4); }
I(wcsncpy) { uint32_t n = wlen(X(1)), m = X(2); if (n > m) n = m; memcpy(P(0), P(1), 4 * n); memset(PTR(void, X(0) + 4 * n), 0, 4 * (m - n)); }
I(wmemcpy) { memcpy(P(0), P(1), 4 * X(2)); }
I(wmemmove) { memmove(P(0), P(1), 4 * X(2)); }
I(wmemset) { for (uint32_t i = 0; i < X(2); i++) stu32(X(0) + 4 * i, X(1)); }
I(wmemchr) { for (uint32_t i = 0; i < X(2); i++) if (W(X(0), i) == X(1)) { RET(X(0) + 4 * i); return; } RET(0); }
I(wcschr) { for (uint32_t a = X(0);; a += 4) { if (ldu32(a) == X(1)) { RET(a); return; } if (!ldu32(a)) break; } RET(0); }
I(wcsspn) {
    uint32_t n = 0, w;
    for (; (w = W(X(0), n)); n++) { uint32_t k = 0; while (W(X(1), k) && W(X(1), k) != w) k++; if (!W(X(1), k)) break; }
    RET(n);
}
I(wcsxfrm_l) { uint32_t n = wlen(X(1)); if (n < c->x[2]) memcpy(P(0), P(1), 4 * n + 4); RET(n); }

/* ---- multibyte: always UTF-8. A character split between two calls is not kept in mbstate_t. */
static void mb(Ctx *c, uint32_t d, uint32_t s, uint64_t n) {
    uint32_t u = 0;
    if (!s) { RET(0); return; }
    int r = utf8_get(PTR(uint8_t, s), cap64(n), &u);
    if (r < 0) { if (r == -1) host_errno_linux(84); RETL(r); return; }
    if (d) stu32(d, u);
    RET(u ? r : 0);
}
I(mbrtowc) { mb(c, X(0), X(1), c->x[2]); }
I(mbtowc) { mb(c, X(0), X(1), c->x[2]); if ((int64_t)c->x[0] < 0) RETI(-1); }
I(mbrlen) { mb(c, 0, X(0), c->x[1]); }
I(wcrtomb) { if (X(0)) RET(utf8_put(S(0), X(1))); else RET(1); }
static void from_mb(Ctx *c, uint32_t d, uint32_t from, uint32_t nms, uint32_t cap) {
    uint32_t s = ldu32(from), n = 0, u;
    for (;; n++) {
        if (d && n >= cap) break;
        int r = nms ? utf8_get(PTR(uint8_t, s), nms, &u) : -2;
        if (r == -1) { host_errno_linux(84); RETL(-1); return; }
        if (r == -2) break;
        if (d) stu32(d + 4 * n, u);
        if (!u) { if (d) stu64(from, 0); RET(n); return; }
        s += (uint32_t)r; if (nms != 0xffffffffu) nms -= (uint32_t)r;
    }
    if (d) stu64(from, s);
    RET(n);
}
I(mbsrtowcs) { from_mb(c, X(0), X(1), 0xffffffffu, X(2)); }
I(mbsnrtowcs) { from_mb(c, X(0), X(1), cap64(c->x[2]), X(3)); }
static void to_mb(Ctx *c, uint32_t d, uint32_t s, uint32_t from, uint32_t nwc, uint32_t cap) {
    uint32_t n = 0;
    char t[4];
    for (; nwc; nwc--, s += 4) {
        uint32_t u = ldu32(s), m = utf8_put(t, u);
        if (d && n + m > cap) break;
        if (d) memcpy(PTR(char, d + n), t, m);
        if (!u) { if (d && from) stu64(from, 0); RET(n); return; }
        n += m;
    }
    if (d && from) stu64(from, s);
    RET(n);
}
I(wcsnrtombs) { to_mb(c, X(0), ldu32(X(1)), X(1), cap64(c->x[2]), X(3)); }
I(wcstombs) { to_mb(c, X(0), X(1), 0, 0xffffffffu, X(2)); }
I(mb_max) { RET(4); }
CT(btowc, ch >= 0 && ch < 128 ? ch : -1)

I(__extenddftf2) { double v = c->f[0].d; double_to_quad(v, &c->f[0].q[0], &c->f[0].q[1]); }
I(__trunctfdf2) { c->f[0].d = quad_to_double(c->f[0].q[0], c->f[0].q[1]); }

#define L(name) F(name), { #name "_l", i_##name }
#define WC(name) { "isw" #name, i_is##name }, { "isw" #name "_l", i_is##name }
const HostFn host_text[] = {
    F(sprintf), F(vsprintf), F(snprintf), F(vsnprintf), F(__vsnprintf_chk), F(vasprintf), F(swprintf), F(vswprintf), F(sscanf), F(vsscanf), F(swscanf),
    L(strtol), L(strtoul), L(strtod), L(strtof), L(strtold), F(atoi), F(atol), F(atof),
    { "strtoll", i_strtol }, { "strtoll_l", i_strtol }, { "strtoull", i_strtoul }, { "strtoull_l", i_strtoul },
    F(wcstol), F(wcstoul), F(wcstod), F(wcstof), F(wcstold), { "wcstoll", i_wcstol }, { "wcstoull", i_wcstoul },
    L(isalpha), L(isdigit), L(isalnum), L(isupper), L(islower), L(isspace), L(isblank), L(iscntrl), L(isprint), L(ispunct), L(isxdigit), L(toupper), L(tolower),
    WC(alpha), WC(digit), WC(alnum), WC(upper), WC(lower), WC(space), WC(blank), WC(cntrl), WC(print), WC(punct), WC(xdigit),
    { "towupper", i_toupper }, { "towupper_l", i_toupper }, { "towlower", i_tolower }, { "towlower_l", i_tolower },
    F(strcasecmp), F(strncasecmp), F(strcspn), F(strspn), F(strpbrk), F(strncat), F(strdup), F(strlcpy), F(strtok_r), F(strtok), F(strsep),
    F(strxfrm_l), F(strerror), F(strerror_r),
    F(wcslen), F(wcscmp), F(wcsncmp), F(wmemcmp), F(wcscpy), F(wcsncpy), F(wmemcpy), F(wmemmove), F(wmemset), F(wmemchr), F(wcschr), F(wcsspn), F(wcsxfrm_l),
    { "wcscoll_l", i_wcscmp }, F(strcoll_l),
    F(mbrtowc), F(mbtowc), F(mbrlen), F(wcrtomb), F(mbsrtowcs), F(mbsnrtowcs), F(wcsnrtombs), F(wcstombs), F(btowc), { "wctob", i_btowc },
    { "__ctype_get_mb_cur_max", i_mb_max }, F(__extenddftf2), F(__trunctfdf2),
};
const unsigned host_text_count = sizeof host_text / sizeof *host_text;
