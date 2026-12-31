/* Starts the game on the console: its files are in the folder pvz2 of the SD card, and what happens is
 * written on the screen and in pvz2.txt. Until there are graphics, the screen only shows that text. */
#include "game.h"
#include <coreinit/mutex.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <vpad/input.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#define LINES 64
static char path[200];
static int writes;
static OSMutex m;
static char lines[LINES][100];                                   /* for the screen, which only the main thread touches */
static unsigned written, shown;
static void line(const char *s) {
    OSLockMutex(&m);
    FILE *f = writes ? fopen(path, "a") : 0;                     /* closed at once: the next step may hang the console */
    if (f) { fprintf(f, "%s\n", s); fclose(f); }
    snprintf(lines[written++ % LINES], sizeof lines[0], "%.90s", s);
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
static void screen(void) {
    char s[100];
    int more;
    do {
        OSLockMutex(&m);
        if (written - shown > LINES) shown = written - LINES;
        if ((more = shown != written)) memcpy(s, lines[shown++ % LINES], sizeof s);
        OSUnlockMutex(&m);
        if (more) WHBLogPrint(s);
    } while (more);
    WHBLogConsoleDraw();
}
static void missing(const char *name) { say("not provided: %s", name); }

static volatile int state;                                       /* 1 started, 2 could not */
static int starting(int n, void *p) {
    static const GameHost host = { .width = 1280, .height = 720 };
    (void)n; (void)p;
    state = game_start(&host) ? 1 : 2;
    say(state == 1 ? "the game has started" : "the game could not start");
    if (state == 1) guest_missing(missing);
    return 0;
}

static void input(void) {
    static int down, x, y;
    VPADStatus s;
    VPADReadError e;
    if (VPADRead(VPAD_CHAN_0, &s, 1, &e) <= 0 || e != VPAD_READ_SUCCESS) return;
    VPADTouchData t;
    VPADGetTPCalibratedPoint(VPAD_CHAN_0, &t, &s.tpNormal);      /* to 1280 x 720 */
    int now = t.touched && !(t.validity & 3);
    if (now) {
        int phase = down ? 1 : 0;
        if (!down || t.x != x || t.y != y) game_touch(1, phase, t.x, t.y);
        x = t.x; y = t.y;
    } else if (down && !t.touched) game_touch(1, 3, x, y);
    down = t.touched ? down || now : 0;
    if (s.trigger & VPAD_BUTTON_B) game_key(4, 1);               /* Android's "back" */
    if (s.release & VPAD_BUTTON_B) game_key(4, 0);
}

int main(void) {
    WHBProcInit();

    WHBLogConsoleInit();
    OSInitMutex(&m);
    int card = WHBMountSdCard();
    snprintf(guest_root, sizeof guest_root, "%s/pvz2", card ? WHBGetSdCardMountPath() : "fs:/vol/nowhere");
    if (card) { mkdir(guest_root, 0777); snprintf(path, sizeof path, "%s/pvz2.txt", WHBGetSdCardMountPath()); }
    FILE *f = card ? fopen(path, "w") : 0;
    if (f) writes = !fclose(f);
    say("PvZ2 Reflourished on the Wii U: the start");
    if (!writes) say("the SD card cannot be written");
    host_say = line;
    static OSThread th;
    uint32_t size = 8u << 20;                                    /* recompiled code uses more stack than the original */
    void *stack = memalign(16, size);
    int ok = stack && writes && OSCreateThread(&th, (OSThreadEntryPointFn)starting, 0, NULL, (uint8_t *)stack + size, size, 16, OS_THREAD_ATTRIB_AFFINITY_CPU1);
    if (ok) OSResumeThread(&th);
    OSTime since = OSGetTime();
    unsigned before = 0;
    int told = 0;
    while (WHBProcIsRunning()) {
        input();
        screen();
        unsigned f = game_frames();
        int ms = (int)OSTicksToMilliseconds(OSGetTime() - since);
        if (f != before) { if (!before) say("frames are being made"); before = f; since = OSGetTime(); told = 0; }
        else if (ok && !told && ms > 30000) { told = 1; say("nothing new for 30 seconds; the threads:"); threads_report(say); }
        OSSleepTicks(OSMillisecondsToTicks(16));
    }
    game_stop();
    for (int k = 0; k < 100 && state == 1 && !game_stopped(); k++) OSSleepTicks(OSMillisecondsToTicks(20));
    if (card) WHBUnmountSdCard();
    WHBLogConsoleFree();
    WHBProcShutdown();
    return 0;
}
