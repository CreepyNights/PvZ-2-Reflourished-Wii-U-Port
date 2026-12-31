/* bench/libc_guest.c on the console: its text must be the one a real ARM64 Linux gave (expected.txt). */
#include "host.h"
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

__asm__(".section .rodata\n.global want_text\nwant_text: .incbin \"../build/libc/expected.txt\"\n.byte 0\n.previous\n");
extern const char want_text[];

static FILE *out;
static void say(const char *fmt, ...) {
    char s[400];
    va_list v;
    va_start(v, fmt);
    vsnprintf(s, sizeof s, fmt, v);
    va_end(v);
    if (out) { fprintf(out, "%s\n", s); fflush(out); fsync(fileno(out)); }
    s[90] = 0;                                                   /* the screen is narrower than the file */
    WHBLogPrint(s);
    WHBLogConsoleDraw();
}
static void line(const char *s) { say("%s", s); }
static void missing(const char *name) { say("no import: %s", name); }

static void compare(const char *got, const char *want, const char *end) {
    int line = 0, bad = 0;
    while (*got && want < end) {
        int a = (int)strcspn(got, "\n"), b = (int)strcspn(want, "\n");
        line++;
        if ((a != b || memcmp(got, want, (uint32_t)a)) && ++bad <= 60) say("line %d: %.*s\n   expected: %.*s", line, a > 150 ? 150 : a, got, b > 150 ? 150 : b, want);
        got += a + (got[a] != 0);
        want += b + (want[b] != 0);
    }
    if (*got || want + strspn(want, "\n") < end) { bad++; say("the two texts do not end at the same line"); }
    say("%d of %d lines equal", line - bad, line);
}

static volatile int done;
static const char *volatile result;                              /* grows while the test runs */
static int threads(int n, void *p) {
    (void)n; (void)p;
    result = PTR(char, guest_run("thread_progress", 0, 0));
    guest_run("thread_test", 0, 0);
    done = 1;
    return 0;
}

static void run(const char *sd) {
    struct stat st;
    OSTime t;
    int k = 0;
    say("a64libc: Android's C library and threads on the Wii U");
    do snprintf(guest_root, sizeof guest_root, "%s/a64libc-%d", sd, k++); while (k < 100 && !stat(guest_root, &st));
    if (mkdir(guest_root, 0777)) { say("cannot make a folder on the SD card"); return; }
    host_say = line;
    if (!guest_load()) { say("not enough memory"); return; }
    guest_missing(missing);
    say("running...");
    t = OSGetTime();
    const char *text = PTR(char, guest_run("libc_test", 1, (uint64_t[]){ guest_alloc(1) }));
    say("ran in %d ms", (int)OSTicksToMilliseconds(OSGetTime() - t));
    compare(text, want_text, strstr(want_text, "== threads"));
    if (rmdir(guest_root)) say("the folder %s was not left empty", guest_root);
    say("running threads...");
    t = OSGetTime();
    static OSThread th;
    void *stack = memalign(16, 1 << 20);
    if (!stack || !OSCreateThread(&th, (OSThreadEntryPointFn)threads, 0, NULL, (uint8_t *)stack + (1 << 20), 1 << 20, 16, OS_THREAD_ATTRIB_AFFINITY_CPU1)) { say("no thread for the test"); return; }
    done = 0;
    OSResumeThread(&th);
    int seen = 0, still = 0;
    while (!done) {
        OSSleepTicks(OSMillisecondsToTicks(100));
        const char *at = result ? result : "";
        for (int n; (n = (int)strcspn(at + seen, "\n")) && at[seen + n]; seen += n + 1) { say("  %.*s", n, at + seen); still = 0; }
        if (++still == 200) { say("nothing new for 20 seconds; the threads are:"); threads_report(say); say("stopped waiting"); return; }
    }
    say("ran in %d ms", (int)OSTicksToMilliseconds(OSGetTime() - t));
    compare(result, strstr(want_text, "== threads"), want_text + strlen(want_text));
}

int main(void) {
    char path[256];
    WHBProcInit();
    WHBLogConsoleInit();
    if (WHBMountSdCard()) {
        snprintf(path, sizeof path, "%s/a64libc.txt", WHBGetSdCardMountPath());
        out = fopen(path, "w");
        run(WHBGetSdCardMountPath());
        if (out) { fclose(out); out = NULL; WHBLogPrint("saved to a64libc.txt on the SD card"); }
    } else WHBLogPrint("no SD card");
    WHBLogPrint("done; press HOME to leave");
    while (WHBProcIsRunning()) {
        WHBLogConsoleDraw();
        OSSleepTicks(OSMillisecondsToTicks(50));
    }
    WHBUnmountSdCard();
    WHBLogConsoleFree();
    WHBProcShutdown();
    return 0;
}
