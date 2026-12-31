#include "shader_text.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char *s; size_t n, room; int full; } Text;
static void add(Text *t, const char *s, size_t n) {
    if (t->n + n + 1 > t->room) {
        char *p = t->full ? 0 : realloc(t->s, t->room = 2 * (t->n + n) + 256);
        if (!p) { t->full = 1; return; }
        t->s = p;
    }
    memcpy(t->s + t->n, s, n);
    t->s[t->n += n] = 0;
}
#define ADD(t, s) add(t, s, strlen(s))

typedef struct { const char *s; size_t n; } Word;                    /* a name, a number, or one other character */
static int letter(int c) { return isalnum((unsigned char)c) || c == '_'; }
static const char *next(const char *s, Word *w) {
    while (*s && isspace((unsigned char)*s)) s++;
    w->s = s;
    if (letter(*s)) while (letter(*s)) s++; else if (*s) s++;
    w->n = (size_t)(s - w->s);
    return s;
}
static int is(const Word *w, const char *s) { return w->n == strlen(s) && !memcmp(w->s, s, w->n); }
static int one_of(const Word *w, const char *const *list) { for (; *list; list++) if (is(w, *list)) return 1; return 0; }

/* words that a phone's shader may use as names, and desktop GLSL may not */
static const char *const taken[] = { "smooth", "centroid", "noperspective", "layout", "common", "partition", "active", "filter", "sample", "patch", "subroutine",
    "uint", "uvec2", "uvec3", "uvec4", "resource", "coherent", "restrict", "readonly", "writeonly", "shared", "precise", "buffer", "row_major", "case", 0 };
static const char *const sizes[] = { "lowp", "mediump", "highp", 0 };
static void put_name(Text *t, const Word *w) {
    const size_t gl = w->n > 3 && !memcmp(w->s, "GL_", 3) ? 3 : 0;   /* no macro may be called GL_ in there: GL_ES, GL_FRAGMENT_PRECISION_HIGH */
    if (gl) ADD(t, "XL_"); else if (one_of(w, taken)) ADD(t, "xl_");
    add(t, w->s + gl, w->n - gl);
}
const char *shader_name(const char *name, char *room) {
    Word w;
    const char *rest = next(name, &w);
    if (!one_of(&w, taken)) return name;
    snprintf(room, 100, "xl_%.*s%.60s", (int)w.n, w.s, rest);
    return room;
}

/* what the pixel shader reads: only that is passed on */
#define MOST 32
typedef struct { char name[64]; int at, size; } Passed;
typedef struct { Passed v[MOST]; int n, next; const char *wrong, *text; } Link;
static Passed *find(Link *l, const Word *w) {
    for (int k = 0; k < l->n; k++) if (is(w, l->v[k].name)) return &l->v[k];
    return 0;
}

static int number(const char *text, Word w) {                        /* 3, or a name that "#define" or "const int" gave to it; 0: neither */
    for (int depth = 0; depth < 8 && w.n; depth++) {
        if (isdigit((unsigned char)*w.s)) return atoi(w.s);
        Word a, b = { "", 0 }, c = { "", 0 }, found = { "", 0 };
        for (const char *s = text; *s && !found.n; b = c, c = a) {   /* the last three words */
            s = next(s, &a);
            if (!a.n || a.n != w.n || memcmp(a.s, w.s, w.n)) continue;
            if (is(&c, "define")) next(s, &found);
            else if (is(&c, "int") && is(&b, "const")) { Word equal; s = next(s, &equal); if (is(&equal, "=")) next(s, &found); }
        }
        w = found;
    }
    return 0;
}

static char *plain(const char *s) {                                  /* without comments, versions and extensions */
    char *r = malloc(strlen(s) + 2), *d = r;
    if (!r) return 0;
    for (int start = 1; *s;) {
        if (s[0] == '/' && s[1] == '/') { while (*s && *s != '\n') s++; continue; }
        if (s[0] == '/' && s[1] == '*') { const char *e = strstr(s + 2, "*/"); if (!e) break; for (; s < e + 2; s++) if (*s == '\n') *d++ = '\n'; *d++ = ' '; continue; }
        if (start && *s == '#') {
            Word w;
            next(s + 1, &w);
            if (is(&w, "version") || is(&w, "extension")) { while (*s && *s != '\n') s++; continue; }
        }
        if (*s == '\n') start = 1; else if (!isspace((unsigned char)*s)) start = 0;
        *d++ = *s++;
    }
    *d = 0;
    return r;
}

/* "varying lowp vec2 a, b[2];" -> one declaration for each, with its number */
static const char *passed(Text *t, Link *l, const char *s, int pixel) {
    Word size = { 0, 0 }, type, w;
    s = next(s, &type);
    if (one_of(&type, sizes)) { size = type; s = next(s, &type); }
    const int columns = is(&type, "mat2") ? 2 : is(&type, "mat3") ? 3 : is(&type, "mat4") ? 4 : 1;
    do {
        Word name, count = { "", 0 };
        s = next(s, &name);
        const char *after = next(s, &w);
        if (is(&w, "[")) { after = next(after, &count); after = next(after, &w); if (!is(&w, "]")) l->wrong = "the size of an array that is passed on"; after = next(after, &w); }
        s = after;
        if (!letter(name.n ? *name.s : 0) || (!is(&w, ",") && !is(&w, ";"))) { l->wrong = "a declaration of something passed on"; return s; }
        Passed *p = find(l, &name);
        if (!p && pixel && l->n < MOST && name.n < sizeof p->name) {
            int n = count.n ? number(l->text, count) : 1;
            if (n < 1) { l->wrong = "the size of an array that is passed on"; n = 1; }
            p = &l->v[l->n++];
            memcpy(p->name, name.s, name.n); p->name[name.n] = 0;
            p->at = l->next; l->next += p->size = n * columns;
        }
        if (p) { char at[60]; snprintf(at, sizeof at, "layout(location = %d) %s ", p->at, pixel ? "in" : "out"); ADD(t, at); }
        if (size.n) { add(t, size.s, size.n); ADD(t, " "); }
        add(t, type.s, type.n); ADD(t, " ");
        put_name(t, &name);
        if (count.n) { ADD(t, "["); put_name(t, &count); ADD(t, "]"); }
        ADD(t, "; ");
    } while (is(&w, ","));
    return s;
}

static char *rewrite(const char *from, Link *l, int pixel) {
    char *text = plain(from);
    if (!text) return 0;
    Text t = { 0, 0, 0, 0 };
    l->text = text;
    ADD(&t, "#version 130\n#extension GL_ARB_separate_shader_objects : enable\n#define XL_ES 1\n#define XL_FRAGMENT_PRECISION_HIGH 1\n");
    int mains = 0;
    for (const char *s = text; *s;) {
        if (!letter(*s)) { add(&t, s++, 1); continue; }
        Word w, name;
        s = next(s, &w);
        if (is(&w, "invariant")) {                                   /* "invariant varying ..." or "invariant a, b;": nothing to do about it here */
            const char *after = next(s, &name);
            if (is(&name, "varying")) continue;
            while (*after && *after != ';') after++;
            s = *after ? after + 1 : after;
        } else if (is(&w, "varying")) s = passed(&t, l, s, pixel);
        else if (!pixel && is(&w, "main")) { ADD(&t, "xl_main"); mains++; }
        else put_name(&t, &w);
    }
    if (!pixel) {
        if (!mains) l->wrong = "a vertex shader without main";
        ADD(&t, "\nuniform vec4 " SHADER_FLIP ";\nvoid main() { xl_main(); gl_Position.y *= " SHADER_FLIP ".x; }\n");
    }
    free(text);
    if (t.full) { free(t.s); return 0; }
    return t.s;
}
int shader_texts(const char *vertex, const char *pixel, char *out[2], const char **wrong) {
    Link l = { .n = 0 };
    out[1] = rewrite(pixel, &l, 1);                                  /* first the one that reads */
    out[0] = rewrite(vertex, &l, 0);
    *wrong = l.wrong;
    if (out[0] && out[1]) return 1;
    free(out[0]); free(out[1]);
    return 0;
}
