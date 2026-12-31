/* The Java layer against a real Java: this same code runs in a JVM (compiled for this PC) and recompiled
 * from ARM64 with runtime/jni.c. Uses no C library. */
#include <jni.h>
#define E (*e)->
static char out[16384];
static int at;
static void put(const char *s) { while (*s && at < (int)sizeof out - 1) out[at++] = *s++; }
static void hex(unsigned long long v) { char b[17]; int k = 16; b[16] = 0; do b[--k] = "0123456789abcdef"[v & 15]; while (v >>= 4); put(b + k); }
static void num(const char *what, long long v) { put(what); put(" "); if (v < 0) put("-"); hex(v < 0 ? -(unsigned long long)v : (unsigned long long)v); put("\n"); }
static void f32(const char *what, float v) { union { float f; unsigned u; } t; t.f = v; num(what, t.u); }
static void f64(const char *what, double v) { union { double d; long long u; } t; t.d = v; num(what, t.u); }
static void str(JNIEnv *e, const char *what, jobject s) {
    put(what); put(" ");
    if (!s) { put("null\n"); return; }
    const char *t = E GetStringUTFChars(e, s, 0);
    put(t); put("\n");
    E ReleaseStringUTFChars(e, s, t);
}
static int caught(JNIEnv *e, const char *what) {
    jthrowable t = E ExceptionOccurred(e);
    num(what, t != 0);
    if (!t) return 0;
    E ExceptionClear(e);
    jclass c = E GetObjectClass(e, t);
    str(e, "  class", E CallObjectMethod(e, E GetObjectClass(e, c), E GetMethodID(e, E FindClass(e, "java/lang/Class"), "getName", "()Ljava/lang/String;")) ? E CallObjectMethod(e, c, E GetMethodID(e, E FindClass(e, "java/lang/Class"), "getName", "()Ljava/lang/String;")) : 0);
    num("  state", E IsInstanceOf(e, t, E FindClass(e, "java/lang/RuntimeException")));
    return 1;
}
static jint JNICALL twist(JNIEnv *e, jobject o, jint n) {
    jclass c = E GetObjectClass(e, o);
    return E CallIntMethod(e, o, E GetMethodID(e, c, "back", "(I)I"), n - 1) * 2;
}
static jobject by_list(JNIEnv *e, jobject o, jmethodID m, ...) { va_list l; va_start(l, m); jobject r = E CallObjectMethodV(e, o, m, l); va_end(l); return r; }
static jlong by_list_static(JNIEnv *e, jclass o, jmethodID m, ...) { va_list l; va_start(l, m); jlong r = E CallStaticLongMethodV(e, o, m, l); va_end(l); return r; }

__attribute__((visibility("default"))) jint JNICALL JNI_OnLoad(JavaVM *vm, void *x) {
    JNIEnv *e = 0;
    if ((*vm)->GetEnv(vm, (void **)&e, JNI_VERSION_1_6)) return -1;
    static const JNINativeMethod m[] = { { "twist", "(I)I", (void *)twist } };
    return E RegisterNatives(e, E FindClass(e, "Probe"), m, 1) ? -1 : JNI_VERSION_1_6;
}
__attribute__((visibility("default"))) jstring JNICALL Java_Probe_run(JNIEnv *e, jclass k, jobject o) {
    jclass base = E FindClass(e, "Base"), str_c = E FindClass(e, "java/lang/String");
#define M(name, sig) E GetMethodID(e, k, name, sig)
#define ST(name, sig) E GetStaticMethodID(e, k, name, sig)
    /* classes */
    num("super", E IsSameObject(e, E GetSuperclass(e, k), base));
    num("top", E GetSuperclass(e, E FindClass(e, "java/lang/Object")) == 0);
    num("assignable", E IsAssignableFrom(e, k, base) * 2 + E IsAssignableFrom(e, base, k));
    num("instance", E IsInstanceOf(e, o, k) * 4 + E IsInstanceOf(e, o, base) * 2 + E IsInstanceOf(e, o, str_c));
    /* every kind of value, through every way to pass it */
    jintArray ia = E NewIntArray(e, 3);
    jint three[3] = { 10, -20, 30 };
    E SetIntArrayRegion(e, ia, 0, 3, three);
    jstring hi = E NewStringUTF(e, "h\xc3\xb3la \xe2\x82\xac");
    jmethodID many = ST("many", "(ZBCSIJFDLjava/lang/String;[IIFDJ)J");
    num("many", E CallStaticLongMethod(e, k, many, 1, (jbyte)-5, (jchar)0xfff0, (jshort)-300, 123456789, 0x1234567890ll, 1.25f, -2.5, hi, ia, -7, 3.5f, 1e6, -99ll));
    num("many", by_list_static(e, k, many, 0, (jbyte)100, (jchar)65, (jshort)300, -5, -6ll, 9.75f, 1e9, hi, ia, 8, -3.5f, 2.5, 1ll << 40));
    jvalue v[14]; for (int i = 0; i < 14; i++) v[i].j = -1;
    v[0].z = 1; v[1].b = -128; v[2].c = 7; v[3].s = 9; v[4].i = -10; v[5].j = 11; v[6].f = 12.5f; v[7].d = 13.25; v[8].l = hi; v[9].l = ia; v[10].i = 14; v[11].f = 15; v[12].d = 16; v[13].j = 17;
    num("many", E CallStaticLongMethodA(e, k, many, v));
    num("not", E CallBooleanMethod(e, o, M("not", "(Z)Z"), 1) * 2 + E CallBooleanMethod(e, o, M("not", "(Z)Z"), 0));
    num("minus", E CallByteMethod(e, o, M("minus", "(B)B"), (jbyte)-90));
    num("upper", E CallCharMethod(e, o, M("upper", "(C)C"), (jchar)'q'));
    num("twice", E CallShortMethod(e, o, M("twice", "(S)S"), (jshort)-20000));
    num("sum", E CallIntMethod(e, o, M("sum", "(II)I"), 2000000000, 2000000000));
    num("product", E CallLongMethod(e, o, M("product", "(JJ)J"), 123456789012ll, -987654321ll));
    f32("quarter", E CallFloatMethod(e, o, M("quarter", "(F)F"), 3.1f));
    f64("root", E CallDoubleMethod(e, o, M("root", "(D)D"), 2.0));
    str(e, "join", E CallObjectMethod(e, o, M("join", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;"), hi, E NewStringUTF(e, "x")));
    str(e, "join", by_list(e, o, M("join", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;"), hi, hi));
    /* which version of an overridden method */
    jmethodID who = E GetMethodID(e, base, "who", "()Ljava/lang/String;");
    str(e, "who", E CallObjectMethod(e, o, who));
    str(e, "who", E CallNonvirtualObjectMethod(e, o, base, who));
    num("seven", E CallIntMethod(e, o, M("seven", "()I")));
    /* fields */
#define FIELD(name, sig) E GetFieldID(e, k, name, sig)
    num("int", E GetIntField(e, o, FIELD("count", "I"))); num("long", E GetLongField(e, o, FIELD("big", "J")));
    f32("float", E GetFloatField(e, o, FIELD("half", "F"))); f64("double", E GetDoubleField(e, o, FIELD("third", "D")));
    num("bool", E GetBooleanField(e, o, FIELD("yes", "Z"))); num("byte", E GetByteField(e, o, FIELD("small", "B")));
    num("char", E GetCharField(e, o, FIELD("letter", "C"))); num("short", E GetShortField(e, o, FIELD("medium", "S")));
    str(e, "object", E GetObjectField(e, o, FIELD("text", "Ljava/lang/String;")));
    E SetIntField(e, o, FIELD("count", "I"), -6); num("int", E GetIntField(e, o, FIELD("count", "I")));
    E SetFloatField(e, o, FIELD("half", "F"), 7.5f); f32("float", E GetFloatField(e, o, FIELD("half", "F")));
    E SetDoubleField(e, o, FIELD("third", "D"), -7.25); f64("double", E GetDoubleField(e, o, FIELD("third", "D")));
    E SetByteField(e, o, FIELD("small", "B"), 100); num("byte", E GetByteField(e, o, FIELD("small", "B")));
    E SetObjectField(e, o, FIELD("text", "Ljava/lang/String;"), hi); str(e, "object", E GetObjectField(e, o, FIELD("text", "Ljava/lang/String;")));
    E SetObjectField(e, o, FIELD("text", "Ljava/lang/String;"), 0); str(e, "object", E GetObjectField(e, o, FIELD("text", "Ljava/lang/String;")));
    jfieldID sh = E GetStaticFieldID(e, k, "shared", "I");
    E SetStaticIntField(e, k, sh, E GetStaticIntField(e, k, sh) + 2); num("static", E GetStaticIntField(e, k, sh));
    str(e, "static", E GetStaticObjectField(e, k, E GetStaticFieldID(e, k, "label", "Ljava/lang/String;")));
    /* text */
    num("units", E GetStringLength(e, hi)); num("bytes", E GetStringUTFLength(e, hi));
    static const jchar wide[] = { 'a', 0xd83c, 0xdf3b, 0x20ac, 'z' };
    jstring ws = E NewString(e, wide, 5);
    const jchar *w = E GetStringChars(e, ws, 0);
    for (int i = 0; i < E GetStringLength(e, ws); i++) num("unit", w[i]);
    E ReleaseStringChars(e, ws, w);
    jchar part[2]; E GetStringRegion(e, ws, 2, 2, part); num("region", part[0] * 65536ll + part[1]);
    char some[16] = { 0 }; E GetStringUTFRegion(e, hi, 1, 5, some); put("region "); put(some); put("\n");
    E GetStringRegion(e, ws, 4, 2, part); caught(e, "outside");
    str(e, "empty", E NewStringUTF(e, "")); num("null", E NewStringUTF(e, 0) == 0);
    /* arrays */
    E CallVoidMethod(e, o, M("fill", "([I)V"), ia);
    jint *p = E GetIntArrayElements(e, ia, 0); num("filled", p[0] * 10000 + p[1] * 100 + p[2]); p[1] = 77; E ReleaseIntArrayElements(e, ia, p, 0);
    E GetIntArrayRegion(e, ia, 1, 2, three); num("kept", three[0]); num("length", E GetArrayLength(e, ia));
    E GetIntArrayRegion(e, ia, 2, 2, three); caught(e, "outside");
    jbyteArray ba = E NewByteArray(e, 5); jbyte b[2] = { -1, 2 }; E SetByteArrayRegion(e, ba, 3, 2, b);
    jbyte *bp = E GetPrimitiveArrayCritical(e, ba, 0); num("bytes", bp[0] * 100 + bp[3] * 10 + bp[4]); E ReleasePrimitiveArrayCritical(e, ba, bp, 0);
    jdoubleArray da = E NewDoubleArray(e, 2); jdouble d[1] = { 2.5 }; E SetDoubleArrayRegion(e, da, 1, 1, d); d[0] = 0; E GetDoubleArrayRegion(e, da, 1, 1, d); f64("doubles", d[0]);
    jobjectArray oa = E NewObjectArray(e, 3, str_c, hi);
    E SetObjectArrayElement(e, oa, 1, E NewStringUTF(e, "uno")); E SetObjectArrayElement(e, oa, 2, 0);
    for (int i = 0; i < 3; i++) str(e, "element", E GetObjectArrayElement(e, oa, i));
    E GetObjectArrayElement(e, oa, 3); caught(e, "outside");
    /* objects, references, exceptions */
    jobject n = E NewObject(e, k, M("<init>", "(ILjava/lang/String;)V"), 31, hi);
    num("new", E GetIntField(e, n, FIELD("count", "I"))); str(e, "new", E GetObjectField(e, n, FIELD("text", "Ljava/lang/String;")));
    jobject g = E NewGlobalRef(e, n); E DeleteLocalRef(e, n); num("global", E GetIntField(e, g, FIELD("count", "I"))); E DeleteGlobalRef(e, g);
    E PushLocalFrame(e, 8); for (int i = 0; i < 5; i++) n = E NewStringUTF(e, "in the frame"); n = E PopLocalFrame(e, n); str(e, "frame", n);
    for (int i = 0; i < 3000; i++) E DeleteLocalRef(e, E NewStringUTF(e, "many"));
    E CallVoidMethod(e, o, M("fail", "(Ljava/lang/String;)V"), hi); num("check", E ExceptionCheck(e)); caught(e, "fail");
    E ThrowNew(e, E FindClass(e, "java/lang/IllegalArgumentException"), "mine");
    { jthrowable t = E ExceptionOccurred(e); E ExceptionClear(e); str(e, "message", E CallObjectMethod(e, t, E GetMethodID(e, E FindClass(e, "java/lang/Throwable"), "getMessage", "()Ljava/lang/String;"))); }
    num("monitor", E MonitorEnter(e, o) * 4 + E MonitorEnter(e, o) * 2 + E MonitorExit(e, o) + E MonitorExit(e, o));
    static char room[64]; jobject bb = E NewDirectByteBuffer(e, room + 8, 40);
    num("buffer", (E GetDirectBufferAddress(e, bb) == room + 8) * 100 + E GetDirectBufferCapacity(e, bb));
    num("back", E CallIntMethod(e, o, M("back", "(I)I"), 20));
    /* boxes, lists and maps */
    jclass I = E FindClass(e, "java/lang/Integer"), D = E FindClass(e, "java/lang/Double"), Z = E FindClass(e, "java/lang/Boolean"), L = E FindClass(e, "java/lang/Long");
    jobject i1 = E CallStaticObjectMethod(e, I, E GetStaticMethodID(e, I, "valueOf", "(I)Ljava/lang/Integer;"), -12345);
    jobject i2 = E NewObject(e, I, E GetMethodID(e, I, "<init>", "(I)V"), -12345), d1 = E NewObject(e, D, E GetMethodID(e, D, "<init>", "(D)V"), -1e300);
    num("equals", E CallBooleanMethod(e, i1, E GetMethodID(e, E FindClass(e, "java/lang/Object"), "equals", "(Ljava/lang/Object;)Z"), i2));
    num("long", E CallLongMethod(e, i1, E GetMethodID(e, I, "longValue", "()J"))); f64("double", E CallDoubleMethod(e, i1, E GetMethodID(e, I, "doubleValue", "()D"))); f32("float", E CallFloatMethod(e, i1, E GetMethodID(e, I, "floatValue", "()F")));
    num("int", E CallIntMethod(e, d1, E GetMethodID(e, D, "intValue", "()I"))); num("long", E CallLongMethod(e, d1, E GetMethodID(e, D, "longValue", "()J")));
    num("bool", E CallBooleanMethod(e, E NewObject(e, Z, E GetMethodID(e, Z, "<init>", "(Z)V"), 1), E GetMethodID(e, Z, "booleanValue", "()Z")));
    num("short", E CallShortMethod(e, E NewObject(e, L, E GetMethodID(e, L, "<init>", "(J)V"), 0x12348765ll), E GetMethodID(e, L, "shortValue", "()S")));
    jclass H = E FindClass(e, "java/util/HashMap"), Mp = E FindClass(e, "java/util/Map"), Li = E FindClass(e, "java/util/List"), It = E FindClass(e, "java/util/Iterator"), A = E FindClass(e, "java/util/ArrayList");
    jobject h = E NewObject(e, H, E GetMethodID(e, H, "<init>", "()V"));
    jmethodID mput = E GetMethodID(e, Mp, "put", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;"), mget = E GetMethodID(e, H, "get", "(Ljava/lang/Object;)Ljava/lang/Object;");
    str(e, "put", E CallObjectMethod(e, h, mput, E NewStringUTF(e, "k"), hi)); str(e, "put", E CallObjectMethod(e, h, mput, E NewStringUTF(e, "k"), E NewStringUTF(e, "v2")));
    E CallObjectMethod(e, h, mput, i1, E NewStringUTF(e, "by number"));
    str(e, "get", E CallObjectMethod(e, h, mget, E NewStringUTF(e, "k"))); str(e, "get", E CallObjectMethod(e, h, mget, i2)); str(e, "get", E CallObjectMethod(e, h, mget, hi));
    num("size", E CallIntMethod(e, h, E GetMethodID(e, Mp, "size", "()I")));
    str(e, "remove", E CallObjectMethod(e, h, E GetMethodID(e, Mp, "remove", "(Ljava/lang/Object;)Ljava/lang/Object;"), i2));
    jobject set = E CallObjectMethod(e, h, E GetMethodID(e, Mp, "entrySet", "()Ljava/util/Set;")), it = E CallObjectMethod(e, set, E GetMethodID(e, E FindClass(e, "java/util/Set"), "iterator", "()Ljava/util/Iterator;"));
    jmethodID has = E GetMethodID(e, It, "hasNext", "()Z"), next = E GetMethodID(e, It, "next", "()Ljava/lang/Object;");
    jclass En = E FindClass(e, "java/util/Map$Entry");
    while (E CallBooleanMethod(e, it, has)) { jobject x = E CallObjectMethod(e, it, next); str(e, "entry", E CallObjectMethod(e, x, E GetMethodID(e, En, "getKey", "()Ljava/lang/Object;"))); str(e, "  is", E CallObjectMethod(e, x, E GetMethodID(e, En, "getValue", "()Ljava/lang/Object;"))); }
    E CallObjectMethod(e, it, next); caught(e, "end");
    jobject l = E NewObject(e, A, E GetMethodID(e, A, "<init>", "()V"));
    for (int i = 0; i < 40; i++) E CallBooleanMethod(e, l, E GetMethodID(e, Li, "add", "(Ljava/lang/Object;)Z"), i % 2 ? hi : 0);
    num("size", E CallIntMethod(e, l, E GetMethodID(e, Li, "size", "()I"))); str(e, "get", E CallObjectMethod(e, l, E GetMethodID(e, Li, "get", "(I)Ljava/lang/Object;"), 39));
    E CallObjectMethod(e, l, E GetMethodID(e, Li, "get", "(I)Ljava/lang/Object;"), 40); caught(e, "outside");
    out[at] = 0;
    return E NewStringUTF(e, out);
}
__attribute__((visibility("default"))) void restart(void) { at = 0; }
#ifndef ORACLE                                                       /* replaced functions: bench/hook_guest.c does it */
__attribute__((visibility("default"), noinline)) int victim(int a, int b) { __asm__ volatile(""); return a * 10 + b; }
__attribute__((visibility("default"))) int ask_victim(int a, int b) { return victim(a, b) + 1000000; }
#endif
