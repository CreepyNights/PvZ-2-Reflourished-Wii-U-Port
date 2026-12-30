/* Times each kernel, native and recompiled, on the console; shows and saves the result. */
#include "guest.h"
#include "kernels.h"
#include <coreinit/memdefaultheap.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

static FILE *out;
static void say(const char *fmt, ...) {
    char s[200];
    va_list v;
    va_start(v, fmt);
    vsnprintf(s, sizeof s, fmt, v);
    va_end(v);
    WHBLogPrint(s);
    WHBLogConsoleDraw();
    if (out) fprintf(out, "%s\n", s);
}

/* The default heap already owns all of MEM2, so the base heap reports nothing free: ask by allocating. */
static uint32_t largest_block(void) {
    uint32_t lo = 0, hi = 2047;                                  /* MiB */
    while (lo < hi) {
        uint32_t mid = (lo + hi + 1) / 2;
        void *p = MEMAllocFromDefaultHeapEx(mid << 20, 64);
        if (p) { MEMFreeToDefaultHeap(p); lo = mid; } else hi = mid - 1;
    }
    return lo;
}

static void run_all(void) {
    say("a64bench: ARM64 code recompiled for the Wii U");
    say("largest free block: %u MiB", (unsigned)largest_block());
    if (!guest_load()) { say("not enough memory for the guest image"); return; }
    say("%-11s %10s %12s %8s", "kernel", "native ms", "recompiled", "ratio");
    for (int i = 0; i < NKERNELS; i++) {
        uint32_t mem = guest_alloc(kernels[i].bytes);
        if (!mem) { say("%s: no memory", kernels[i].name); continue; }
        uint64_t args[] = { mem, kernels[i].n, kernels[i].frames };
        /* once untimed: fills the caches, and in an emulator compiles the code first */
        uint64_t warm[] = { mem, kernels[i].n, 2 };
        kernels[i].native((void *)mem, kernels[i].n, 2);
        guest_run(kernels[i].name, 3, warm);
        OSTime t0 = OSGetTime();
        uint32_t want = kernels[i].native((void *)mem, kernels[i].n, kernels[i].frames);
        OSTime t1 = OSGetTime();
        uint32_t got = (uint32_t)guest_run(kernels[i].name, 3, args);
        OSTime t2 = OSGetTime();
        double a = (double)OSTicksToMicroseconds(t1 - t0) / 1000.0, b = (double)OSTicksToMicroseconds(t2 - t1) / 1000.0;
        say("%-11s %10.1f %12.1f %7.2fx %s", kernels[i].name, a, b, a > 0 ? b / a : 0.0, want == got ? "" : "WRONG RESULT");
    }
}

int main(void) {
    char path[256];
    WHBProcInit();
    WHBLogConsoleInit();
    if (WHBMountSdCard()) {
        snprintf(path, sizeof path, "%s/a64bench.txt", WHBGetSdCardMountPath());
        out = fopen(path, "w");
    }
    run_all();
    if (out) { fclose(out); out = NULL; WHBLogPrint("saved to a64bench.txt on the SD card"); }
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
