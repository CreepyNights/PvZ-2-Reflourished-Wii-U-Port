/* Java as native code sees it, without Java: classes are names, objects are ours, and each method the
 * guest calls is answered by a C function from a table (or, unanswered, by zero and a line in the log).
 * An object's handle is its address. */
#ifndef JNI_LAYER_H
#define JNI_LAYER_H
#include "host.h"
typedef struct JClass JClass;
typedef struct JObj JObj;
/* A call to an answer. Every value is 64 bits: floats and doubles as their bits, objects as handles. */
typedef struct { Ctx *c; JObj *self; const JClass *cls; const char *name; const uint64_t *arg; uint64_t ret; } JCall;
typedef struct { const char *cls, *name; void (*fn)(JCall *); } JAnswer;
#define JOBJ(v) PTR(JObj, (uint32_t)(v))

extern int jni_trace;                                            /* 1: every call is logged */
void jni_answers(const JAnswer *t, unsigned n);                  /* the last table added is asked first */
JClass *jni_class(const char *name, const char *super);          /* found or made; super: unless NULL */
uint64_t jni_env(void), jni_vm(void);

/* New objects belong to the running call, like JNI's local references; jni_keep makes one outlive it. */
JObj *jni_new(Ctx *c, const char *cls);
JObj *jni_string(Ctx *c, const char *utf8);
JObj *jni_buffer(Ctx *c, uint32_t at, uint32_t size);            /* a direct ByteBuffer */
JObj *jni_keep(JObj *o);
void jni_drop(JObj *o);
const char *jni_text(const JObj *o);                             /* a string's text; "" for anything else */
const char *jni_class_name(const JObj *o);
uint32_t jni_array(const JObj *o, char type, uint32_t *len);     /* guest address of its values; 0: not such an array */
uint32_t jni_buffer_at(const JObj *o, uint32_t *size);
uint64_t jni_get(JObj *o, const char *field);
void jni_set(JObj *o, const char *field, uint64_t v, int object);  /* object: the value is a handle, and is kept */
JObj *jni_class_object(const char *cls);
uint32_t jni_mark(Ctx *c);                                       /* for host code that makes many objects outside a call: */
void jni_release(Ctx *c, uint32_t mark);                         /* lets go of those made since the mark */
void jni_throw(Ctx *c, const char *cls, const char *message);

/* The guest's native methods */
uint32_t jni_native(const char *cls, const char *name);          /* guest address, or 0 */
int jni_run(Ctx *c, const char *cls, const char *name, JObj *self, int n, const uint64_t *arg, uint64_t *ret);  /* 0: there is none */
void jni_thread_end(uint32_t tls);
#endif
