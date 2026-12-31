/* bench/libc_guest.c on the console: its text must be the one a real ARM64 Linux gave (expected.txt). */
#include "host.h"
#include <coreinit/thread.h>
#include <coreinit/time.h>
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
    if (out) { fprintf(out, "%s\n", s); fflush(out); }
    s[90] = 0;                                                   /* the screen is narrower than the file */
    WHBLogPrint(s);
    WHBLogConsoleDraw();
}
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

static void run(const char *sd) {
    struct stat st;
    int k = 0;
    say("a64libc: Android's C library and threads on the Wii U");
    do snprintf(guest_root, sizeof guest_root, "%s/a64libc-%d", sd, k++); while (k < 100 && !stat(guest_root, &st));
    if (mkdir(guest_root, 0777)) { say("cannot make a folder on the SD card"); return; }
    if (!guest_load()) { say("not enough memory"); return; }
    guest_missing(missing);
    say("running...");
    OSTime t = OSGetTime();
    const char *text = PTR(char, guest_run("libc_test", 1, (uint64_t[]){ guest_alloc(1) }));
    say("ran in %d ms", (int)OSTicksToMilliseconds(OSGetTime() - t));
    compare(text, want_text, strstr(want_text, "== threads"));
    if (rmdir(guest_root)) say("the folder %s was not left empty", guest_root);
    say("running threads (if this never ends, that is the result)...");
    t = OSGetTime();
    text = PTR(char, guest_run("thread_test", 0, 0));
    say("ran in %d ms", (int)OSTicksToMilliseconds(OSGetTime() - t));
    compare(text, strstr(want_text, "== threads"), want_text + strlen(want_text));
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
