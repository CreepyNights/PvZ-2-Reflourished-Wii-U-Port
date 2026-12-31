/* Is a program with 90 MiB of code accepted when it is installed as a title? Nothing of any game in it: three
 * functions far from each other with nothing between them. The answer is on the screen and in title.txt. */
#include <coreinit/memorymap.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <coreinit/title.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>
#define FAR(n, next) int far##next(int); \
    __attribute__((noinline)) int far##n(int x) { return x > 1000 ? x : far##next(x * 10 + n); } \
    __asm__(".section .text\n.space 31457280, 0x60\n.previous");
FAR(1, 2) FAR(2, 3) FAR(3, 1)

static char path[200];
static void say(const char *fmt, ...) {
    char s[200];
    va_list v;
    va_start(v, fmt);
    vsnprintf(s, sizeof s, fmt, v);
    va_end(v);
    WHBLogPrint(s);
    WHBLogConsoleDraw();
    FILE *f = path[0] ? fopen(path, "a") : 0;
    if (f) { fprintf(f, "%s\n", s); fclose(f); }
}

int main(void) {
    WHBProcInit();
    WHBLogConsoleInit();
    int card = WHBMountSdCard();
    if (card) { snprintf(path, sizeof path, "%s/title.txt", WHBGetSdCardMountPath()); remove(path); }
    say("A title with 90 MiB of code: it has started");
    say("title %016llx, SD card %s", (unsigned long long)OSGetTitleID(), card ? "ready" : "NOT ready");
    say("functions at %08x %08x %08x", (unsigned)far1, (unsigned)far2, (unsigned)far3);
    int (*volatile f)(int) = far1;
    int a = f(0), b = far2(0), c = far3(0);
    say("calls: %d %d %d, %s", a, b, c, a == 1231 && b == 2312 && c == 3123 ? "right" : "WRONG");
    uint32_t got = 0;
    void *p[64];
    int n = 0;
    while (n < 64 && (p[n] = malloc(16u << 20))) { memset(p[n++], 1, 4096); got += 16; }
    for (int k = 0; k < n; k++) free(p[k]);
    say("memory left for the game: %u MiB", (unsigned)got);
    say("done: press HOME to leave");
    while (WHBProcIsRunning()) { WHBLogConsoleDraw(); OSSleepTicks(OSMillisecondsToTicks(50)); }
    if (card) WHBUnmountSdCard();
    WHBLogConsoleFree();
    WHBProcShutdown();
    return 0;
}
