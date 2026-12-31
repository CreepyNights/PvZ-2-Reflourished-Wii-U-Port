#include "jni.h"
#include <stdio.h>
#include <stdlib.h>

/* ---- objects */
typedef struct Field { struct Field *next; const char *name; uint64_t v; int object; } Field;
struct JObj {
    uint32_t magic, refs;
    JClass *cls;
    char kind;                                                   /* o object, c class, s string, a array, b buffer */
    char type;                                                   /* an array's elements: Z B C S I J F D, or L */
    uint32_t at, len;                                            /* array: guest memory, elements; buffer: where, size */
    char *text;                                                  /* string: UTF-8, except a NUL, which is C0 80 */
    JClass *of;                                                  /* class: which; array of objects: of what */
    Field *fields;
    uint32_t owner, depth;                                       /* monitor */
};
struct JClass { JClass *next, *super; const char *name; JObj self; };
typedef struct Method { struct Method *next; JClass *cls; const char *name, *sig; int is_static, args; char kind[33], ret; const JClass *last; void (*fn)(JCall *); int known; } Method;
typedef struct FieldId { struct FieldId *next; JClass *cls; const char *name, *sig; int is_static; } FieldId;
typedef struct Native { struct Native *next; JClass *cls; const char *name; uint32_t at; } Native;
#define MAGIC 0x4a4f424au
#define FOREVER 0x40000000u

int jni_trace;
#define SAY host_sayf

/* One lock for the lists, never held while an answer or the guest runs. */
#define LOCK() java_lock()
#define UNLOCK() java_unlock()

static uint32_t count(uint32_t *p, uint32_t by) {
    uint32_t v;
    do v = __atomic_load_n(p, __ATOMIC_RELAXED); while (!guest_cas32(p, v, v + by));
    return v + by;
}
static JObj *real(uint64_t h) { JObj *o = JOBJ(h); return o && !((uint32_t)h & 3) && o->magic == MAGIC ? o : 0; }
JObj *jni_keep(JObj *o) { if (o) count(&o->refs, 1); return o; }
void jni_drop(JObj *o) {
    if (!o || count(&o->refs, -1u)) return;
    if (o->kind == 'a' && o->type == 'L') for (uint32_t k = 0; k < o->len; k++) jni_drop(JOBJ(ldu64(o->at + 8 * k)));
    if (o->kind == 'a') guest_unblock(o->at);
    for (Field *f = o->fields, *n; f; f = n) { n = f->next; if (f->object) jni_drop(JOBJ(f->v)); free(f); }
    free(o->text);
    o->magic = 0;
    free(o);
}

/* ---- what each thread has: its local references and its pending exception */
#define ENV_AT 144                                               /* in the thread's block */
typedef struct { JObj **v; uint32_t n, room; JObj *thrown; } Env;
static Env *env_of(Ctx *c) {
    uint32_t *at = PTR(uint32_t, (uint32_t)c->tls + ENV_AT);
    if (!*at) *at = ADDR(calloc(1, sizeof(Env)));
    if (!*at) guest_stop("no memory left for Java");
    return PTR(Env, *at);
}
static void push(Env *e, JObj *o) {
    if (e->n == e->room) {
        e->room = e->room ? 2 * e->room : 64;
        if (!(e->v = realloc(e->v, e->room * sizeof *e->v))) guest_stop("no memory left for Java");
    }
    e->v[e->n++] = o;
}
static JObj *local(Ctx *c, JObj *o) { if (o) push(env_of(c), jni_keep(o)); return o; }
static void release(Env *e, uint32_t to) { while (e->n > to) jni_drop(e->v[--e->n]); }
JObj *jni_class_object(const char *cls) { return &jni_class(cls, 0)->self; }
uint32_t jni_mark(Ctx *c) { return env_of(c)->n; }
void jni_release(Ctx *c, uint32_t mark) { release(env_of(c), mark); }
void jni_thread_end(uint32_t tls) {
    uint32_t *at = PTR(uint32_t, tls + ENV_AT);
    if (!*at) return;
    Env *e = PTR(Env, *at);
    release(e, 0); jni_drop(e->thrown); free(e->v); free(e);
    *at = 0;
}

/* ---- classes */
static JClass *classes;
static char *copy(const char *s) { char *d = malloc(strlen(s) + 1); if (!d) guest_stop("no memory left for Java"); return strcpy(d, s); }
static JClass *class_at(const char *name) { JClass *k = classes; while (k && strcmp(k->name, name)) k = k->next; return k; }
JClass *jni_class(const char *name, const char *super) {
    JClass *up = strcmp(name, "java/lang/Object") ? jni_class(super ? super : "java/lang/Object", 0) : 0;
    JClass *meta = strcmp(name, "java/lang/Class") && strcmp(name, "java/lang/Object") ? jni_class("java/lang/Class", 0) : 0;
    LOCK();
    JClass *k = class_at(name);
    if (!k) {
        if (!(k = calloc(1, sizeof *k))) guest_stop("no memory left for Java");
        k->name = copy(name); k->super = up;
        k->self = (JObj){ .magic = MAGIC, .refs = FOREVER, .cls = meta ? meta : k, .kind = 'c', .of = k };
        k->next = classes; classes = k;
    } else if (super) k->super = up;
    UNLOCK();
    return k;
}
static int is_a(const JClass *k, const JClass *want) { for (; k; k = k->super) if (k == want) return 1; return 0; }

static JObj *make(const JClass *k, char kind) {
    JObj *o = calloc(1, sizeof *o);
    if (!o) guest_stop("no memory left for Java");
    o->magic = MAGIC; o->cls = (JClass *)k; o->kind = kind;
    return o;
}
JObj *jni_new(Ctx *c, const char *cls) { return local(c, make(jni_class(cls, 0), 'o')); }
JObj *jni_string(Ctx *c, const char *s) {
    if (!s) return 0;
    JObj *o = make(jni_class("java/lang/String", 0), 's');
    o->text = copy(s);
    return local(c, o);
}
JObj *jni_buffer(Ctx *c, uint32_t at, uint32_t size) {
    JObj *o = make(jni_class("java/nio/DirectByteBuffer", "java/nio/ByteBuffer"), 'b');
    o->at = at; o->len = size;
    return local(c, o);
}
const char *jni_text(const JObj *o) { return o && o->kind == 's' ? o->text : ""; }
const char *jni_class_name(const JObj *o) { return o ? o->cls->name : "null"; }
uint32_t jni_buffer_at(const JObj *o, uint32_t *size) { int ok = o && o->kind == 'b'; if (size) *size = ok ? o->len : 0; return ok ? o->at : 0; }
uint32_t jni_array(const JObj *o, char type, uint32_t *len) {
    int ok = o && o->kind == 'a' && o->type == type;
    if (len) *len = ok ? o->len : 0;
    return ok ? o->at : 0;
}
static uint32_t width(char t) { return t == 'Z' || t == 'B' ? 1 : t == 'C' || t == 'S' ? 2 : t == 'I' || t == 'F' ? 4 : 8; }
static JObj *array(char type, uint32_t len, JClass *of) {
    char name[300] = { '[', type, 0 };
    if (of) snprintf(name, sizeof name, of->name[0] == '[' ? "[%s" : "[L%s;", of->name);
    if (len > 0x10000000u / width(type)) return 0;
    uint32_t bytes = len * width(type) + 1, at = guest_block(bytes, 16);
    if (!at) return 0;
    memset(PTR(void, at), 0, bytes);
    JObj *o = make(jni_class(name, 0), 'a');
    o->type = type; o->len = len; o->of = of; o->at = at;
    return o;
}

/* ---- fields: made on first use; reading one nobody wrote gives zero */
static Field *field(JObj *o, const char *name, int add) {        /* with the lock */
    Field *f = o->fields;
    while (f && strcmp(f->name, name)) f = f->next;
    if (!f && add) {
        if (!(f = calloc(1, sizeof *f + strlen(name) + 1))) guest_stop("no memory left for Java");
        f->name = strcpy((char *)(f + 1), name); f->next = o->fields; o->fields = f;
    }
    return f;
}
uint64_t jni_get(JObj *o, const char *name) { LOCK(); Field *f = field(o, name, 0); uint64_t v = f ? f->v : 0; UNLOCK(); return v; }
void jni_set(JObj *o, const char *name, uint64_t v, int object) {
    if (object) jni_keep(JOBJ(v));
    LOCK();
    Field *f = field(o, name, 1), old = *f;
    f->v = v; f->object = object;
    UNLOCK();
    if (old.object) jni_drop(JOBJ(old.v));
}
void jni_throw(Ctx *c, const char *cls, const char *message) {
    Env *e = env_of(c);
    JObj *o = make(jni_class(cls, 0), 'o');
    jni_keep(o);
    if (message) { uint32_t mark = e->n; jni_set(o, "message", ADDR(jni_string(c, message)), 1); release(e, mark); }
    jni_drop(e->thrown);
    e->thrown = o;
}

/* ---- methods and their answers */
static struct { const JAnswer *t; unsigned n; } tables[8];
static unsigned table_count;
static Method *methods;
static FieldId *field_ids;
static Native *natives;
void jni_answers(const JAnswer *t, unsigned n) {
    if (table_count == 8) guest_stop("too many tables of Java answers");
    tables[table_count].t = t; tables[table_count++].n = n;
}
static void (*answer(const JClass *k, const char *name))(JCall *) {
    for (; k; k = k->super) for (unsigned t = table_count; t--;) for (unsigned i = 0; i < tables[t].n; i++)
        if (!strcmp(tables[t].t[i].name, name) && !strcmp(tables[t].t[i].cls, k->name)) return tables[t].t[i].fn;
    return 0;
}
static Method *method(JClass *k, const char *name, const char *sig, int is_static) {
    LOCK();
    Method *m = methods;
    while (m && !(m->cls == k && m->is_static == is_static && !strcmp(m->name, name) && !strcmp(m->sig, sig))) m = m->next;
    if (!m) {
        if (!(m = calloc(1, sizeof *m))) guest_stop("no memory left for Java");
        m->cls = k; m->name = copy(name); m->sig = copy(sig); m->is_static = is_static;
        const char *p = sig + (*sig == '(');
        while (*p && *p != ')') {
            char t = *p;
            while (*p == '[') { p++; t = 'L'; }
            if (*p == 'L') while (*p && *p != ';') p++;
            if (*p) p++;
            if (m->args == 32) guest_stop("a Java method with too many arguments");
            m->kind[m->args++] = t;
        }
        m->ret = *p == ')' ? p[1] == '[' ? 'L' : p[1] : 'V';
        m->next = methods; methods = m;
    }
    UNLOCK();
    return m;
}
static uint64_t shape(char t, uint64_t v) {                      /* as Java keeps it, whatever the upper bits held */
    switch (t) {
    case 'Z': case 'B': return t == 'Z' ? (v & 0xff) != 0 : (uint64_t)(int64_t)(int8_t)v;
    case 'C': return (uint16_t)v;
    case 'S': return (uint64_t)(int64_t)(int16_t)v;
    case 'I': return (uint64_t)(int64_t)(int32_t)v;
    case 'F': return (uint32_t)v;
    case 'L': return (uint32_t)v;
    }
    return v;
}
static uint64_t call(Ctx *c, JObj *self, JClass *k, Method *m, const uint64_t *arg, int exact) {
    if (!m) { SAY("Java: a call without a method"); return 0; }
    const JClass *from = self && !exact && self->kind != 'c' ? self->cls : k ? k : m->cls;
    if (m->last != from || !m->known) {                          /* two threads would write the same */
        void (*fn)(JCall *) = answer(from, m->name);
        if (!fn) fn = answer(m->cls, m->name);
        if (!fn && strcmp(m->name, "<init>")) SAY("Java: no answer for %s.%s%s", m->cls->name, m->name, m->sig);
        LOCK(); m->fn = fn; m->last = from; m->known = 1; UNLOCK();
    }
    LOCK(); void (*fn)(JCall *) = m->last == from ? m->fn : 0; int same = m->last == from; UNLOCK();
    if (!same) fn = answer(from, m->name);
    if (jni_trace) SAY("Java: %s.%s%s", from->name, m->name, m->sig);
    JCall j = { c, self, from, m->name, arg, 0 };
    Env *e = env_of(c);
    uint32_t mark = e->n;
    if (fn) fn(&j);
    if (m->ret != 'L') { release(e, mark); return shape(m->ret, j.ret); }
    JObj *r = jni_keep(JOBJ(j.ret));
    release(e, mark);
    if (r) push(e, r);
    return ADDR(r);
}

/* ---- the guest's native methods */
uint32_t jni_native(const char *cls, const char *name) {
    LOCK();
    Native *n = natives;
    while (n && (strcmp(n->cls->name, cls) || strcmp(n->name, name))) n = n->next;
    uint32_t at = n ? n->at : 0;
    UNLOCK();
    if (at) return at;
    char s[400] = "Java_"; uint32_t k = 5;                       /* or by the name it is exported with */
    for (const char *part = cls; part; part = part == cls ? name : 0) {
        for (const char *p = part; *p && k < sizeof s - 8; p++) {
            if (*p == '/') s[k++] = '_';
            else if (*p == '_') { s[k++] = '_'; s[k++] = '1'; }
            else if (*p == '$') { memcpy(s + k, "_00024", 6); k += 6; }
            else s[k++] = *p;
        }
        if (part == cls) s[k++] = '_';
    }
    s[k] = 0;
    return guest_symbol(0, s);
}
int jni_run(Ctx *c, const char *cls, const char *name, JObj *self, int n, const uint64_t *arg, uint64_t *ret) {
    uint32_t f = jni_native(cls, name);
    if (!f) return 0;
    if (n > 6) guest_stop("a native method with more than 6 arguments");
    uint64_t a[8] = { jni_env(), ADDR(self ? self : &jni_class(cls, 0)->self) };
    for (int k = 0; k < n; k++) a[2 + k] = arg[k];
    Env *e = env_of(c);
    uint32_t mark = e->n;
    if (jni_trace) SAY("Java: native %s.%s", cls, name);
    uint64_t r = guest_apply(c, f, n + 2, a);
    release(e, mark);
    if (e->thrown) {
        SAY("Java: %s.%s left an exception: %s: %s", cls, name, e->thrown->cls->name, jni_text(JOBJ(jni_get(e->thrown, "message"))));
        jni_drop(e->thrown); e->thrown = 0;
    }
    if (ret) *ret = r;
    return 1;
}

/* ---- text: ours is UTF-8, Java's is UTF-16 */
static uint32_t text_get(const char **p) {                       /* the next character */
    const uint8_t *s = (const uint8_t *)*p;
    uint32_t n = s[0] < 0x80 ? 1 : s[0] < 0xe0 ? 2 : s[0] < 0xf0 ? 3 : 4, u = n == 1 ? s[0] : s[0] & (0x7fu >> n), k = 1;
    for (; k < n && (s[k] & 0xc0) == 0x80; k++) u = u << 6 | (s[k] & 63);
    *p += k;
    return u;
}
static uint32_t units(const char *s) { uint32_t n = 0; while (*s) n += text_get(&s) > 0xffff ? 2 : 1; return n; }
static void unpack(const char *s, uint32_t from, uint32_t n, uint32_t to) {   /* units [from, from + n) into guest memory */
    for (uint32_t k = 0; *s && k < from + n;) {
        uint32_t u = text_get(&s), pair[2] = { u, 0 }, w = 1;
        if (u > 0xffff) { pair[0] = 0xd800 + ((u - 0x10000) >> 10); pair[1] = 0xdc00 + ((u - 0x10000) & 1023); w = 2; }
        for (uint32_t i = 0; i < w; i++, k++) if (k >= from && k < from + n) stu16(to + 2 * (k - from), (uint16_t)pair[i]);
    }
}
static JObj *pack(Ctx *c, uint32_t at, uint32_t n) {
    JObj *o = make(jni_class("java/lang/String", 0), 's');
    if (!(o->text = malloc(3 * (size_t)n + 1))) guest_stop("no memory left for Java");
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t u = ldu16(at + 2 * i), v = i + 1 < n ? ldu16(at + 2 * i + 2) : 0;
        if (u >> 10 == 0x36 && v >> 10 == 0x37) { u = 0x10000 + ((u & 1023) << 10 | (v & 1023)); i++; }
        if (u) k += utf8_put(o->text + k, u); else { o->text[k++] = (char)0xc0; o->text[k++] = (char)0x80; }
    }
    o->text[k] = 0;
    return local(c, o);
}
static JObj *clean(Ctx *c, const char *s) {                      /* two halves of a pair, three bytes each, are one character */
    JObj *o = jni_string(c, s);
    if (!o || !strchr(s, 0xed)) return o;
    uint32_t n = units(s), t = guest_block(2 * n + 2, 16);
    if (!t) return o;
    unpack(s, 0, n, t);
    o = pack(c, t, n);
    guest_unblock(t);
    return o;
}

/* ---- the table of functions the guest calls through JNIEnv. x0 is the JNIEnv. */
#define O(n) real(c->x[n])
#define CLS(n) class_arg(c, n)
#define J(name) static void j_##name(Ctx *c)
static JClass *class_arg(Ctx *c, int n) {
    JObj *o = O(n);
    if (!o || o->kind != 'c') { SAY("Java: a class was expected"); return jni_class("java/lang/Object", 0); }
    return o->of;
}
J(GetVersion) { RET(0x10006); }
J(FindClass) { if (jni_trace) SAY("Java: class %s", S(1)); RETP(local(c, &jni_class(S(1), 0)->self)); }
J(GetSuperclass) { JClass *k = CLS(1)->super; RETP(k ? local(c, &k->self) : 0); }
J(IsAssignableFrom) { RET(is_a(CLS(1), CLS(2))); }
J(Throw) { JObj *o = O(1); Env *e = env_of(c); jni_keep(o); jni_drop(e->thrown); e->thrown = o; RET(0); }
J(ThrowNew) { jni_throw(c, CLS(1)->name, X(2) ? S(2) : 0); RET(0); }
J(ExceptionOccurred) { RETP(local(c, env_of(c)->thrown)); }
J(ExceptionDescribe) { JObj *o = env_of(c)->thrown; if (o) SAY("Java: exception %s: %s", o->cls->name, jni_text(JOBJ(jni_get(o, "message")))); }
J(ExceptionClear) { Env *e = env_of(c); JObj *o = e->thrown; e->thrown = 0; jni_drop(o); }
J(ExceptionCheck) { RET(env_of(c)->thrown != 0); }
J(FatalError) { SAY("Java: fatal error: %s", S(1)); guest_stop("the guest called FatalError"); }
J(PushLocalFrame) { push(env_of(c), 0); RET(0); }
J(PopLocalFrame) {
    Env *e = env_of(c);
    JObj *o = jni_keep(O(1));
    while (e->n && e->v[e->n - 1]) jni_drop(e->v[--e->n]);
    if (e->n) e->n--;
    if (o) push(e, o);
    RETP(o);
}
J(NewGlobalRef) { RETP(jni_keep(O(1))); }
J(DeleteGlobalRef) { jni_drop(O(1)); }
J(NewLocalRef) { RETP(local(c, O(1))); }
J(DeleteLocalRef) {
    Env *e = env_of(c);
    JObj *o = O(1);
    for (uint32_t k = e->n; o && k--;) if (e->v[k] == o) {
        memmove(e->v + k, e->v + k + 1, (--e->n - k) * sizeof *e->v);
        jni_drop(o);
        return;
    }
}
J(IsSameObject) { RET(X(1) == X(2)); }
J(EnsureLocalCapacity) { RET(0); }
J(AllocObject) { RETP(local(c, make(CLS(1), 'o'))); }
J(GetObjectClass) { JObj *o = O(1); RETP(o ? local(c, &o->cls->self) : 0); }
J(IsInstanceOf) { JObj *o = O(1); RET(!o || is_a(o->cls, CLS(2))); }
J(GetObjectRefType) { RET(O(1) ? 1 : 0); }
J(GetMethodID) { RETP(method(CLS(1), S(2), S(3), 0)); }
J(GetStaticMethodID) { RETP(method(CLS(1), S(2), S(3), 1)); }
J(MonitorEnter) {
    JObj *o = O(1);
    uint32_t me = (uint32_t)c->tls;
    if (o && __atomic_load_n(&o->owner, __ATOMIC_RELAXED) != me) { for (unsigned n = 0; !guest_cas32(&o->owner, 0, me);) host_relax(++n); __atomic_thread_fence(__ATOMIC_SEQ_CST); }
    if (o) o->depth++;
    RETI(o ? 0 : -1);
}
J(MonitorExit) {
    JObj *o = O(1);
    int ok = o && o->owner == (uint32_t)c->tls;
    if (ok && !--o->depth) __atomic_store_n(&o->owner, 0, __ATOMIC_SEQ_CST);
    RETI(ok ? 0 : -1);
}
J(DefineClass) { SAY("Java: DefineClass %s", X(1) ? S(1) : "?"); RET(0); }
J(unknown) { guest_stop("a JNI function that is not known"); (void)c; }

/* Call<type>Method, ...V and ...A; the arguments come from registers and stack, a va_list or an array */
static void gather(Ctx *c, Method *m, int how, int named, uint64_t *v) {
    Args a = how == 1 ? args_list(X(named)) : args_call(c, named);
    uint32_t at = how == 2 ? X(named) : 0;
    for (int k = 0; m && k < m->args; k++) {
        char t = m->kind[k];
        uint64_t r = how == 2 ? ldu64(at + 8 * (uint32_t)k) : t == 'F' ? f2bits32((float)arg_double(&a)) : t == 'D' ? f2bits64(arg_double(&a)) : arg_int(&a);
        v[k] = shape(t, r);
    }
}
static void invoke(Ctx *c, int how, int mode) {                  /* mode 0: virtual, 1: the class says which, 2: static */
    uint64_t v[32];
    Method *m = PTR(Method, X(mode == 1 ? 3 : 2));
    JObj *self = O(1);
    gather(c, m, how, mode == 1 ? 4 : 3, v);
    if (mode != 2 && !self) { jni_throw(c, "java/lang/NullPointerException", m ? m->name : 0); c->x[0] = 0; c->f[0].q[0] = c->f[0].q[1] = 0; return; }
    uint64_t r = call(c, mode == 2 ? 0 : self, mode == 0 ? 0 : CLS(mode == 2 ? 1 : 2), m, v, mode == 1);
    if (m && (m->ret == 'F' || m->ret == 'D')) { c->f[0].q[1] = 0; c->f[0].raw = r; } else RET(r);
}
J(Call) { invoke(c, 0, 0); } J(CallV) { invoke(c, 1, 0); } J(CallA) { invoke(c, 2, 0); }
J(Exact) { invoke(c, 0, 1); } J(ExactV) { invoke(c, 1, 1); } J(ExactA) { invoke(c, 2, 1); }
J(Static) { invoke(c, 0, 2); } J(StaticV) { invoke(c, 1, 2); } J(StaticA) { invoke(c, 2, 2); }
static void create(Ctx *c, int how) {
    uint64_t v[32];
    Method *m = PTR(Method, X(2));
    gather(c, m, how, 3, v);
    JObj *o = local(c, make(CLS(1), 'o'));
    call(c, o, 0, m, v, 0);
    RETP(env_of(c)->thrown ? 0 : o);
}
J(NewObject) { create(c, 0); } J(NewObjectV) { create(c, 1); } J(NewObjectA) { create(c, 2); }

static void field_id(Ctx *c, int is_static) {
    JClass *k = CLS(1);
    const char *name = S(2), *sig = S(3);
    LOCK();
    FieldId *f = field_ids;
    while (f && !(f->cls == k && f->is_static == is_static && !strcmp(f->name, name))) f = f->next;
    if (!f && (f = calloc(1, sizeof *f))) { *f = (FieldId){ field_ids, k, copy(name), copy(sig), is_static }; field_ids = f; }
    UNLOCK();
    if (jni_trace) SAY("Java: field %s.%s %s", k->name, name, sig);
    RETP(f);
}
J(GetFieldID) { field_id(c, 0); }
J(GetStaticFieldID) { field_id(c, 1); }
static JObj *owner(Ctx *c, FieldId *f) { return f->is_static ? &f->cls->self : O(1); }
J(GetField) {
    FieldId *f = PTR(FieldId, X(2));
    JObj *o = owner(c, f);
    char t = f->sig[0] == '[' ? 'L' : f->sig[0];
    uint64_t v = o ? shape(t, jni_get(o, f->name)) : 0;
    if (t == 'F' || t == 'D') { c->f[0].q[1] = 0; c->f[0].raw = v; }
    else if (t == 'L') RETP(local(c, JOBJ(v)));
    else RET(v);
}
J(SetField) {
    FieldId *f = PTR(FieldId, X(2));
    JObj *o = owner(c, f);
    char t = f->sig[0] == '[' ? 'L' : f->sig[0];
    if (o) jni_set(o, f->name, shape(t, t == 'F' || t == 'D' ? c->f[0].raw : c->x[3]), t == 'L');
}

J(NewString) { RETP(pack(c, X(1), X(2))); }
J(NewStringUTF) { RETP(X(1) ? clean(c, S(1)) : 0); }
J(GetStringLength) { RET(units(jni_text(O(1)))); }
J(GetStringUTFLength) { RET(strlen(jni_text(O(1)))); }
static void copied(uint32_t at) { if (at) PTR(uint8_t, at)[0] = 1; }
J(GetStringUTFChars) {
    const char *s = jni_text(O(1));
    uint32_t n = (uint32_t)strlen(s) + 1, d = guest_block(n, 16);
    if (d) memcpy(PTR(void, d), s, n);
    copied(X(2)); RET(d);
}
J(GetStringChars) {
    const char *s = jni_text(O(1));
    uint32_t n = units(s), d = guest_block(2 * n + 2, 16);
    if (d) { unpack(s, 0, n, d); stu16(d + 2 * n, 0); }
    copied(X(2)); RET(d);
}
J(ReleaseString) { guest_unblock(X(2)); }
static int outside(Ctx *c, uint32_t len, const char *what) {     /* start and count in x2, x3 */
    int32_t from = (int32_t)X(2), n = (int32_t)X(3);
    if (from >= 0 && n >= 0 && (uint64_t)(uint32_t)from + (uint32_t)n <= len) return 0;
    jni_throw(c, what, 0);
    return 1;
}
J(GetStringRegion) { const char *s = jni_text(O(1)); if (!outside(c, units(s), "java/lang/StringIndexOutOfBoundsException")) unpack(s, X(2), X(3), X(4)); }
J(GetStringUTFRegion) {
    const char *s = jni_text(O(1));
    if (outside(c, units(s), "java/lang/StringIndexOutOfBoundsException")) return;
    uint32_t k = 0;
    while (k < X(2)) k += text_get(&s) > 0xffff ? 2 : 1;
    const char *e = s;
    while (k < X(2) + X(3)) k += text_get(&e) > 0xffff ? 2 : 1;
    memcpy(P(4), s, (size_t)(e - s));
    PTR(char, X(4))[e - s] = 0;
}

J(GetArrayLength) { JObj *o = O(1); RET(o && o->kind == 'a' ? o->len : 0); }
static void new_array(Ctx *c, char type, JClass *of, JObj *fill) {
    if ((int32_t)X(1) < 0) { jni_throw(c, "java/lang/NegativeArraySizeException", 0); RET(0); return; }
    JObj *o = array(type, X(1), of);
    if (!o) { jni_throw(c, "java/lang/OutOfMemoryError", 0); RET(0); return; }
    if (fill) for (uint32_t k = 0; k < o->len; k++) stu64(o->at + 8 * k, ADDR(jni_keep(fill)));
    RETP(local(c, o));
}
J(NewObjectArray) { new_array(c, 'L', CLS(2), O(3)); }
#define NEW(name, t) J(New##name##Array) { new_array(c, t, 0, 0); }
NEW(Boolean, 'Z') NEW(Byte, 'B') NEW(Char, 'C') NEW(Short, 'S') NEW(Int, 'I') NEW(Long, 'J') NEW(Float, 'F') NEW(Double, 'D')
static uint32_t slot(Ctx *c) {
    JObj *o = O(1);
    if (o && o->kind == 'a' && o->type == 'L' && X(2) < o->len) return o->at + 8 * X(2);
    jni_throw(c, "java/lang/ArrayIndexOutOfBoundsException", 0);
    return 0;
}
J(GetObjectArrayElement) { uint32_t a = slot(c); LOCK(); JObj *o = a ? jni_keep(JOBJ(ldu64(a))) : 0; UNLOCK(); if (o) push(env_of(c), o); RETP(o); }
J(SetObjectArrayElement) {
    uint32_t a = slot(c);
    if (!a) return;
    JObj *o = jni_keep(O(3));
    LOCK(); JObj *old = JOBJ(ldu64(a)); stu64(a, ADDR(o)); UNLOCK();
    jni_drop(old);
}
/* the guest works on the array itself, so giving it back is nothing */
J(GetElements) { JObj *o = O(1); if (X(2)) PTR(uint8_t, X(2))[0] = 0; RET(o && o->kind == 'a' ? o->at : 0); }
J(ReleaseElements) { (void)c; }
static void region(Ctx *c, int in) {
    JObj *o = O(1);
    if (!o || o->kind != 'a' || outside(c, o->len, "java/lang/ArrayIndexOutOfBoundsException")) return;
    uint32_t w = width(o->type), at = o->at + X(2) * w, n = X(3) * w;
    if (in) memmove(PTR(void, at), P(4), n); else memmove(P(4), PTR(void, at), n);
}
J(GetRegion) { region(c, 0); }
J(SetRegion) { region(c, 1); }

J(RegisterNatives) {
    JClass *k = CLS(1);
    for (uint32_t i = 0; i < X(3); i++) {                        /* { name, signature, function } */
        uint32_t m = X(2) + 24 * i;
        const char *name = PTR(char, ldu32(m));
        LOCK();
        Native *n = natives;
        while (n && (n->cls != k || strcmp(n->name, name))) n = n->next;
        if (!n && (n = calloc(1, sizeof *n))) { n->cls = k; n->name = copy(name); n->next = natives; natives = n; }
        if (n) n->at = ldu32(m + 16);
        UNLOCK();
        if (jni_trace) SAY("Java: native %s.%s%s", k->name, name, PTR(char, ldu32(m + 8)));
    }
    RET(0);
}
J(UnregisterNatives) { JClass *k = CLS(1); LOCK(); for (Native *n = natives; n; n = n->next) if (n->cls == k) n->at = 0; UNLOCK(); RET(0); }
J(NewDirectByteBuffer) { RETP(jni_buffer(c, X(1), X(2))); }
J(GetDirectBufferAddress) { RET(jni_buffer_at(O(1), 0)); }
J(GetDirectBufferCapacity) { JObj *o = O(1); uint32_t n; RETL(jni_buffer_at(o, &n) ? (int64_t)n : -1); }

static uint32_t env, vm;
J(GetJavaVM) { stu64(X(1), vm); RET(0); }
J(GetEnv) { stu64(X(1), env); RET(0); }                          /* every thread is attached from the start */
J(Attach) { stu64(X(1), env); RET(0); }
J(Detach) { jni_thread_end((uint32_t)c->tls); RET(0); }
J(DestroyVM) { RETI(-1); }

#define X3(f) j_##f, j_##f##V, j_##f##A
#define X10(f) X3(f), X3(f), X3(f), X3(f), X3(f), X3(f), X3(f), X3(f), X3(f), X3(f)
#define N8(f) f, f, f, f, f, f, f, f
#define NONE j_unknown
static void (*const table[233])(Ctx *) = {
    NONE, NONE, NONE, NONE, j_GetVersion, j_DefineClass, j_FindClass, NONE, NONE, NONE, j_GetSuperclass, j_IsAssignableFrom, NONE,
    j_Throw, j_ThrowNew, j_ExceptionOccurred, j_ExceptionDescribe, j_ExceptionClear, j_FatalError, j_PushLocalFrame, j_PopLocalFrame,
    j_NewGlobalRef, j_DeleteGlobalRef, j_DeleteLocalRef, j_IsSameObject, j_NewLocalRef, j_EnsureLocalCapacity, j_AllocObject,
    X3(NewObject), j_GetObjectClass, j_IsInstanceOf, j_GetMethodID, X10(Call), X10(Exact),
    j_GetFieldID, N8(j_GetField), j_GetField, N8(j_SetField), j_SetField, j_GetStaticMethodID, X10(Static),
    j_GetStaticFieldID, N8(j_GetField), j_GetField, N8(j_SetField), j_SetField,
    j_NewString, j_GetStringLength, j_GetStringChars, j_ReleaseString, j_NewStringUTF, j_GetStringUTFLength, j_GetStringUTFChars, j_ReleaseString,
    j_GetArrayLength, j_NewObjectArray, j_GetObjectArrayElement, j_SetObjectArrayElement,
    j_NewBooleanArray, j_NewByteArray, j_NewCharArray, j_NewShortArray, j_NewIntArray, j_NewLongArray, j_NewFloatArray, j_NewDoubleArray,
    N8(j_GetElements), N8(j_ReleaseElements), N8(j_GetRegion), N8(j_SetRegion),
    j_RegisterNatives, j_UnregisterNatives, j_MonitorEnter, j_MonitorExit, j_GetJavaVM, j_GetStringRegion, j_GetStringUTFRegion,
    j_GetElements, j_ReleaseElements, j_GetStringChars, j_ReleaseString, j_NewGlobalRef, j_DeleteGlobalRef, j_ExceptionCheck,
    j_NewDirectByteBuffer, j_GetDirectBufferAddress, j_GetDirectBufferCapacity, j_GetObjectRefType,
};
static void (*const vm_table[8])(Ctx *) = { NONE, NONE, NONE, j_DestroyVM, j_Attach, j_Detach, j_GetEnv, j_Attach };
static uint32_t object(void (*const *t)(Ctx *), uint32_t n) {    /* a pointer to a table of functions, both guest's */
    uint32_t p = guest_alloc(16 + 8 * n);
    if (!p) guest_stop("no memory left for Java");
    stu64(p, p + 16);
    for (uint32_t k = 0; k < n; k++) stu64(p + 16 + 8 * k, guest_export(t[k]));
    return p;
}

/* ---- the few of Java's own classes that native code tends to use */
#define A(name) static void a_##name(JCall *j)
#define ARG(n) JOBJ(j->arg[n])
A(getClass) { j->ret = ADDR(&j->self->cls->self); }
A(loader) { j->ret = ADDR(jni_new(j->c, "java/lang/ClassLoader")); }
A(load_class) {                                                  /* its names have dots */
    char *s = copy(jni_text(ARG(0)));
    for (char *p = s; *p; p++) if (*p == '.') *p = '/';
    j->ret = *s ? ADDR(jni_class_object(s)) : 0;
    free(s);
}
A(same) { j->ret = j->self == ARG(0); }
A(hash) { j->ret = ADDR(j->self) >> 4; }
A(class_name) {
    char *s = copy(j->self->of->name);
    for (char *p = s; *p; p++) if (*p == '/') *p = '.';
    j->ret = ADDR(jni_string(j->c, s));
    free(s);
}
A(message) { j->ret = jni_get(j->self, "message"); }
A(throwable) { if (j->arg && ARG(0) && real(j->arg[0]) && ARG(0)->kind == 's') jni_set(j->self, "message", j->arg[0], 1); }
A(self) { j->ret = ADDR(j->self); }
A(string_length) { j->ret = units(jni_text(j->self)); }
A(string_equals) { JObj *o = ARG(0); j->ret = o && o->kind == 's' && !strcmp(o->text, jni_text(j->self)); }
/* boxes: the number is kept as Java's widest of its kind */
A(box) { jni_set(j->self, "value", j->arg[0], 0); }
static const struct { const char *cls; char t; } boxes[] = {
    { "java/lang/Integer", 'I' }, { "java/lang/Long", 'J' }, { "java/lang/Boolean", 'Z' }, { "java/lang/Float", 'F' }, { "java/lang/Double", 'D' }, { "java/lang/Short", 'S' }, { "java/lang/Byte", 'B' }, { "java/lang/Character", 'C' } };
static char box_type(const JObj *o) { for (unsigned k = 0; o && k < 8; k++) if (!strcmp(boxes[k].cls, o->cls->name)) return boxes[k].t; return 0; }
A(value_of) { JObj *o = jni_new(j->c, j->cls->name); jni_set(o, "value", j->arg[0], 0); j->ret = ADDR(o); }
static double number(JObj *o) {
    uint64_t v = jni_get(o, "value");
    char t = box_type(o);
    return t == 'F' ? bits2f32((uint32_t)v) : t == 'D' ? bits2f64(v) : (double)(int64_t)v;
}
A(int_value) {
    char t = box_type(j->self);
    uint64_t v = jni_get(j->self, "value");
    if (t == 'F' || t == 'D') {                                  /* towards zero, held at the ends, as Java does */
        double d = number(j->self), top = j->name[0] == 'l' ? 9223372036854775808.0 : 2147483648.0;
        v = d != d ? 0 : d >= top ? (top > 1e10 ? 0x7fffffffffffffffull : 0x7fffffffull) : d < -top ? (top > 1e10 ? 1ull << 63 : 0xffffffff80000000ull) : (uint64_t)(int64_t)d;
    }
    j->ret = v;
}
A(float_value) { char t = box_type(j->self); j->ret = t == 'F' ? jni_get(j->self, "value") : f2bits32(t == 'D' ? (float)number(j->self) : (float)(int64_t)jni_get(j->self, "value")); }
A(double_value) { j->ret = f2bits64(number(j->self)); }
A(box_equals) { JObj *o = ARG(0); j->ret = o && o->cls == j->self->cls && jni_get(o, "value") == jni_get(j->self, "value"); }

/* lists and maps: a pair of arrays, searched in order; the ones that come here are small */
static int equal(const JObj *a, const JObj *b) {
    if (a == b) return 1;
    if (!a || !b || a->cls != b->cls) return 0;
    if (a->kind == 's') return !strcmp(a->text, b->text);
    return box_type(a) && jni_get((JObj *)a, "value") == jni_get((JObj *)b, "value");
}
/* the object's "items" field holds an array [key, value, key, value...] */
static JObj *items(JObj *o) { return JOBJ(jni_get(o, "items")); }
static void put_items(JObj *o, JObj *a) { jni_set(o, "items", ADDR(a), 1); jni_drop(a); }
static JObj *resized(JObj *old, uint32_t n, uint32_t skip, uint32_t gone) {     /* without `gone` entries at `skip` */
    JObj *a = jni_keep(array('L', n, jni_class("java/lang/Object", 0)));
    if (!a) guest_stop("no memory left for Java");
    for (uint32_t k = 0, i = 0; old && k < old->len && i < n; k++) if (k < skip || k >= skip + gone) stu64(a->at + 8 * i++, ADDR(jni_keep(JOBJ(ldu64(old->at + 8 * k)))));
    return a;
}
#define ITEM(a, k) JOBJ(ldu64((a)->at + 8 * (k)))
static void set_item(JObj *a, uint32_t k, JObj *o) { JObj *old = ITEM(a, k); stu64(a->at + 8 * k, ADDR(jni_keep(o))); jni_drop(old); }
static int find_key(JObj *a, const JObj *key) { for (uint32_t k = 0; a && k < a->len; k += 2) if (equal(ITEM(a, k), key)) return (int)k; return -1; }
A(map_put) {
    JObj *a = items(j->self);
    int k = find_key(a, ARG(0));
    if (k >= 0) { j->ret = ADDR(local(j->c, ITEM(a, (uint32_t)k + 1))); set_item(a, (uint32_t)k + 1, ARG(1)); return; }
    uint32_t n = a ? a->len : 0;
    a = resized(a, n + 2, 0, 0);
    set_item(a, n, ARG(0)); set_item(a, n + 1, ARG(1));
    put_items(j->self, a);
}
A(map_get) { JObj *a = items(j->self); int k = find_key(a, ARG(0)); j->ret = k < 0 ? 0 : ADDR(ITEM(a, (uint32_t)k + 1)); }
A(map_has) { j->ret = find_key(items(j->self), ARG(0)) >= 0; }
A(map_size) { JObj *a = items(j->self); j->ret = a ? a->len / 2 : 0; }
A(map_remove) {
    JObj *a = items(j->self);
    int k = find_key(a, ARG(0));
    if (k < 0) return;
    j->ret = ADDR(local(j->c, ITEM(a, (uint32_t)k + 1)));
    put_items(j->self, resized(a, a->len - 2, (uint32_t)k, 2));
}
A(empty) { JObj *a = items(j->self); j->ret = !a || !a->len; }
A(clear) { jni_set(j->self, "items", 0, 0); }
A(map_keys) {
    JObj *a = items(j->self), *o = jni_new(j->c, "java/util/ArrayList");
    uint32_t n = a ? a->len / 2 : 0, pick = j->name[0] == 'v', entries = j->name[0] == 'e';
    JObj *l = jni_keep(array('L', n, jni_class("java/lang/Object", 0)));
    for (uint32_t k = 0; l && k < n; k++) {
        JObj *v = entries ? jni_new(j->c, "java/util/Map$Entry") : ITEM(a, 2 * k + pick);
        if (entries) { jni_set(v, "key", ADDR(ITEM(a, 2 * k)), 1); jni_set(v, "value", ADDR(ITEM(a, 2 * k + 1)), 1); }
        set_item(l, k, v);
    }
    put_items(o, l);
    j->ret = ADDR(o);
}
A(entry_key) { j->ret = jni_get(j->self, "key"); }
A(entry_value) { j->ret = jni_get(j->self, "value"); }
A(list_add) { JObj *a = items(j->self); uint32_t n = a ? a->len : 0; a = resized(a, n + 1, 0, 0); set_item(a, n, ARG(0)); put_items(j->self, a); j->ret = 1; }
A(list_get) {
    JObj *a = items(j->self);
    if (a && (uint32_t)j->arg[0] < a->len) j->ret = ADDR(ITEM(a, (uint32_t)j->arg[0])); else jni_throw(j->c, "java/lang/IndexOutOfBoundsException", 0);
}
A(list_size) { JObj *a = items(j->self); j->ret = a ? a->len : 0; }
A(iterator) { JObj *o = jni_new(j->c, "java/util/Iterator"); jni_set(o, "items", ADDR(items(j->self)), 1); j->ret = ADDR(o); }
A(has_next) { JObj *a = items(j->self); j->ret = a && jni_get(j->self, "at") < a->len; }
A(next) {
    JObj *a = items(j->self);
    uint64_t k = jni_get(j->self, "at");
    if (!a || k >= a->len) { jni_throw(j->c, "java/util/NoSuchElementException", 0); return; }
    jni_set(j->self, "at", k + 1, 0);
    j->ret = ADDR(ITEM(a, (uint32_t)k));
}
#define BOX(cls) { cls, "<init>", a_box }, { cls, "valueOf", a_value_of }, { cls, "equals", a_box_equals }, \
    { cls, "intValue", a_int_value }, { cls, "longValue", a_int_value }, { cls, "shortValue", a_int_value }, { cls, "byteValue", a_int_value }, \
    { cls, "booleanValue", a_int_value }, { cls, "charValue", a_int_value }, { cls, "floatValue", a_float_value }, { cls, "doubleValue", a_double_value }
static const JAnswer basics[] = {
    { "java/lang/Object", "getClass", a_getClass }, { "java/lang/Object", "equals", a_same }, { "java/lang/Object", "hashCode", a_hash },
    { "java/lang/Class", "getName", a_class_name }, { "java/lang/Class", "getClassLoader", a_loader }, { "java/lang/Class", "forName", a_load_class },
    { "java/lang/ClassLoader", "loadClass", a_load_class }, { "java/lang/ClassLoader", "findClass", a_load_class },
    { "android/content/Context", "getClassLoader", a_loader },
    { "java/lang/Throwable", "getMessage", a_message }, { "java/lang/Throwable", "getLocalizedMessage", a_message }, { "java/lang/Throwable", "<init>", a_throwable },
    { "java/lang/String", "toString", a_self }, { "java/lang/String", "length", a_string_length }, { "java/lang/String", "equals", a_string_equals },
    BOX("java/lang/Integer"), BOX("java/lang/Long"), BOX("java/lang/Boolean"), BOX("java/lang/Float"), BOX("java/lang/Double"), BOX("java/lang/Short"), BOX("java/lang/Byte"), BOX("java/lang/Character"),
    { "java/util/Map", "put", a_map_put }, { "java/util/Map", "get", a_map_get }, { "java/util/Map", "containsKey", a_map_has }, { "java/util/Map", "size", a_map_size },
    { "java/util/Map", "remove", a_map_remove }, { "java/util/Map", "isEmpty", a_empty }, { "java/util/Map", "clear", a_clear },
    { "java/util/Map", "keySet", a_map_keys }, { "java/util/Map", "values", a_map_keys }, { "java/util/Map", "entrySet", a_map_keys },
    { "java/util/Map$Entry", "getKey", a_entry_key }, { "java/util/Map$Entry", "getValue", a_entry_value },
    { "java/util/Collection", "add", a_list_add }, { "java/util/Collection", "get", a_list_get }, { "java/util/Collection", "size", a_list_size },
    { "java/util/Collection", "isEmpty", a_empty }, { "java/util/Collection", "clear", a_clear }, { "java/util/Collection", "iterator", a_iterator },
    { "java/util/Iterator", "hasNext", a_has_next }, { "java/util/Iterator", "next", a_next },
};
static void start(void) {
    if (env) return;
    static const char *const family[][2] = {
        { "java/lang/Exception", "java/lang/Throwable" }, { "java/lang/RuntimeException", "java/lang/Exception" }, { "java/lang/Error", "java/lang/Throwable" },
        { "java/lang/NullPointerException", "java/lang/RuntimeException" }, { "java/lang/IllegalStateException", "java/lang/RuntimeException" }, { "java/lang/IllegalArgumentException", "java/lang/RuntimeException" },
        { "java/lang/IndexOutOfBoundsException", "java/lang/RuntimeException" }, { "java/lang/ArrayIndexOutOfBoundsException", "java/lang/IndexOutOfBoundsException" },
        { "java/lang/StringIndexOutOfBoundsException", "java/lang/IndexOutOfBoundsException" }, { "java/lang/NegativeArraySizeException", "java/lang/RuntimeException" },
        { "java/lang/OutOfMemoryError", "java/lang/Error" }, { "java/util/NoSuchElementException", "java/lang/RuntimeException" }, { "java/io/IOException", "java/lang/Exception" },
        { "java/util/HashMap", "java/util/Map" }, { "java/util/LinkedHashMap", "java/util/HashMap" }, { "java/util/List", "java/util/Collection" }, { "java/util/Set", "java/util/Collection" }, { "java/util/ArrayList", "java/util/List" },
    };
    for (unsigned k = 0; k < sizeof family / sizeof *family; k++) jni_class(family[k][0], family[k][1]);
    memmove(tables + 1, tables, table_count * sizeof *tables); table_count++;
    tables[0].t = basics; tables[0].n = sizeof basics / sizeof *basics;
    vm = object(vm_table, 8);
    env = object(table, 233);
}
uint64_t jni_env(void) { start(); return env; }
uint64_t jni_vm(void) { start(); return vm; }
