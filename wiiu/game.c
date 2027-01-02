/* Starts the game on the console: its files are in the folder pvz2 of the SD card, and what happens is
 * written in pvz2.txt, and on the screen until the game draws there. */
#include "game.h"
#include "gl.h"
#include "heap.h"
#include "host.h"
#include "keyboard.h"
#include "pad.h"
#include "sound.h"
#include <coreinit/core.h>
#include <coreinit/debug.h>
#include <coreinit/energysaver.h>
#include <coreinit/exception.h>
#include <coreinit/filesystem_fsa.h>
#include <coreinit/launch.h>
#include <coreinit/mutex.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <malloc.h>
#include <math.h>
#include <padscore/kpad.h>
#include <padscore/wpad.h>
#include <proc_ui/procui.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sysapp/launch.h>
#include <vpad/input.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

static char path[200];
static int writes;
static OSMutex m;
static char lines[GL_ROWS][GL_COLUMNS + 1];                      /* the last ones, for the screen */
static unsigned written, drawn = ~0u;
/* The file is closed at once: the next step may hang the console. And it is written without asking for memory, which
 * is what the C library's files do: there may be none, or the thread that broke may have been in the middle of asking. */
static FSAClientHandle files;
static void append(const char *s, size_t n) {
    static char piece[4096] __attribute__((aligned(64)));
    FSAFileHandle f;
    if (FSAOpenFileEx(files, strchr(path, '/'), "a", 0x666, FS_OPEN_FLAG_NONE, 0, &f) < 0) return;
    for (size_t at = 0; at <= n; at += sizeof piece) {           /* the end of the line too */
        const size_t part = n + 1 - at < sizeof piece ? n + 1 - at : sizeof piece;
        memcpy(piece, s + at, part);
        if (at + part == n + 1) piece[part - 1] = '\n';
        if (FSAWriteFile(files, piece, 1, part, f, 0) < 0) break;
    }
    FSACloseFile(files, f);
}
static void line(const char *s) {
    OSLockMutex(&m);
    if (writes) append(s, strlen(s));
    for (size_t n; *s; s += n + (s[n] == '\n')) {
        n = strcspn(s, "\n");
        if (n) snprintf(lines[written++ % GL_ROWS], sizeof lines[0], "%.*s", (int)n, s);
    }
    OSUnlockMutex(&m);
}
static void say(const char *fmt, ...) {
    char s[500];
    va_list v;
    va_start(v, fmt);
    vsnprintf(s, sizeof s, fmt, v);
    va_end(v);
    line(s);
}
/* ---- what is seen until the game draws: a picture, which title.py took from the game's own files. The lines are for when
 * something goes wrong, for when there is no picture, and for who presses - */
static volatile int over;                                        /* nothing else is told, so that the reason stays on the screen */
static int front, reading;
static void look_for_front(void) {
    enum { SIZE = 1280 * 720 * 3 };
    FILE *f = fopen("fs:/vol/content/start.rgb", "rb");
    uint8_t *p = f ? memalign(64, SIZE) : 0;
    front = p && fread(p, 1, SIZE, f) == SIZE;
    if (f) fclose(f);
    if (!front) { free(p); return; }
    for (int k = 0; k < 2000 && !gl_front(p, 0); k++) OSSleepTicks(OSMillisecondsToTicks(5));
    free(p);
}
static void screen(void) {                                       /* only the main thread draws */
    static char rows[GL_ROWS][GL_COLUMNS + 1];
    if (front && !over && !reading) {
        static OSTime next;
        static int step;
        if (OSGetTime() >= next && gl_front(0, step)) { step++; next = OSGetTime() + OSMillisecondsToTicks(350); drawn = ~0u; }
        return;
    }
    if (drawn == written) return;
    OSLockMutex(&m);
    const unsigned n = written < GL_ROWS ? written : GL_ROWS, all = written;
    for (unsigned k = 0; k < n; k++) memcpy(rows[k], lines[(all - n + k) % GL_ROWS], sizeof rows[0]);
    OSUnlockMutex(&m);
    if (gl_text(rows, (int)n)) drawn = all;
}

static int heap_stuck(void) {                                    /* for how many seconds, and it tells by whom */
    unsigned s;
    const OSThread *t = heap_holder(&s);
    if (!t || s < 2) return 0;
    if (s > 4 && s % 30) return (int)s;
    say("somebody has been asking for memory for %u seconds:", s);
    guest_asked(threads_block((uint32_t)(uintptr_t)t->stackEnd + 64), 6);
    return (int)s;
}

static void missing(const char *name) { say("not provided: %s", name); }
static void state_of_things(void) {
    struct mallinfo a = mallinfo();
    say("%u MiB in use of %u, %u frames, %u MiB read from files in %u times and %u ms, %u C++ exceptions", (unsigned)a.uordblks >> 20, (unsigned)a.arena >> 20, game_frames(),
        (unsigned)(host_read >> 20), (unsigned)host_reads, (unsigned)(host_read_time / 1000000), (unsigned)host_thrown);
}

/* ---- crashes: the callback only takes notes and sets the broken thread aside; a thread of its own writes them */
static struct { const char *what; int asking; unsigned core; uint32_t pc, lr, sp, at, r[32]; } crash;
static OSThread reporter;
static uint8_t reporter_stack[64 << 10] __attribute__((aligned(16)));
/* The menu of HOME may not come any more, if what broke is needed for it: the button is looked at here too */
static void wait_home(void) {
    for (int k = 0, pressed = 0;; k++) {
        VPADStatus s;
        VPADReadError e;
        if (!pressed && VPADRead(VPAD_CHAN_0, &s, 1, &e) > 0 && e == VPAD_READ_SUCCESS && s.hold & VPAD_BUTTON_HOME) { pressed = k + 1; say("HOME"); SYSLaunchMenu(); }
        if (pressed && k - pressed == 250) { say("the console starts again"); OSForceFullRelaunch(); }   /* 5 seconds, and the game is still here */
        OSSleepTicks(OSMillisecondsToTicks(20));
    }
}
static void halted(void) {
    gl_crashed();
    over = 1;
    state_of_things();
    heap_tell(say);
    say("the game has stopped: press HOME to leave");
    wait_home();
}
static void crash_line(void) {
    char in[120] = "", from[120] = "";                           /* of the console's libraries; what is the game's comes after */
    OSGetSymbolName(crash.pc, in, sizeof in); OSGetSymbolName(crash.lr, from, sizeof from);
    in[sizeof in - 1] = from[sizeof from - 1] = 0;
    say("crash: %s on core %u at %#x, address %#x, in %s", crash.what, crash.core, (unsigned)crash.pc, (unsigned)crash.at, in);
    say("  from %#x, %s", (unsigned)crash.lr, from);
}
static void crash_path(void) {                                   /* who called that function of the console */
    uint32_t sp = crash.sp;
    for (int k = 0; k < 6 && !(sp & 3) && host_readable(sp, 8); k++) {
        const uint32_t up = *(const uint32_t *)(uintptr_t)sp;
        if (up <= sp || up - sp > 16u << 20 || up & 3 || !host_readable(up, 8)) break;
        const uint32_t at = ((const uint32_t *)(uintptr_t)up)[1];
        char s[120] = "";
        OSGetSymbolName(at, s, sizeof s);
        s[sizeof s - 1] = 0;
        say("  by %#x, %s", (unsigned)at, s);
        sp = up;
    }
}
static void warm(void) {                                         /* the C library asks for memory the first time that each thread uses it */
    char s[8];
    snprintf(s, sizeof s, "%d", 1);
}
static int report(int n, void *p) {                              /* it is made at the start, and waits for its time */
    (void)n; (void)p;
    warm();
    while (!crash.what) OSSuspendThread(&reporter);
    crash_line();
    if (crash.asking) say("  it was asking for memory, or giving it back");
    crash_path();
    guest_where(crash.pc, 0, 1);
    guest_where(crash.lr, crash.sp, 24);
    for (const uint32_t *r = crash.r; r < crash.r + 32; r += 8) say("  r%d: %08x %08x %08x %08x %08x %08x %08x %08x", (int)(r - crash.r), (unsigned)r[0], (unsigned)r[1], (unsigned)r[2], (unsigned)r[3], (unsigned)r[4], (unsigned)r[5], (unsigned)r[6], (unsigned)r[7]);
    guest_asked(threads_block(crash.sp), 15);
    state_of_things();
    heap_tell(say);
    crash_line();                                                /* again: the screen only has the last lines */
    say("the game has stopped: press HOME to leave");
    wait_home();
    return 0;
}
static BOOL crashed(const char *what, OSContext *o) {
    if (!crash.what) {
        gl_crashed();
        over = 1;
        crash.asking = heap_let_go();                            /* the others need it */
        crash.what = what; crash.core = OSGetCoreId(); crash.pc = o->srr0; crash.lr = o->lr; crash.sp = o->gpr[1]; crash.at = o->dar; memcpy(crash.r, o->gpr, sizeof crash.r);
        OSResumeThread(&reporter);
    }
    OSSuspendThread((OSThread *)o);
    return TRUE;
}
static BOOL crash_data(OSContext *o) { return crashed("data", o); }
static BOOL crash_code(OSContext *o) { return crashed("code", o); }
static BOOL crash_program(OSContext *o) { return crashed("instruction", o); }
static BOOL crash_align(OSContext *o) { return crashed("alignment", o); }
static void watch(void) {
    if (OSCreateThread(&reporter, (OSThreadEntryPointFn)report, 0, NULL, reporter_stack + sizeof reporter_stack, sizeof reporter_stack, 10, OS_THREAD_ATTRIB_AFFINITY_ANY)) OSResumeThread(&reporter);
    OSSetExceptionCallbackEx(OS_EXCEPTION_MODE_GLOBAL_ALL_CORES, OS_EXCEPTION_TYPE_DSI, crash_data);
    OSSetExceptionCallbackEx(OS_EXCEPTION_MODE_GLOBAL_ALL_CORES, OS_EXCEPTION_TYPE_ISI, crash_code);
    OSSetExceptionCallbackEx(OS_EXCEPTION_MODE_GLOBAL_ALL_CORES, OS_EXCEPTION_TYPE_PROGRAM, crash_program);
    OSSetExceptionCallbackEx(OS_EXCEPTION_MODE_GLOBAL_ALL_CORES, OS_EXCEPTION_TYPE_ALIGNMENT, crash_align);
}

static int picture(Ctx *c) { (void)c; gl_here(); return 1; }     /* without a GPU it goes on, and draws nothing */
static uint32_t away(void *p) { (void)p; gl_away(); return 0; }
static uint32_t back(void *p) { (void)p; gl_back(); drawn = ~0u; return 0; }

/* ---- how it goes: the main thread looks at what the others are at, and one that bothers nobody tells it */
static OSThread teller;
static uint8_t teller_stack[64 << 10] __attribute__((aligned(16)));
static volatile uint32_t looks;
static volatile int listen;                                      /* somebody asked for it: what was heard goes to pvz2.wav */
static void write_sound(void) {
    static uint8_t head[64] __attribute__((aligned(64)));
    const int16_t *from;
    uint32_t at, n;
    char name[sizeof path];
    FSAFileHandle f;
    if (!sound_keep(&from, &at, &n)) { say("there is no sound to write yet"); return; }
    snprintf(name, sizeof name, "%s", strchr(path, '/'));
    strcpy(name + strlen(name) - 4, ".wav");                      /* beside pvz2.txt */
    const uint32_t size = 2 * n, words[11] = { 0x52494646, __builtin_bswap32(size + 36), 0x57415645, 0x666d7420, 0x10000000, 0x01000200, 0x80bb0000, 0x00ee0200, 0x04001000, 0x64617461, __builtin_bswap32(size) };
    memcpy(head, words, sizeof words);
    int ok = writes && FSAOpenFileEx(files, name, "w", 0x666, FS_OPEN_FLAG_NONE, 0, &f) >= 0;
    if (ok) {
        static int16_t piece[16384] __attribute__((aligned(64)));
        ok = FSAWriteFile(files, head, 1, sizeof words, f, 0) >= 0;
        for (uint32_t k = 0; ok && k < n;) {
            uint32_t part = 0;
            while (part < 16384 && k < n) { piece[part++] = from[(at + k++) % n]; }
            ok = FSAWriteFile(files, piece, 2, part, f, 0) >= 0;
        }
        FSACloseFile(files, f);
    }
    sound_kept();
    say("the last ten seconds of sound %s", ok ? "are in pvz2.wav" : "could not be written");
}
static int telling(int n, void *p) {
    (void)n; (void)p;
    warm();
    for (uint32_t since = 0, k = 1, still = 0, was = 0;; k++) {
        OSSleepTicks(OSSecondsToTicks(1));
        if (over) return 0;
        if (listen) { listen = 0; write_sound(); }
        if (heap_stuck()) { if (k % 30 == 0) threads_report(say); continue; }
        const uint32_t now = looks;
        still = now == was ? still + 1 : 0; was = now;
        if (still == 4 || still == 20) { say("the main thread has done nothing for %u seconds", (unsigned)still); threads_report(say); }
        if (k % 30) continue;
        state_of_things();
        heap_tell(say);
        gl_tell();
        sound_tell();
        guest_noted(now - since, 16);
        since = now;
    }
}

static volatile int state;                                       /* 1 started, 2 could not */
static int starting(int n, void *p) {
    static const GameHost host = { .width = 1280, .height = 720, .picture = picture, .show = gl_show, .core = GL_CORE };
    (void)n;
    if (p && !gl_ready()) say("the graphics cannot start");
    if (!writes) return 0;
    state = game_start(&host) ? 1 : 2;
    say(state == 1 ? "the game has started" : "the game could not start");
    state_of_things();
    if (state == 1) guest_missing(missing);
    return 0;
}

/* ---- the controllers: the GamePad, whose screen is the finger, and the Pro and Classic ones */
typedef struct { unsigned held; float x[4]; } Hands;             /* the sticks: left and right, across and up */
enum { STICKS = 1 << 20 };                                       /* both sticks are pressed, which is not for the game */
static void joined(Hands *h, const Hands *o) {                   /* all of them play */
    h->held |= o->held;
    for (int k = 0; k < 4; k++) if (fabsf(o->x[k]) > fabsf(h->x[k])) h->x[k] = o->x[k];
}
static const struct { uint32_t gamepad, pro; unsigned is; } buttons[] = {   /* those of the Classic have the same numbers */
    { VPAD_BUTTON_A, WPAD_PRO_BUTTON_A, PAD_A }, { VPAD_BUTTON_B, WPAD_PRO_BUTTON_B, PAD_B }, { VPAD_BUTTON_X, WPAD_PRO_BUTTON_X, PAD_X }, { VPAD_BUTTON_Y, WPAD_PRO_BUTTON_Y, PAD_Y },
    { VPAD_BUTTON_L, WPAD_PRO_BUTTON_L, PAD_L }, { VPAD_BUTTON_R, WPAD_PRO_BUTTON_R, PAD_R }, { VPAD_BUTTON_ZL, WPAD_PRO_BUTTON_ZL, PAD_ZL }, { VPAD_BUTTON_ZR, WPAD_PRO_BUTTON_ZR, PAD_ZR },
    { VPAD_BUTTON_PLUS, WPAD_PRO_BUTTON_PLUS, PAD_PLUS }, { VPAD_BUTTON_MINUS, WPAD_PRO_BUTTON_MINUS, PAD_MINUS }, { VPAD_BUTTON_UP, WPAD_PRO_BUTTON_UP, PAD_UP }, { VPAD_BUTTON_DOWN, WPAD_PRO_BUTTON_DOWN, PAD_DOWN },
    { VPAD_BUTTON_LEFT, WPAD_PRO_BUTTON_LEFT, PAD_LEFT }, { VPAD_BUTTON_RIGHT, WPAD_PRO_BUTTON_RIGHT, PAD_RIGHT },
};
static void others(Hands *h) {
    static struct { Hands h; int since, kind; } last[4];         /* between two of its messages a controller is as it was */
    for (int n = 0; n < 4; n++) {
        KPADStatus s;
        KPADError e = KPAD_ERROR_OK;
        if (KPADReadEx((KPADChan)n, &s, 1, &e) && e == KPAD_ERROR_OK) {
            const int pro = s.extensionType == WPAD_EXT_PRO_CONTROLLER, classic = s.extensionType == WPAD_EXT_CLASSIC || s.extensionType == WPAD_EXT_MPLUS_CLASSIC;
            const uint32_t held = pro ? s.pro.hold : classic ? s.classic.hold : 0;
            const KPADVec2D l = pro ? s.pro.leftStick : s.classic.leftStick, r = pro ? s.pro.rightStick : s.classic.rightStick;
            last[n].h = (Hands){ 0 }; last[n].since = 0;
            if (pro || classic) last[n].h = (Hands){ 0, { l.x, l.y, r.x, r.y } };
            for (unsigned k = 0; k < sizeof buttons / sizeof *buttons; k++) if (held & buttons[k].pro) last[n].h.held |= buttons[k].is;
            if (pro && (held & (WPAD_PRO_BUTTON_STICK_L | WPAD_PRO_BUTTON_STICK_R)) == (WPAD_PRO_BUTTON_STICK_L | WPAD_PRO_BUTTON_STICK_R)) last[n].h.held |= STICKS;
            if (last[n].kind != pro + 2 * classic) { last[n].kind = pro + 2 * classic; if (last[n].kind) say("controller %d is a %s", n + 1, pro ? "Pro" : "Classic"); }
        } else if (++last[n].since > 15) last[n].h.held = 0, memset(last[n].h.x, 0, sizeof last[n].h.x);
        joined(h, &last[n].h);
    }
}

/* ---- what they do. What begins on the keyboard, when there is one, is not for the game */
_Static_assert(KEYS_ROWS == GL_BANDS && KEYS_ROW == GL_BAND && KEYS_W == GL_LINE, "the keyboard is drawn in bands");
enum { ENTER = 66, BACKSPACE = 67 };                             /* Android's keys */
static int keyboard, asked;                                      /* it is on the screen; how many times in a row the game wanted it there */
static int keys_finger, keys_x, keys_y;
static void press(unsigned key) { game_key(key, 1); game_key(key, 0); }
static void keyboard_off(const char *why) {
    say("the keyboard is closed: %s", why);
    keyboard = asked = 0;
    gl_over(0, 0);
}
static void typing(unsigned held, int x, int y) {
    const char *s = keys_input((uint32_t)OSTicksToMilliseconds(OSGetTime()), held, x, y);
    if (s && *s == '\b') press(BACKSPACE);
    else if (s && *s != '\n') game_text(s);
    else if (s) { game_keyboard_closed(); press(ENTER); keyboard_off("it is done"); return; }
    gl_over(keys_pixels[0], keys_changed());
}
static unsigned keys_of(const Hands *h) {
    static const struct { unsigned is, key; } keys[] = {
        { PAD_LEFT, KEYS_LEFT }, { PAD_RIGHT, KEYS_RIGHT }, { PAD_UP, KEYS_UP }, { PAD_DOWN, KEYS_DOWN }, { PAD_A, KEYS_PRESS }, { PAD_B, KEYS_ERASE }, { PAD_Y, KEYS_SPACE }, { PAD_X, KEYS_SHIFT }, { PAD_PLUS, KEYS_DONE },
    };
    unsigned r = (h->x[0] < -.5f ? KEYS_LEFT : h->x[0] > .5f ? KEYS_RIGHT : 0) | (h->x[1] < -.5f ? KEYS_DOWN : h->x[1] > .5f ? KEYS_UP : 0);
    for (unsigned k = 0; k < sizeof keys / sizeof *keys; k++) if (h->held & keys[k].is) r |= keys[k].key;
    return r;
}
static void touched(const VPADTouchData *t) {
    static int down, x, y, ours, touches;                        /* ours: it began on the keyboard */
    const int now = t && t->touched && !(t->validity & 3), some = t && t->touched, begins = now && !down, was_x = x, was_y = y;
    if (now) { x = t->x; y = t->y; }
    if (begins) {
        if (!touches++) say("the first touch: %d, %d", x, y);
        ours = keyboard && y >= KEYS_TOP;
        if (keyboard && !ours) { game_keyboard_closed(); keyboard_off("a touch outside it"); }   /* as in Android; if it was on the letters, the game asks again */
    }
    if (!ours) {
        if (begins || (now && (x != was_x || y != was_y))) game_touch(1, !begins, x, y);
        if (down && !some) game_touch(1, 3, x, y);
    }
    down = some ? down || now : 0;
    keys_finger = ours && down; keys_x = x; keys_y = y;
}
static void input(void) {
    static VPADStatus s;                                         /* as it was, when nothing new has arrived */
    static Hands was;
    static unsigned ignored;                                     /* what the keyboard was closed with is still held */
    VPADReadError e = VPAD_READ_SUCCESS;
    VPADTouchData t;
    if (VPADRead(VPAD_CHAN_0, &s, 1, &e) <= 0 && e != VPAD_READ_NO_SAMPLES) memset(&s, 0, sizeof s);   /* it is off, or far away: others may be playing */
    VPADGetTPCalibratedPoint(VPAD_CHAN_0, &t, &s.tpNormal);      /* to 1280 x 720 */
    Hands h = { 0, { s.leftStick.x, s.leftStick.y, s.rightStick.x, s.rightStick.y } };
    for (unsigned k = 0; k < sizeof buttons / sizeof *buttons; k++) if (s.hold & buttons[k].gamepad) h.held |= buttons[k].is;
    if ((s.hold & (VPAD_BUTTON_STICK_L | VPAD_BUTTON_STICK_R)) == (VPAD_BUTTON_STICK_L | VPAD_BUTTON_STICK_R)) h.held |= STICKS;
    others(&h);

    asked = game_keyboard() ? asked + 1 : 0;
    if (keyboard && !asked) keyboard_off("the game does not need it");
    if (!keyboard && asked >= 3) { keys_open(); keyboard = 1; }   /* when it starts, the game asks for it and changes its mind at once */
    touched(&t);

    const unsigned pressed = h.held & ~was.held;
    was = h;
    if (pressed & STICKS) { say("somebody pressed both sticks"); listen = 1; gl_inspect(); }
    if (pressed & PAD_MINUS && !game_frames()) { reading = !reading; drawn = ~0u; }
    if (keyboard) { ignored = ~0u; typing(keys_of(&h) | (keys_finger ? KEYS_TOUCH : 0), keys_x, keys_y); pad_set(0, 0, 0, 0, 0); }
    else {
        ignored &= h.held;
        pad_set(h.held & ~ignored & ~STICKS, h.x[0], h.x[1], h.x[2], h.x[3]);
    }
}

/* Do interruptions spoil the carry (see recomp/carry.py) or what takes its place, cr5? For the log */
static void carries(const char *when) {
    unsigned lost = 0, lost5 = 0, tries = 0;
    for (const OSTime end = OSGetTime() + OSMillisecondsToTicks(200); OSGetTime() < end;) for (int k = 0; k < 1000; k++, tries++) {
        uint32_t x, cr;
        __asm__ volatile("crset 20\n\taddic %0,%2,-1\n\t.rept 60\n\tnop\n\t.endr\n\tmfxer %0\n\tmfcr %1" : "=&r"(x), "=r"(cr) : "b"(1) : "xer", "cr5");
        lost += !(x >> 29 & 1);
        lost5 += !(cr >> 11 & 1);
    }
    say("carries %s: %u of %u lost; in cr5, %u", when, lost, tries, lost5);
}

int main(void) {
    WHBProcInit();
    OSInitMutex(&m);
    int card = WHBMountSdCard();
    files = FSAAddClient(NULL);
    snprintf(guest_root, sizeof guest_root, "%s/pvz2", card ? WHBGetSdCardMountPath() : "fs:/vol/nowhere");
    if (card) { mkdir(guest_root, 0777); snprintf(path, sizeof path, "%s/pvz2.txt", WHBGetSdCardMountPath()); }
    FILE *f = card && files > 0 ? fopen(path, "w") : 0;
    if (f) writes = !fclose(f);
    say("PvZ2 Reflourished on the Wii U: the start");
    say("%u MiB of memory", (unsigned)mallinfo().arena >> 20);
    if (!writes) say("the SD card cannot be written");
    host_say = line;
    host_halt = halted;
    watch();
    IMDisableDim();                                              /* it would begin after five minutes: who only touches the screen presses no button */
    OSSetThreadPriority(OSGetCurrentThread(), 15);               /* it does little, and the threads that it shares its core with a lot */
    int screens = gl_start();
    if (!screens) say("there are no graphics");
    ProcUIRegisterCallback(PROCUI_CALLBACK_RELEASE, away, NULL, 100);
    ProcUIRegisterCallback(PROCUI_CALLBACK_ACQUIRE, back, NULL, 100);
    WPADEnableURCC(TRUE);                                        /* the Pro Controller */
    KPADInit();
    carries("before the sound");
    sound_start();
    carries("with the sound");
    static OSThread th;
    uint32_t size = 8u << 20;                                    /* recompiled code uses more stack than the original */
    void *stack = memalign(16, size);
    int ok = stack && OSCreateThread(&th, (OSThreadEntryPointFn)starting, 0, screens ? (char *)&th : NULL, (uint8_t *)stack + size, size, 16, OS_THREAD_ATTRIB_AFFINITY_CPU1);
    if (ok) OSResumeThread(&th);
    if (ok && OSCreateThread(&teller, (OSThreadEntryPointFn)telling, 0, NULL, teller_stack + sizeof teller_stack, sizeof teller_stack, 24, OS_THREAD_ATTRIB_AFFINITY_ANY)) OSResumeThread(&teller);
    if (ok && screens) look_for_front();
    OSTime since = OSGetTime();
    unsigned before = 0, next = 0;
    int told = 0;
    static const int after[10] = { 4, 8, 15, 25, 40, 60, 90, 120, 180, 300 };   /* seconds; loading the first time is always long */
    while (WHBProcIsRunning()) {
        threads_look(); looks++;
        if (!over) input();
        if (state == 2 || told > 5) reading = 1;
        screen();
        unsigned f = game_frames();
        int ms = (int)OSTicksToMilliseconds(OSGetTime() - since);
        if (f != before) {
            if (!before || f >= next) { say("%u frames made", f); state_of_things(); next = f * 4; }
            before = f; since = OSGetTime(); told = 0;
        } else if (ok && !over && told < 10 && ms > 1000 * (before > 1 ? after[told] : 30 * (told + 1))) {
            say("no new frame for %d seconds", ms / 1000);
            state_of_things();
            if (++told <= 4 || told == 10) threads_report(say);   /* more than once: what repeats itself is what it is stuck in */
        }
        OSSleepTicks(OSMillisecondsToTicks(16));
    }
    gl_leave();
    game_stop();
    for (int k = 0; k < 100 && state == 1 && !game_stopped(); k++) OSSleepTicks(OSMillisecondsToTicks(20));
    sound_end();
    OSLockMutex(&m); writes = 0; OSUnlockMutex(&m);              /* other threads may still have something to say */
    if (card) WHBUnmountSdCard();
    WHBProcShutdown();
    return 0;
}
