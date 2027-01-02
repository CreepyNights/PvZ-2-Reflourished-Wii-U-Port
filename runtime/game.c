#include "game.h"
#include "pad.h"
#include "pvz.h"
#include <dirent.h>
#include <errno.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SEXY "com/popcap/SexyAppFramework/"
#define APP SEXY "AndroidGameApp"
#define ACT SEXY "SexyAppFrameworkActivity"
#define ACT2 "com/popcap/PvZ2/PvZ2GameActivity"
#define VIEW SEXY "AndroidSurfaceView"
#define HTTP SEXY "AndroidHttpProxy"
#define TXN SEXY "AndroidHttpTransaction"
#define CLOUD SEXY "cloud/Cloud"
#define PLAYC SEXY "GooglePlay/GooglePlayConnect"
#define PLAYA SEXY "GooglePlay/GooglePlayAchievements"
#define PLAYL SEXY "GooglePlay/GooglePlayLeaderboard"
#define NOTIF SEXY "AndroidNotification"
#define EA "com/ea/nimble/"
#define VERSION 675

#define SAY host_sayf
static GameHost host;
static struct { JObj *activity, *view, *surface, *holder, *app, *http, *cloud, *connect, *achievements, *leaderboard, *notification; } is;
static uint32_t ready, stopping, stopped, frames;
#define GET(v) __atomic_load_n(&(v), __ATOMIC_ACQUIRE)
#define SET(v, x) __atomic_store_n(&(v), x, __ATOMIC_RELEASE)

#define A(name) static void a_##name(JCall *j)
#define N(k) j->arg[k]
#define T(k) jni_text(JOBJ(j->arg[k]))
#define TEXT(s) (j->ret = ADDR(jni_string(j->c, s)))
A(nothing) { (void)j; }
A(yes) { j->ret = 1; }
A(minus_one) { j->ret = ~0ull; }
A(empty) { TEXT(""); }
A(utc) { TEXT("UTC"); }

/* ---- settings: "type key<TAB>value" lines, i for numbers and s for text */
typedef struct Setting { struct Setting *next; char *key, *text; int32_t number; } Setting;
static Setting *settings;
static int unsaved;
static char *twin(const char *s) { char *d = malloc(strlen(s) + 1); if (!d) guest_stop("no memory left for the settings"); return strcpy(d, s); }
static void settings_path(char *p, size_t n) { snprintf(p, n, "%s" GAME_FILES "/settings.txt", guest_root); }
static Setting *setting(const char *key, int add) {              /* with java_lock */
    Setting *s = settings;
    while (s && strcmp(s->key, key)) s = s->next;
    if (!s && add && (s = calloc(1, sizeof *s))) { s->key = twin(key); s->next = settings; settings = s; }
    return s;
}
static void put_setting(const char *key, const char *text, int32_t number) {
    java_lock();
    Setting *s = setting(key, 1);
    if (s) {
        char *old = s->text;
        s->text = text ? twin(text) : 0; s->number = number;
        free(old);
        unsaved = 1;
    }
    java_unlock();
}
static void load_settings(void) {
    char p[400], *line = 0;
    settings_path(p, sizeof p);
    FILE *f = fopen(p, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    char *all = n >= 0 ? malloc((size_t)n + 1) : 0;
    if (all && fread(all, 1, (size_t)n, f) == (size_t)n) {
        all[n] = 0;
        for (line = all; *line;) {
            char *end = strchr(line, '\n'), *tab;
            if (!end) break;                                     /* cut short */
            *end = 0;
            if ((tab = strchr(line, '\t')) && line[1] == ' ') {
                *tab++ = 0;
                char *d = tab;                                   /* \n and \\ */
                for (char *q = tab; *q; q++) *d++ = *q == '\\' && q[1] ? *++q == 'n' ? '\n' : *q : *q;
                *d = 0;
                put_setting(line + 2, line[0] == 's' ? tab : 0, line[0] == 'i' ? (int32_t)strtol(tab, 0, 10) : 0);
            }
            line = end + 1;
        }
    }
    free(all);
    fclose(f);
    unsaved = 0;
}
static void save_settings(void) {                                /* to a new file first: the power may go at any time */
    char p[400], t[410];
    settings_path(p, sizeof p);
    snprintf(t, sizeof t, "%s.new", p);
    java_lock();
    int due = unsaved;
    FILE *f = due ? fopen(t, "wb") : 0;
    if (f) {
        for (Setting *s = settings; s; s = s->next) {
            fprintf(f, "%c %s\t", s->text ? 's' : 'i', s->key);
            if (!s->text) fprintf(f, "%ld", (long)s->number);
            else for (const char *q = s->text; *q; q++) if (*q == '\n') fputs("\\n", f); else { if (*q == '\\') fputc('\\', f); fputc(*q, f); }
            fputc('\n', f);
        }
        int bad = ferror(f);
        bad |= fclose(f);
        if (!bad) { if (rename(t, p)) { remove(p); bad = rename(t, p); } }
        if (!bad) unsaved = 0;
    }
    java_unlock();
    if (due && unsaved) SAY("the settings could not be saved");
}
A(config_exists) { java_lock(); j->ret = setting(T(0), 0) != 0; java_unlock(); }
A(config_erase) {
    java_lock();
    for (Setting **p = &settings; *p; p = &(*p)->next) if (!strcmp((*p)->key, T(0))) {
        Setting *s = *p;
        *p = s->next; free(s->key); free(s->text); free(s); unsaved = 1;
        break;
    }
    java_unlock();
}
A(config_text) { java_lock(); Setting *s = setting(T(0), 0); char *t = s && s->text ? twin(s->text) : 0; java_unlock(); if (t) TEXT(t); free(t); }
A(config_number) { java_lock(); Setting *s = setting(T(0), 0); j->ret = s ? (uint64_t)(int64_t)s->number : 0; java_unlock(); }
A(config_flag) { a_config_number(j); j->ret = j->ret != 0; }
A(config_set_text) { put_setting(T(0), T(1), 0); j->ret = 1; }
A(config_set_number) { put_setting(T(0), 0, (int32_t)N(1)); j->ret = 1; }

/* ---- places, the device and the screen */
A(files) { TEXT(GAME_FILES); }
static char obb[400];
static void find_obb(void) {                                     /* the first .obb in its folder, whatever its version */
    char p[400];
    snprintf(p, sizeof p, "%s" GAME_OBB, guest_root);
    DIR *d = opendir(p);
    snprintf(obb, sizeof obb, "%s/main.%d.%s.obb", GAME_OBB, VERSION, GAME_PACKAGE);
    int found = 0;
    for (struct dirent *e; d && (e = readdir(d));) {
        size_t n = strlen(e->d_name);
        if (n > 4 && n < 100 && !strcmp(e->d_name + n - 4, ".obb")) { snprintf(obb, sizeof obb, "%s/%s", GAME_OBB, e->d_name); found = 1; break; }
    }
    if (d) closedir(d);
    SAY("%s%s", found ? "game data: " : "the game data is missing: ", obb);
}
A(obb) { TEXT(obb); }                                            /* must start with '/', or the game takes it for a resource's name */
A(orientation) { j->ret = 4; }                                   /* landscape */
A(device) { TEXT("Wii U"); }
A(os) { TEXT("14"); }
A(device_id) { TEXT("wiiu"); }
/* only the mod's counter asks for these three, to show them */
A(memory_used) { j->ret = (uint32_t)mallinfo().uordblks; }
A(memory_total) { const struct mallinfo m = mallinfo(); j->ret = (uint32_t)m.arena + (uint32_t)m.hblkhd; }
A(memory_available) { const struct mallinfo m = mallinfo(); j->ret = (uint32_t)m.arena + (uint32_t)m.hblkhd - (uint32_t)m.uordblks; }
A(blocks) { j->ret = 1u << 20; }                                 /* with blocks of 4 KiB, 4 GiB: enough for the game not to complain */
A(block_size) { j->ret = 4096; }
A(version) { j->ret = VERSION; }
A(version_text) { TEXT("1.4.0"); }
A(package) { TEXT(GAME_PACKAGE); }
A(activity_name) { TEXT(ACT2); }
A(locale) { TEXT("en_US"); }
A(country) { TEXT("US"); }
A(currency) { TEXT("$"); }
A(currency_code) { TEXT("USD"); }
A(uuid) {
    static uint64_t seed;
    char s[40];
    uint64_t v[2];
    java_lock();
    if (!seed) seed = (uint64_t)time(0) << 20;
    seed ^= guest_ticks();
    for (int k = 0; k < 2; k++) { uint64_t z = seed += 0x9e3779b97f4a7c15ull; z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull; z = (z ^ z >> 27) * 0x94d049bb133111ebull; v[k] = z ^ z >> 31; }
    java_unlock();
    snprintf(s, sizeof s, "%08x-%04x-4%03x-%04x-%04x%08x", (unsigned)(v[0] >> 32), (unsigned)(v[0] >> 16 & 0xffff), (unsigned)(v[0] & 0xfff),
             (unsigned)(v[1] >> 48 & 0x3fff) | 0x8000, (unsigned)(v[1] >> 32 & 0xffff), (unsigned)v[1]);
    TEXT(s);
}
A(width) { j->ret = (uint32_t)host.width; }
A(height) { j->ret = (uint32_t)host.height; }
A(screen) { uint32_t n, a = jni_array(JOBJ(N(0)), 'I', &n); if (n >= 2) { stu32(a, (uint32_t)host.width); stu32(a + 4, (uint32_t)host.height); } }
A(insets) { uint32_t n, a = jni_array(JOBJ(N(0)), 'I', &n); for (uint32_t k = 0; k < n && k < 4; k++) stu32(a + 4 * k, 0); }   /* left, right, top, bottom to keep clear */
static uint32_t scale;
A(set_scale) { scale = (uint32_t)N(0); }
A(get_scale) { j->ret = scale; }
A(get_holder) { j->ret = ADDR(is.holder); }
A(get_surface) { j->ret = ADDR(is.surface); }
A(get_context) { j->ret = ADDR(is.activity); }
static uint32_t keyboard;                                        /* the game asks every frame whether it is still there */
A(keyboard_show) { if (!GET(keyboard)) SAY("the game asks for the keyboard"); SET(keyboard, 1); j->ret = 1; }
A(keyboard_hide) { SET(keyboard, 0); j->ret = 1; }
A(keyboard_is) { j->ret = GET(keyboard); }
int game_keyboard(void) { return (int)GET(keyboard); }
void game_keyboard_closed(void) { SET(keyboard, 0); }
A(log_error) { SAY("the game reports: %s", T(0)); }

/* ---- touches, keys and letters. The game empties a ByteBuffer of them each frame: how many, 12 bytes unused, the records. */
enum { TOUCH = 0, KEY = 1, LETTERS = 6 };
typedef struct { int type; unsigned id; int phase, x, y, px, py; double time; char text[16]; } Event;
#define EVENTS 64
static Event queue[EVENTS];
static unsigned queued;
static struct { int x, y, down; } last[16];
static unsigned touches;
static double seconds(void) { return (double)guest_ticks() * 1e-9; }
static void add_touch(unsigned id, int phase, int x, int y) { queue[queued++] = (Event){ TOUCH, id, phase, x, y, last[id].x, last[id].y, seconds(), "" }; last[id].x = x; last[id].y = y; }
/* The game counts the fingers that are down, and a count that is wrong leaves it deaf for good: each one goes down once and up once. To
 * take one back forgets all of them there, so what the others still do is not told; and one goes down only if there is room for its end. */
void game_touch(unsigned id, int phase, int x, int y) {
    java_lock();
    if (id < 16) {
        unsigned others = 0;
        if (!phase && id == 1) {                                 /* the user's: those of the pad go away first */
            others = last[2].down || last[3].down;
            SET(touches, touches + 1);
        }
        if (others || (phase == 4 && last[id].down)) {
            const unsigned k = phase == 4 ? id : last[2].down ? 2 : 3;
            if (queued < EVENTS) add_touch(k, 4, last[k].x, last[k].y);
            for (unsigned n = 0; n < 16; n++) last[n].down = 0;
        }
        if (!phase) {
            if (!last[id].down && queued + 8 < EVENTS) {
                last[id].x = x; last[id].y = y; last[id].down = 1;
                add_touch(id, 0, x, y);
            }
        } else if (last[id].down) {
            const int up = phase == 3;
            for (unsigned k = queued; !up && k--;) if (queue[k].type == TOUCH && queue[k].id == id) {   /* moves not taken yet become one */
                if (queue[k].phase != 1) break;
                queue[k].x = x; queue[k].y = y; last[id].x = x; last[id].y = y;
                java_unlock();
                return;
            }
            if (up ? queued < EVENTS : queued + 8 < EVENTS) add_touch(id, up ? 3 : 1, x, y);
            if (up) last[id].down = 0;
        }
    }
    java_unlock();
}
unsigned game_touches(void) { return GET(touches); }
void game_key(unsigned key, int down) {
    java_lock();
    if (queued + 8 < EVENTS) queue[queued++] = (Event){ KEY, key, down, 0, 0, 0, 0, seconds(), "" };
    java_unlock();
}
void game_text(const char *s) {
    java_lock();
    if (queued + 8 < EVENTS) { Event *e = &queue[queued++]; *e = (Event){ .type = LETTERS }; snprintf(e->text, sizeof e->text, "%s", s); }
    java_unlock();
}
A(events) {
    uint32_t size, at = jni_buffer_at(JOBJ(N(0)), &size), p = at + 16, n = 0;
    if (size > 1024) size = 1024;
    if (!at || size < 64) return;
    memset(PTR(void, at), 0, size);
    java_lock();
    while (n < queued && p + 48 <= at + size) {
        const Event *e = &queue[n++];
        if (e->type == TOUCH) {
            const uint32_t w[] = { 0, e->id, (uint32_t)e->x, (uint32_t)e->y, (uint32_t)e->px, (uint32_t)e->py, 1 };
            for (uint32_t k = 0; k < 7; k++) stu32(p + 4 * k, w[k]);
            stf64(p + 28, e->time);
            stu32(p + 36, (uint32_t)e->phase); stu32(p + 40, 0xdeadbeef); stu32(p + 44, 0xdeadbeef);
            p += 48;
        } else if (e->type == LETTERS) {                         /* then 0: as they are, not a word that may still change */
            const uint32_t len = (uint32_t)strlen(e->text);
            stu32(p, LETTERS); stu32(p + 8, len); memcpy(PTR(void, p + 12), e->text, len);
            p += 12 + ((len + 3) & ~3u);
        } else {
            stu32(p, KEY); stu32(p + 4, e->id); stu32(p + 8, (uint32_t)e->phase); stf64(p + 16, e->time); stu32(p + 28, 0xdeadbeef);
            p += 32;
        }
    }
    memmove(queue, queue + n, (queued -= n) * sizeof *queue);
    java_unlock();
    stu32(at, n);
    j->ret = n != 0;
}

/* ---- the network: there is none. A request is told so between two frames. */
#define WAITING 64
static struct { JObj *o; uint64_t native; } failed[WAITING];
static unsigned failures;
A(request) { jni_set(j->self, "native", N(0), 0); SAY("request (not sent): %s", T(2)); }
A(request_start) {
    uint64_t native = jni_get(j->self, "native");
    java_lock();
    if (failures < WAITING) { failed[failures].o = jni_keep(j->self); failed[failures++].native = native; }
    java_unlock();
}
A(status) { j->ret = 2; }
A(offline) { TEXT("offline"); }

/* ---- Nimble, EA's services: messages between parts of the game, small stored values, and nobody at the other end */
#define RECEIVERS 64
static struct { char what[96]; JObj *o; } receivers[RECEIVERS], message[RECEIVERS];
static unsigned receiver_count, message_count;
A(callback) { jni_set(j->self, "id", N(0), 0); }
A(receive) {
    java_lock();
    if (receiver_count < RECEIVERS && N(1)) { snprintf(receivers[receiver_count].what, 96, "%s", T(0)); receivers[receiver_count++].o = jni_keep(JOBJ(N(1))); }
    java_unlock();
}
A(unreceive) {
    java_lock();
    for (unsigned k = 0; k < receiver_count;) if (receivers[k].o == JOBJ(N(0))) { jni_drop(receivers[k].o); receivers[k] = receivers[--receiver_count]; } else k++;
    java_unlock();
}
static void tell(const char *what, JObj *with) {
    java_lock();
    if (message_count < RECEIVERS) { snprintf(message[message_count].what, 96, "%s", what); message[message_count++].o = jni_keep(with); }
    java_unlock();
}
A(broadcast) { tell(T(0), JOBJ(N(1))); }
static void call_back(Ctx *c, JObj *to, uint64_t id, const char *what, JObj *with) {   /* nativeCallback(id, { what, with }) */
    uint64_t env = jni_env();
    uint32_t t = (uint32_t)ldu64((uint32_t)env);
    uint64_t arr = guest_apply(c, (uint32_t)ldu64(t + 8 * 172), 4, (uint64_t[]){ env, 2, ADDR(jni_class_object("java/lang/Object")), 0 });
    guest_apply(c, (uint32_t)ldu64(t + 8 * 174), 4, (uint64_t[]){ env, arr, 0, ADDR(jni_string(c, what)) });
    guest_apply(c, (uint32_t)ldu64(t + 8 * 174), 4, (uint64_t[]){ env, arr, 1, ADDR(with ? with : jni_new(c, "java/util/HashMap")) });
    jni_run(c, EA "bridge/BaseNativeCallback", "nativeCallback", to, 2, (uint64_t[]){ id, arr }, 0);
}
static void deliver(Ctx *c) {                                    /* what waited for the end of the frame; once more next time if there is more */
    java_lock();
    unsigned f = failures, m = message_count;
    java_unlock();
    for (; f; f--) {
        java_lock(); JObj *o = failed[0].o; uint64_t native = failed[0].native; memmove(failed, failed + 1, --failures * sizeof *failed); java_unlock();
        jni_run(c, TXN, "HttpTransactionError", o, 1, &native, 0);
        jni_drop(o);
    }
    for (; m; m--) {
        char what[96];
        java_lock(); memcpy(what, message[0].what, 96); JObj *with = message[0].o; memmove(message, message + 1, --message_count * sizeof *message); java_unlock();
        JObj *to[RECEIVERS];                                     /* one may leave while it is being told */
        unsigned n = 0;
        java_lock(); for (unsigned k = 0; k < receiver_count; k++) if (!strcmp(receivers[k].what, what)) to[n++] = jni_keep(receivers[k].o); java_unlock();
        SAY("message %s, for %u", what, n);
        uint32_t mark = jni_mark(c);
        for (unsigned k = 0; k < n; k++) { call_back(c, to[k], jni_get(to[k], "id"), what, with); jni_drop(to[k]); }
        jni_release(c, mark);
        jni_drop(with);
    }
}
A(component) {
    static const char *const kinds[][2] = { { "mtx", EA "mtx/INimbleMTX" }, { "og", EA "ILog" }, { "etwork", EA "INetwork" }, { "essage", EA "IMessage" }, { "racking", EA "tracking/ITracking" } };
    const char *cls = EA "NimbleComponent";
    for (unsigned k = 0; k < 5; k++) if (strstr(T(0), kinds[k][0])) { cls = kinds[k][1]; break; }
    SAY("service %s", T(0));
    j->ret = ADDR(jni_new(j->c, cls));
}
#define MAKES(name, cls) A(name) { j->ret = ADDR(jni_new(j->c, cls)); }
MAKES(new_mtx, EA "mtx/INimbleMTX") MAKES(new_log, EA "ILog") MAKES(new_network, EA "INetwork") MAKES(new_status, EA "Network$Status") MAKES(new_synergy, EA "ISynergyEnvironment")
A(store) { JObj *o = jni_new(j->c, EA "Persistence"); jni_set(o, "of", N(0), 1); j->ret = ADDR(o); }
/* only texts outlive the program: they go with the settings */
static JObj *stored;
A(store_set) {
    char k[300];
    snprintf(k, sizeof k, "nimble.%s.%s", jni_text(JOBJ(jni_get(j->self, "of"))), T(0));
    jni_set(stored, k, N(1), 1);
    if (!strcmp(jni_class_name(JOBJ(N(1))), "java/lang/String")) put_setting(k, T(1), 0);
}
A(store_get) {
    char k[300];
    snprintf(k, sizeof k, "nimble.%s.%s", jni_text(JOBJ(jni_get(j->self, "of"))), T(0));
    if ((j->ret = jni_get(stored, k))) return;
    java_lock(); Setting *s = setting(k, 0); char *t = s && s->text ? twin(s->text) : 0; java_unlock();
    if (t) TEXT(t);
    free(t);
}
A(error) { jni_set(j->self, "domain", N(0), 1); jni_set(j->self, "code", N(1), 0); jni_set(j->self, "message", N(2), 1); }
A(error_domain) { j->ret = jni_get(j->self, "domain"); }
A(error_code) { j->ret = jni_get(j->self, "code"); }
A(signed_out) { jni_run(j->c, CLOUD, "Native_AuthStatusChanged", j->self, 1, (uint64_t[]){ 0 }, 0); }

#define NO a_nothing                                             /* also "no", 0 and null */
static const JAnswer answers[] = {
    { SEXY "CrashlyticsNonFatalErrorLogger", "LogNonFatalError", a_log_error },
    { ACT, "FrameworkInfo_SysGetMainExpansionFilePath", a_obb }, { ACT, "expansionFileDelivered", a_yes }, { ACT, "isGooglePlayExpansionEnabled", a_yes },
    { ACT, "needsToUpdateDB", NO }, { ACT, "fetchExpansionFile", a_yes }, { ACT, "needToDownloadExpansionFile", NO }, { ACT, "getHasCrashReport", NO },
    { APP, "FrameworkInfo_SysGetMainExpansionFilePath", a_obb }, { APP, "UI_ProcessEvents", a_events }, { APP, "UI_DidRecieveFocus", NO },
    { APP, "Resources_GetAssetFileInfo", NO }, { APP, "Resources_GetAssetFileSize", a_minus_one },
    { APP, "Resources_GetResourceFolder", a_files }, { APP, "Resources_GetUserDataFolder", a_files }, { APP, "Resources_GetCacheDataFolder", a_files },
    { APP, "Resources_GetAppSupportDataFolder", a_files }, { APP, "Resources_GetExternalStorageDirectory", a_files }, { APP, "Device_GetCachesDir", a_files },
    { APP, "Resources_GetFileSystemBlockCount", a_blocks }, { APP, "Resources_GetFileSystemBlocksFree", a_blocks }, { APP, "Resources_GetFileSystemBlockSize", a_block_size },
    { APP, "Device_GetCurrentUIOrientation", a_orientation }, { APP, "Device_IsSupportedUIOrientation", a_yes }, { APP, "Device_IsTablet", NO },
    { APP, "Device_GetDeviceName", a_device }, { APP, "Device_ShowKeyboard", a_keyboard_show }, { APP, "Device_ShowNumericKeyboard", a_keyboard_show },
    { APP, "Device_HideKeyboard", a_keyboard_hide }, { APP, "Device_IsKeyboardShowing", a_keyboard_is }, { APP, "Device_KillApplication", NO },
    { APP, "Device_ExitToHome", NO }, { APP, "Device_ForceRotateToOrientation", NO },
    { APP, "Diag_GetDeviceID", a_device_id }, { APP, "Diag_GetMemoryUsed", a_memory_used }, { APP, "Diag_GetMemoryTotal", a_memory_total }, { APP, "Diag_GetMemoryAvailable", a_memory_available },
    { APP, "Diag_GetHardwareModel", a_device }, { APP, "Diag_GetOSVersion", a_os }, { APP, "Util_GetUUIDString", a_uuid },
    { APP, "Info_SysGetProductVersion", a_version }, { APP, "Info_SysGetProductVersionString", a_version_text },
    { APP, "Info_SysGetUserCurrencySymbol", a_currency }, { APP, "Info_SysGetUserCurrencyCode", a_currency_code }, { APP, "Info_SysGetPackageName", a_package },
    { APP, "Info_SysGetActivityName", a_activity_name }, { APP, "Info_SysGetUserLocale", a_locale }, { APP, "Info_SysGetCountryCodeString", a_country },
    { APP, "Info_SysGetIntentExtraDataString", NO }, { APP, "Web_SysOpenURL", NO },
    { APP, "Config_ConfigKeyExists", a_config_exists }, { APP, "Config_ConfigEraseKey", a_config_erase }, { APP, "Config_ConfigReadString", a_config_text },
    { APP, "Config_ConfigReadInteger", a_config_number }, { APP, "Config_ConfigReadBoolean", a_config_flag }, { APP, "Config_ConfigWriteString", a_config_set_text },
    { APP, "Config_ConfigWriteInteger", a_config_set_number }, { APP, "Config_ConfigWriteBoolean", a_config_set_number },
    { "FilePickerHelper", "setActivity", NO }, { "FilePickerHelper", "importFile", NO }, { "FilePickerHelper", "importFileToDir", NO },
    { "FilePickerHelper", "exportFile", NO }, { "FilePickerHelper", "exportFolder", NO }, { "FilePickerHelper", "importZip", NO },
    { VIEW, "Graphics_GetScreenSizeInPixels", a_screen }, { VIEW, "Graphics_GetScreenSizeInPoints", a_screen }, { VIEW, "Graphics_GetSafeRect", a_insets },
    { VIEW, "Graphics_IsOpenGLES20", a_yes }, { VIEW, "Graphics_CanSetGLViewScaleFactor", a_yes }, { VIEW, "Graphics_GetGLViewSysFBO", NO },
    { VIEW, "Graphics_SetGLViewScaleFactor", a_set_scale }, { VIEW, "Graphics_GetGLViewScaleFactor", a_get_scale }, { VIEW, "Graphics_SetFramerate", NO },
    { VIEW, "SetScreenSizeInPixels", NO }, { VIEW, "SetFocusState", NO },
    { "android/view/View", "getWidth", a_width }, { "android/view/View", "getHeight", a_height }, { "android/view/View", "getContext", a_get_context },
    { "android/view/View", "getHolder", a_get_holder }, { "android/view/View", "queueEvent", NO }, { "android/view/View", "requestFocus", a_yes },
    { "android/view/SurfaceHolder", "getSurface", a_get_surface }, { "android/view/Surface", "isValid", a_yes }, { "android/view/Surface", "getWidth", a_width }, { "android/view/Surface", "getHeight", a_height },
    { NOTIF, "createNotificationChannel", NO }, { NOTIF, "deleteNotificationChannel", NO }, { NOTIF, "removeScheduledNotification", NO }, { NOTIF, "removeAllScheduledNotifications", NO },
    { NOTIF, "removeScheduledNotificationsBySource", NO }, { NOTIF, "scheduleBasicNotification", NO }, { NOTIF, "getScheduledLocalNotificationsData", a_empty }, { NOTIF, "getTimezone", a_utc },
    { CLOUD, "Cloud_Connect", NO }, { CLOUD, "Cloud_attemptSilentSync", a_signed_out }, { CLOUD, "Cloud_RequestAuthCode", NO }, { CLOUD, "Cloud_SetPcpId", NO }, { CLOUD, "Cloud_SetAge", NO },
    { CLOUD, "Cloud_GetPcpId", a_empty }, { CLOUD, "Cloud_GetAge", a_empty },
    { PLAYC, "Play_IsConnected", NO }, { PLAYC, "Play_Connect", NO }, { PLAYC, "Play_Connect_Silent", NO }, { PLAYC, "Play_Disconnect", NO },
    { PLAYA, "Play_QueueAchievement_Percentage", NO }, { PLAYA, "Play_ResetAchievements", NO }, { PLAYA, "Play_ShowAchievementView", NO },
    { PLAYL, "Play_SubmitScoreToLeaderboard", NO }, { PLAYL, "Play_ShowLeaderboardView", NO }, { PLAYL, "Play_ShowLeaderboardViewAll", NO },
    { HTTP, "GetNetworkStatus", a_status }, { TXN, "<init>", a_request }, { TXN, "SetTimeout", NO }, { TXN, "SetRequestBody", NO }, { TXN, "Start", a_request_start }, { TXN, "Release", NO },
    { TXN, "GetStatusCode", NO }, { TXN, "GetResponseLength", NO }, { TXN, "GetStatusLine", a_offline }, { TXN, "GetResponseHeader", NO }, { TXN, "GetHumanReadableUrl", a_empty },
    { EA "Utility", "isNimbleAvailable", NO }, { EA "Utility", "getAppVersion", a_empty }, { EA "Utility", "getDeviceString", a_empty }, { EA "Utility", "getOsVersion", a_empty }, { EA "Utility", "getSDKVersion", a_empty },
    { EA "Utility", "registerReceiver", a_receive }, { EA "Utility", "unregisterReceiver", a_unreceive }, { EA "Utility", "sendBroadcastSerializable", a_broadcast },
    { EA "bridge/BaseNativeCallback", "<init>", a_callback }, { EA "bridge/BaseNativeCallback", "isAvailable", NO }, { EA "bridge/NimbleCppComponentRegistrar", "register", NO },
    { EA "PersistenceService", "getPersistenceForNimbleComponent", a_store }, { EA "Persistence", "setValue", a_store_set }, { EA "Persistence", "getValue", a_store_get }, { EA "Persistence", "setEncryption", NO },
    { EA "SynergyEnvironment", "getComponent", a_new_synergy }, { EA "ISynergyEnvironment", "isDataAvailable", NO }, { EA "SynergyEnvironment", "getSynergyId", a_empty }, { EA "SynergyEnvironment", "getEaDeviceId", a_empty },
    { EA "Error", "<init>", a_error }, { EA "Error", "getDomain", a_error_domain }, { EA "Error", "getCode", a_error_code },
    { EA "Nimble", "getComponent", a_component }, { EA "Nimble", "getApplicationEnvironment", NO }, { EA "Nimble", "getSynergyEnvironment", NO },
    { EA "mtx/NimbleMTX", "getComponent", a_new_mtx }, { EA "Log", "getComponent", a_new_log }, { EA "Network", "getComponent", a_new_network },
    { EA "INetwork", "getStatus", a_new_status }, { EA "INetwork", "isNetworkWifi", NO }, { "java/lang/Enum", "ordinal", NO },
    { EA "mtx/INimbleMTX", "refreshAvailableCatalogItems", NO }, { EA "mtx/INimbleMTX", "getRecoveredTransactions", NO }, { EA "mtx/INimbleMTX", "getPendingTransactions", NO }, { EA "mtx/INimbleMTX", "getAvailableCatalogItems", NO },
    { EA "ILog", "writeWithTitle", NO }, { EA "ILog", "write", NO }, { EA "ILog", "getThresholdLevel", NO }, { EA "Log", "getThresholdLevel", NO },
    { EA "ApplicationEnvironment", "getApplicationLanguageCode", a_empty }, { EA "ApplicationEnvironment", "getCarrier", a_empty }, { EA "ApplicationEnvironment", "getEAHardwareId", a_empty },
    { EA "ApplicationEnvironment", "getMACAddress", a_empty }, { EA "ApplicationEnvironment", "isDeviceRooted", NO }, { EA "Identity", "getAuthenticator", NO },
};

/* ---- start */
static void folders(const char *path) {
    char p[400];
    snprintf(p, sizeof p, "%s%s", guest_root, path);
    for (char *q = p + strlen(guest_root) + 1; ; q++) if (*q == '/' || !*q) {
        char was = *q;
        *q = 0; mkdir(p, 0755); *q = was;
        if (!was) break;
    }
}
static int step(Ctx *c, const char *cls, const char *name, JObj *self, int n, const uint64_t *arg, uint64_t *ret) {
    SAY("start: %s", name);
    int ok = jni_run(c, cls, name, self, n, arg, ret);
    if (!ok) SAY("the game has no %s", name);
    return ok;
}
static int library(Ctx *c, const char *name) {                   /* its constructors, then JNI_OnLoad */
    const GuestLib *l = guest_libs;
    while (l < guest_libs + guest_lib_count && strcmp(l->name, name)) l++;
    if (l == guest_libs + guest_lib_count) { SAY("%s is not in this program", name); return 0; }
    SAY("start: %s, %u constructors", name, (unsigned)l->init_count);
    guest_construct(name);
    uint32_t f = guest_symbol(l, "JNI_OnLoad");
    if (f && strcmp(name, "libc++_shared.so")) { SAY("start: JNI_OnLoad of %s", name); guest_apply(c, f, 2, (uint64_t[]){ jni_vm(), 0 }); }
    return 1;
}
static void pause_ms(unsigned ms) { struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000 }, left; nanosleep(&t, &left); }

static void drawing(Ctx *c) {                                    /* what GLSurfaceView's thread does */
    for (int k = 0; k < 2000 && !GET(ready) && !GET(stopping); k++) pause_ms(1);     /* the start may itself wait for this thread */
    if (host.picture && !host.picture(c)) { SAY("no picture"); SET(stopping, 1); }
    if (!GET(stopping)) {
        step(c, VIEW, "Native_onSurfaceCreated", is.view, 0, 0, 0);
        step(c, VIEW, "Native_onSurfaceChanged", is.view, 2, (uint64_t[]){ (uint32_t)host.width, (uint32_t)host.height }, 0);
        step(c, VIEW, "PumpMessageQueue", is.view, 0, 0, 0);
        pause_ms(250);
        uint32_t mark = jni_mark(c);
        call_back(c, 0, 1, "nimble.notification.componentIndependentSetupFinished", 0);
        jni_release(c, mark);
        tell("nimble.notification.networkStatusChange", 0);
        step(c, EA "bridge/NimbleCppApplicationLifeCycle", "onApplicationResume", 0, 0, 0, 0);
        SAY("start: first frame");
    }
    while (!GET(stopping)) {
        jni_run(c, VIEW, "PumpMessageQueue", is.view, 0, 0, 0);
        deliver(c);
        mods_frame(c);
        pad_frame(c);
        if (!jni_run(c, VIEW, "Native_onDrawFrame", is.view, 0, 0, 0)) { SAY("the game has no Native_onDrawFrame"); break; }
        if (host.show) host.show();
        uint32_t n = GET(frames) + 1;
        gl_frame(n);
        SET(frames, n);
        if (n == 1) SAY("start: first frame done");
        if (!(n % 128)) save_settings();
    }
    save_settings();
    SET(stopped, 1);
    RET(0);
}
unsigned game_frames(void) { return GET(frames); }
void game_stop(void) { SET(stopping, 1); }
int game_stopped(void) { return GET(stopped) != 0; }

/* ---- A text of the game's that never ends. On the console the typesetter sometimes went through millions of letters, until
 * there was no memory: more than it had noted down itself, as it keeps 24 bytes for each letter. So both numbers are compared
 * before the letters are gone through, and again at each of them; the smaller one is right, and the log gets what there was. */
enum { TEXT_SHAPE = 0x17ffd88, TEXT_RUN = 0x1823204, TEXT_LETTERS = 0x1823078, TEXT_GLYPHS = 0x1822f44 };
static uint32_t shape_text, text_faults;
static uint32_t text_end(uint32_t me) { uint32_t from = (uint32_t)ldu64(me + 0x5e8); return from == me + 0x5f1 ? from + 2 * ldu8(me + 0x5f0) : (uint32_t)ldu64(me + 0x5f0); }   /* a short one is kept inside */
static uint32_t text_noted(uint32_t me) { return ((uint32_t)ldu64(me + 0x618) - (uint32_t)ldu64(me + 0x610)) / 24; }
static void text_numbers(const char *what, uint32_t at, unsigned n) {
    char s[200];
    int k = 0;
    if (!at || !host_readable(at, 4 * n)) { SAY("  %s %#x, not readable", what, (unsigned)at); return; }
    for (unsigned i = 0; i < n && k < (int)sizeof s - 12; i++) k += snprintf(s + k, sizeof s - (size_t)k, " %08x", (unsigned)ldu32(at + 4 * i));
    SAY("  %s %#x:%s", what, (unsigned)at, s);
}
static void text_fault(Ctx *c, const char *when, uint32_t me, uint32_t now, uint32_t to) {
    if (text_faults++ >= 6) return;
    SAY("text: %s letter %u of %u, and %u are noted down; the typesetter is at %#x and the stack at %#x", when, (unsigned)now, (unsigned)to, (unsigned)text_noted(me), (unsigned)me, (unsigned)c->x[31]);
    text_numbers("its text", me + 0x5e0, 16); text_numbers("its runs", me + 0x550, 16); text_numbers("its places", me + 0x590, 16);
    const uint32_t run = (uint32_t)ldu64(me + 0x550);
    text_numbers("the run", run, 16);
    text_numbers("the letters", (uint32_t)ldu64(me + 0x5e8), 16);
    if (run && host_readable(run, 64)) text_numbers("the original", (uint32_t)ldu64(run + 0x20), 16);
}
static void text_shape(Ctx *c) {
    const uint32_t me = (uint32_t)c->x[0], from = (uint32_t)ldu64(me + 0x5e8), long_ = (text_end(me) - from) / 2, noted = text_noted(me);
    if (long_ != noted) {
        text_fault(c, "before", me, 0, long_);
        if (long_ > noted) { if (from == me + 0x5f1) stu8(me + 0x5f0, (uint8_t)noted); else stu64(me + 0x5f0, from + 2 * noted); }
    }
    guest_call(c, shape_text);
}
static void text_run(Ctx *c) {                                   /* in place of theirs: letters x1 to x2, one by one */
    const uint32_t me = (uint32_t)c->x[0], to = (uint32_t)c->x[2], sp = (uint32_t)c->x[31] - 128;
    for (uint32_t k = (uint32_t)c->x[1]; k < to; k++) {
        if (k >= text_noted(me)) { text_fault(c, "at", me, k, to); break; }
        Ctx d = *c;
        d.x[31] = sp; d.x[0] = me; d.x[1] = k; d.x[3] = sp + 16; d.x[4] = sp;
        guest_call(&d, guest_base + TEXT_LETTERS);
        d.x[31] = sp; d.x[0] = me; d.x[1] = k; d.x[2] = 1; d.x[3] = sp + 16; d.x[4] = ldu64(sp);
        guest_call(&d, guest_base + TEXT_GLYPHS);
    }
}
static void watch_text(void) {
    static const struct { uint32_t at, first; } same[] = { { TEXT_SHAPE, 0xd10243ff }, { TEXT_RUN, 0xd10203ff }, { TEXT_GLYPHS, 0xd10343ff } };
    for (unsigned k = 0; k < sizeof same / sizeof *same; k++) if (same[k].at >= guest_image_size || ldu32(guest_base + same[k].at) != same[k].first) { SAY("text: another version of the game, it is not watched"); return; }
    shape_text = guest_hook(guest_base + TEXT_SHAPE, guest_export(text_shape));
    SAY("text: watched, %d %d", shape_text != 0, guest_hook(guest_base + TEXT_RUN, guest_export(text_run)) != 0);
}

int game_start(const GameHost *h) {
    host = *h;
    scale = f2bits32(1);
    if (!guest_place()) { SAY("not enough memory"); return 0; }
    folders(GAME_FILES); folders(GAME_OBB);
    load_settings();
    find_obb();
    Ctx main, *c = &main;
    guest_first(c);
    static const char *const family[][2] = { { ACT, "android/app/Activity" }, { ACT2, ACT }, { "android/view/SurfaceView", "android/view/View" }, { VIEW, "android/view/SurfaceView" }, { EA "Network$Status", "java/lang/Enum" }, { EA "Error", "java/lang/Exception" } };
    for (unsigned k = 0; k < sizeof family / sizeof *family; k++) jni_class(family[k][0], family[k][1]);
    jni_answers(answers, sizeof answers / sizeof *answers);
#define MAKE(cls) jni_keep(jni_new(c, cls))
    is.activity = MAKE(ACT2); is.view = MAKE(VIEW); is.surface = MAKE("android/view/Surface"); is.holder = MAKE("android/view/SurfaceHolder"); is.app = MAKE(APP);
    is.http = MAKE(HTTP); is.cloud = MAKE(CLOUD); is.connect = MAKE(PLAYC); is.achievements = MAKE(PLAYA); is.leaderboard = MAKE(PLAYL); is.notification = MAKE(NOTIF);
    stored = MAKE("java/lang/Object");
    /* the mod comes last: it changes a game that has already registered its functions */
    if (!library(c, "libc++_shared.so") || !library(c, "libNimble.so") || !library(c, "libPVZ2.so") || !library(c, "libRFLib.so")) return 0;
    watch_text();
    mods_start();
    step(c, EA "bridge/NimbleCppApplicationLifeCycle", "onApplicationLaunch", 0, 1, (uint64_t[]){ 0 }, 0);
    uint64_t seven[7] = { ADDR(is.view), ADDR(is.http), ADDR(is.cloud), ADDR(is.connect), ADDR(is.achievements), ADDR(is.leaderboard), ADDR(is.notification) };
    uint32_t init = jni_native(APP, "Native_GameAppInitialize");
    SAY("start: Native_GameAppInitialize");
    if (!init) { SAY("the game has no Native_GameAppInitialize"); return 0; }
    /* nine arguments: the last goes on the stack */
    Ctx t = *c;
    t.x[0] = jni_env(); t.x[1] = ADDR(is.app);
    for (int k = 0; k < 6; k++) t.x[2 + k] = seven[k];
    t.x[31] -= 16; stu64((uint32_t)t.x[31], seven[6]);
    guest_call(&t, init);
    SAY("start: initialized %u", (unsigned)t.x[0] & 1);

    uint32_t self = guest_alloc(16), attr = guest_alloc(64);
    t = *c;
    void (*make_attr)(Ctx *) = guest_find_import("pthread_attr_init"), (*size)(Ctx *) = guest_find_import("pthread_attr_setstacksize"), (*create)(Ctx *) = guest_find_import("pthread_create");
    t.x[0] = attr; make_attr(&t);
    t.x[0] = attr; t.x[1] = 8u << 20; size(&t);
    threads_fixed_to = host.core; threads_fixed = (uint32_t)guest_export(drawing);
    t.x[0] = self; t.x[1] = attr; t.x[2] = threads_fixed; t.x[3] = 0; create(&t);
    if ((uint32_t)t.x[0]) { SAY("no drawing thread: error %u", (unsigned)t.x[0]); return 0; }
    step(c, ACT, "Native_createNativeApplicationLifecycleObserver", is.activity, 0, 0, 0);
    step(c, APP, "Native_applicationWillFinishLaunching", is.app, 1, (uint64_t[]){ ADDR(jni_string(c, "")) }, 0);
    step(c, APP, "Native_applicationDidFinishLaunching", is.app, 0, 0, 0);
    step(c, APP, "Native_NotifyAppRunning", is.app, 1, (uint64_t[]){ 1 }, 0);
    step(c, APP, "Native_applicationWillBecomeForeground", is.app, 0, 0, 0);
    step(c, APP, "Native_NotifySurfaceChange", is.app, 1, (uint64_t[]){ 1 }, 0);
    step(c, APP, "Native_applicationDidBecomeActive", is.app, 0, 0, 0);
    SET(ready, 1);
    return 1;
}
