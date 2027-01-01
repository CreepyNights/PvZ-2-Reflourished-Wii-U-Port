/* A tiny stand-in for the game's four libraries: it registers the same functions, asks some of the same
 * questions and writes down in what order everything happens. bench/gametest.py knows what it should say. */
#ifdef LIB_CXX
__attribute__((visibility("default"))) int cxx_ready;
__attribute__((constructor)) static void start(void) { cxx_ready = 1; }
#elif defined LIB_RFL
#include <stddef.h>
extern int damage(int);
extern void note(const char *, long);
static int (*original)(int);
__attribute__((visibility("default"), noinline)) int A64HookFunction(void *f, void *by, void **old) { __asm__ volatile("" : : "r"(f), "r"(by)); *old = 0; return 0; }
static int more(int n) { return original(n) * 10; }
extern void *fopen(const char *, const char *);
extern char *fgets(char *, int, void *), *strstr(const char *, const char *);
extern unsigned long strtoul(const char *, char **, int);
extern int fclose(void *);
#ifndef SECRET
#define SECRET 0
#define SECRET2 0
#endif
extern int dl_iterate_phdr(int (*)(void **, unsigned long, void *), void *);
static int base_of(void **info, unsigned long n, void *to) { if (strstr(info[1], "libPVZ2.so")) *(void **)to = info[0]; return 0; }
__attribute__((constructor)) static void start(void) {               /* like the real one, it looks for the game in memory */
    char line[512];
    unsigned long base = 0;
    void *f = fopen("/proc/self/maps", "r"), *really = 0;
    while (f && fgets(line, sizeof line, f)) if (strstr(line, "libPVZ2.so")) { base = strtoul(line, 0, 16); break; }
    if (f) fclose(f);
    dl_iterate_phdr(base_of, &really);
    note("mod constructor", !base || base != (unsigned long)really);
    if (((int (*)(int))(base + SECRET))(5) != 47) note("secret", 1);     /* its number is in the code */
    static volatile unsigned char odd[] = { SECRET2 & 255, SECRET2 >> 8 & 255, SECRET2 >> 16 & 255 };
    if (((int (*)(int))(base + (odd[0] | odd[1] << 8 | odd[2] << 16)))(5) != 58) note("secret", 2);   /* here it is not */
    if (A64HookFunction((void *)(base + ((char *)damage - (char *)really)), more, (void **)&original)) note("not replaced", 1);
}
#else
#include <jni.h>
#define E (*e)->
#ifdef LIB_NIMBLE
extern int cxx_ready;
extern void note(const char *, long) __attribute__((weak));
__attribute__((visibility("default"))) int nimble_ready;
__attribute__((visibility("default"))) jint JNI_OnLoad(JavaVM *vm, void *x) { nimble_ready = cxx_ready + 1; return JNI_VERSION_1_6; }
#else
extern int cxx_ready, nimble_ready;
extern int __android_log_print(int, const char *, const char *, ...);
extern void glGenTextures(int, unsigned *);
extern void glGetShaderiv(unsigned, unsigned, int *);
extern const unsigned char *glGetString(unsigned);
extern int nanosleep(const long *, long *);
extern void scene_start(void), scene(void);                      /* scene.c: something to see */
extern int scene_bad;
/* the sound, as a mixer uses it: three buffers in a queue, and a call for each one that is played */
typedef int (*const *const *Sl)();
extern int slCreateEngine(Sl *, unsigned, void *, unsigned, void *, void *);
extern const void *const SL_IID_PLAY, *const SL_IID_ENGINE, *const SL_IID_BUFFERQUEUE, *const SL_IID_ANDROIDCONFIGURATION;
static short wave[3][2 * 480];
static volatile int played;
extern void qsort(void *, unsigned long, unsigned long, int (*)(const void *, const void *));
/* the stack must be at the same place each time that the host calls */
static unsigned long least, most;
__attribute__((noinline)) static void look(const void *p) { unsigned long a = (unsigned long)p; if (!most || a > most) most = a; if (!least || a < least) least = a; __asm__ volatile(""); }
static int order(const void *a, const void *b) { int here; look(&here); __asm__ volatile("" : : "r"(&here)); return *(const int *)a - *(const int *)b; }
static int sorts(void) {
    static int v[300];
    for (int k = 0; k < 300; k++) v[k] = k * 7919 % 300;
    qsort(v, 300, sizeof *v, order);
    int bad = least != most;
    for (int k = 0; k < 300; k++) bad |= (v[k] != k) << 1;
    least = most = 0;
    return bad;
}
static void next(Sl queue, void *mine) { int here; look(&here); __asm__ volatile("" : : "r"(&here)); if (mine == wave && (*queue)[0](queue, wave[played++ % 3], (unsigned)sizeof wave[0])) played = -99999; }
static int sound(void) {
    Sl engine, make, mix, player, play, queue, setup, again;
    unsigned from[2] = { 0x800007bd, 3 }, pcm[7] = { 2, 2, 48000000, 16, 16, 3, 2 }, state[2];
    void *to[2] = { 0, 0 }, *source[2] = { from, pcm };
    const void *ids[2] = { SL_IID_BUFFERQUEUE, SL_IID_ANDROIDCONFIGURATION };
    unsigned yes[2] = { 1, 1 };
    int bad = sorts() << 16;
    for (int k = 0, y = 0, dy = 3000; k < 3 * 480; k++) { wave[k / 480][2 * (k % 480)] = wave[k / 480][2 * (k % 480) + 1] = (short)y; if (y + dy > 9000 || y + dy < -9000) dy = -dy; y += dy / 4; }
    bad |= slCreateEngine(&engine, 0, 0, 0, 0, 0) || (*engine)[0](engine, 0) || (*engine)[3](engine, SL_IID_ENGINE, &make);
    bad |= (*make)[7](make, &mix, 0, 0, 0) << 1 || (*mix)[0](mix, 0);
    bad |= (*make)[2](make, &player, source, to, 2, ids, yes) << 2;
    bad |= (*player)[3](player, SL_IID_ANDROIDCONFIGURATION, &setup) << 3 | (*setup)[0](setup, "androidPlaybackStreamType", from, 4) << 4 | (*player)[0](player, 0) << 5;
    bad |= (*player)[3](player, SL_IID_PLAY, &play) << 6 | (*player)[3](player, SL_IID_BUFFERQUEUE, &queue) << 7 | (*queue)[3](queue, next, wave) << 8;
    for (int k = 0; k < 3; k++) bad |= (*queue)[0](queue, wave[k], (unsigned)sizeof wave[k]) << 9;
    bad |= ((*queue)[0](queue, wave[0], (unsigned)sizeof wave[0]) != 7) << 10 | (*queue)[2](queue, state) << 11 | (state[0] != 3) << 12 | (*play)[0](play, 3) << 13;
    for (int k = 0; k < 4000 && played >= 0 && played < 12; k++) { long t[2] = { 0, 1000000 }; nanosleep(t, 0); }
    if (played < 12) bad |= 1 << 14;
    bad |= (least != most) << 15;
    return bad;
}
extern unsigned long pthread_self(void);
__asm__(".text\n nop\n secret: add w0, w0, #42\n ret\n nop\n secret2: add w0, w0, #53\n ret\n"
        /* a function with numbers among its instructions, after which comes one that is only named by adrp and add */
        " .p2align 3\n numbers: cbz w0, 2f\n ldr s0, 1f\n ldr s1, 1f + 4\n fadd s0, s0, s1\n b 3f\n1: .float 1048.576, 2960.5\n2: fmov s0, wzr\n3: ret\n .quad 0x4539150445391504\n hidden: add w0, w0, #64\n ret");
extern float numbers(int) __attribute__((visibility("hidden")));
extern int hidden(int) __attribute__((visibility("hidden")));   /* in no table, and nothing here uses them */
static unsigned long first;
__attribute__((visibility("default"))) void note(const char *s, long v) { __android_log_print(4, "game", "%s %ld%s", s, v, pthread_self() == first ? "" : " (drawing thread)"); }
__attribute__((visibility("default"), noinline)) int damage(int n) { __asm__ volatile(""); return n + 1; }
__attribute__((constructor)) static void start(void) { first = pthread_self(); note("game constructor", cxx_ready); }

static JavaVM *vm;
static jobject app, view, http, buffer;
static char room[1024] __attribute__((aligned(16)));
static JNIEnv *env(void) { JNIEnv *e; (*vm)->GetEnv(vm, (void **)&e, JNI_VERSION_1_6); return e; }
#define APP "com/popcap/SexyAppFramework/AndroidGameApp"
#define VIEW "com/popcap/SexyAppFramework/AndroidSurfaceView"
#define TXN "com/popcap/SexyAppFramework/AndroidHttpTransaction"
#define U "com/ea/nimble/Utility"
#define CALL(kind, o, name, sig, ...) E Call##kind##Method(e, o, E GetMethodID(e, E GetObjectClass(e, o), name, sig), ##__VA_ARGS__)
static void text(JNIEnv *e, const char *what, jobject s) { const char *t = s ? E GetStringUTFChars(e, s, 0) : "null"; __android_log_print(4, "game", "%s %s", what, t); if (s) E ReleaseStringUTFChars(e, s, t); }
#define STR(s) E NewStringUTF(e, s)

static jboolean initialize(JNIEnv *e, jobject self, jobject v, jobject h, jobject cloud, jobject connect, jobject ach, jobject board, jobject notes) {
    app = E NewGlobalRef(e, self); view = E NewGlobalRef(e, v); http = E NewGlobalRef(e, h);
    text(e, "ninth argument", CALL(Object, E GetObjectClass(e, notes), "getName", "()Ljava/lang/String;"));
    buffer = E NewGlobalRef(e, E NewDirectByteBuffer(e, room, sizeof room));
    text(e, "obb", CALL(Object, app, "FrameworkInfo_SysGetMainExpansionFilePath", "()Ljava/lang/String;"));
    note("started before", CALL(Boolean, app, "Config_ConfigKeyExists", "(Ljava/lang/String;)Z", STR("starts")));
    int n = CALL(Int, app, "Config_ConfigReadInteger", "(Ljava/lang/String;)I", STR("starts"));
    note("starts", n);
    CALL(Boolean, app, "Config_ConfigWriteInteger", "(Ljava/lang/String;I)Z", STR("starts"), n + 1);
    text(e, "name", CALL(Object, app, "Config_ConfigReadString", "(Ljava/lang/String;)Ljava/lang/String;", STR("name")));
    CALL(Boolean, app, "Config_ConfigWriteString", "(Ljava/lang/String;Ljava/lang/String;)Z", STR("name"), STR("Dave\nel \\loco\\ \xc3\xb1"));
    return 1;
}
static void life0(JNIEnv *e, jobject o, const char *what) { note(what, o != 0); }
static void observer(JNIEnv *e, jobject o) { note("observer", 0); }
static void will_finish(JNIEnv *e, jobject o, jstring s) { note("will finish", E GetStringLength(e, s)); }
static void did_finish(JNIEnv *e, jobject o) { note("did finish", 0); }
static void running(JNIEnv *e, jobject o, jboolean v) { note("running", v); }
static void foreground(JNIEnv *e, jobject o) { note("foreground", 0); }
static void surface(JNIEnv *e, jobject o, jboolean v) { note("surface", v); }
static void active(JNIEnv *e, jobject o) { note("active", 0); }
static void created(JNIEnv *e, jobject o) {
    unsigned t[2] = { 0, 0 }; int ok = 0;
    glGenTextures(2, t); glGetShaderiv(5, 0x8b81, &ok);
    note("textures", t[0] && t[1] && t[0] != t[1]); note("compiled", ok);
    scene_start(); note("scene", scene_bad);
    note("sound", sound()); note("interfaces", SL_IID_PLAY != SL_IID_ENGINE && *(long *)SL_IID_PLAY != *(long *)SL_IID_ENGINE);
    __android_log_print(4, "game", "%s", (const char *)glGetString(0x1f02));
}
static void changed(JNIEnv *e, jobject o, jint w, jint h) {
    jintArray a = E NewIntArray(e, 2); jint v[2];
    CALL(Int, o, "Graphics_GetScreenSizeInPixels", "([I)I", a); E GetIntArrayRegion(e, a, 0, 2, v);
    note("surface changed", w * 10000 + h); note("screen", v[0] * 10000 + v[1]); note("view", E CallIntMethod(e, o, E GetMethodID(e, E FindClass(e, "android/view/View"), "getWidth", "()I")));
    note("damage", damage(4));
}
static int pumps, draws, heard, asks;
static void pump(JNIEnv *e, jobject o) { if (!pumps++) note("first pump", 0); }
static void draw(JNIEnv *e, jobject o) {
    scene();
    if (!draws++) {
        note("first draw", pumps);
        jclass c = E FindClass(e, TXN);
        jobject t = E NewObject(e, c, E GetMethodID(e, c, "<init>", "(JLjava/lang/String;Ljava/lang/String;)V"), 0x1234567887654321l, STR("GET"), STR("https://example.com/a"));
        CALL(Void, t, "Start", "()V"); note("request sent", heard);
        c = E FindClass(e, "com/ea/nimble/bridge/BaseNativeCallback");
        jobject r = E NewObject(e, c, E GetMethodID(e, c, "<init>", "(I)V"), 77);
        c = E FindClass(e, U);
        E CallStaticVoidMethod(e, c, E GetStaticMethodID(e, c, "registerReceiver", "(Ljava/lang/String;Lcom/ea/nimble/BroadcastReceiver;)V"), STR("news"), r);
        E CallStaticVoidMethod(e, c, E GetStaticMethodID(e, c, "sendBroadcastSerializable", "(Ljava/lang/String;Ljava/util/Map;)V"), STR("news"), (jobject)0);
        CALL(Boolean, app, "Device_ShowKeyboard", "()Z"); CALL(Boolean, app, "Device_HideKeyboard", "()Z");   /* the real one does this too */
    }
    const int shown = CALL(Boolean, app, "Device_IsKeyboardShowing", "()Z");
    if (shown != asks) note("keyboard", asks = shown);
    while (CALL(Boolean, app, "UI_ProcessEvents", "(Ljava/nio/ByteBuffer;)Z", buffer)) {
        int *w = (int *)room, *p = w + 4;
        for (int k = 0; k < w[0]; k++) switch (p[0]) {
        case 0: __android_log_print(4, "game", "touch %d: phase %d at %d,%d from %d,%d", p[1], p[9], p[2], p[3], p[4], p[5]);
            if (p[9] == 3 && p[2] < 640) CALL(Boolean, app, "Device_ShowKeyboard", "()Z");   /* the left half is where it takes letters */
            p += 12; break;
        case 1: __android_log_print(4, "game", "key %d %d", p[1], p[2]); p += 8; break;
        case 6: __android_log_print(4, "game", "letters %d %.*s", p[1], p[2], (const char *)(p + 3)); p += 3 + (p[2] + 3) / 4; break;
        default: note("unknown record", p[0]); k = w[0];
        }
    }
}
static void http_error(JNIEnv *e, jobject o, jlong native) { heard = 1; note("request failed", native == 0x1234567887654321l); }
__attribute__((visibility("default"))) void Java_com_ea_nimble_bridge_BaseNativeCallback_nativeCallback(JNIEnv *e, jobject o, jint id, jobjectArray a) {
    note("callback", id); text(e, "  about", E GetObjectArrayElement(e, a, 0)); jobject m = E GetObjectArrayElement(e, a, 1); note("  with", CALL(Int, m, "size", "()I"));
}
__attribute__((visibility("default"))) void Java_com_ea_nimble_bridge_NimbleCppApplicationLifeCycle_onApplicationLaunch(JNIEnv *e, jclass c, jobject i) { note("nimble launch", i != 0); }
__attribute__((visibility("default"))) void Java_com_ea_nimble_bridge_NimbleCppApplicationLifeCycle_onApplicationResume(JNIEnv *e, jclass c) { note("nimble resume", 0); }
__attribute__((visibility("default"))) jint JNI_OnLoad(JavaVM *v, void *x) {
    vm = v;
    JNIEnv *e = env();
    note("game OnLoad", nimble_ready);
    static int (*volatile named)(int);
    named = hidden;
    float n = numbers(1);
    if (n < 4009.07f || n > 4009.08f || numbers(0) != 0 || named(3) != 67) note("numbers among the code", (long)n);
    JNIEnv *le;
    (*v)->GetEnv(v, (void **)&le, JNI_VERSION_1_6);
    jclass some = (*le)->FindClass(le, "com/ea/nimble/Utility"), cls = (*le)->GetObjectClass(le, some);
    jobject loader = (*le)->CallObjectMethod(le, some, (*le)->GetMethodID(le, cls, "getClassLoader", "()Ljava/lang/ClassLoader;"));
    jmethodID load = loader ? (*le)->GetMethodID(le, (*le)->GetObjectClass(le, loader), "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;") : 0;
    if (!loader || !(*le)->IsSameObject(le, some, (*le)->CallObjectMethod(le, loader, load, (*le)->NewStringUTF(le, "com.ea.nimble.Utility")))) note("no class loader", 0);
    static const JNINativeMethod a[] = { { "Native_GameAppInitialize", "", initialize }, { "Native_applicationWillFinishLaunching", "", will_finish }, { "Native_applicationDidFinishLaunching", "", did_finish },
        { "Native_NotifyAppRunning", "", running }, { "Native_applicationWillBecomeForeground", "", foreground }, { "Native_NotifySurfaceChange", "", surface }, { "Native_applicationDidBecomeActive", "", active } };
    static const JNINativeMethod b[] = { { "Native_onSurfaceCreated", "", created }, { "Native_onSurfaceChanged", "", changed }, { "Native_onDrawFrame", "", draw }, { "PumpMessageQueue", "", pump } };
    static const JNINativeMethod c[] = { { "Native_createNativeApplicationLifecycleObserver", "", observer } }, d[] = { { "HttpTransactionError", "(J)V", http_error } };
    E RegisterNatives(e, E FindClass(e, APP), a, 7); E RegisterNatives(e, E FindClass(e, VIEW), b, 4);
    E RegisterNatives(e, E FindClass(e, "com/popcap/SexyAppFramework/SexyAppFrameworkActivity"), c, 1); E RegisterNatives(e, E FindClass(e, TXN), d, 1);
    return JNI_VERSION_1_6;
}
#endif
#endif
