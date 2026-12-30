/* Runs every kernel natively and recompiled and compares the results. */
#include "guest.h"
#include "kernels.h"
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    int bad = 0;
    if (!guest_load()) return 2;
    if (argc == 4) {                                             /* index, n|r, frames: one run, for count.sh */
        int i = atoi(argv[1]);
        uint64_t args[] = { guest_alloc(kernels[i].bytes), kernels[i].n / 8, (uint64_t)atoi(argv[3]) };
        if (argv[2][0] == 'n') kernels[i].native((void *)(uintptr_t)args[0], (uint32_t)args[1], (uint32_t)args[2]);
        else guest_run(kernels[i].name, 3, args);
        return 0;
    }
    static const struct { double in; uint32_t s, u; } cv[] = {   /* what ARM64 documents for fcvtzs / fcvtzu */
        { __builtin_nan(""), 0, 0 }, { __builtin_inf(), 0x7fffffff, 0xffffffff }, { -__builtin_inf(), 0x80000000, 0 },
        { 2147483648.0, 0x7fffffff, 0x80000000 }, { -2147483649.0, 0x80000000, 0 }, { -1.9, 0xffffffff, 0 }, { 5e9, 0x7fffffff, 0xffffffff } };
    for (unsigned i = 0; i < sizeof cv / sizeof *cv; i++) {
        volatile double v = cv[i].in;
        if (fcvtzs32(v) != cv[i].s || fcvtzu32(v) != cv[i].u) { printf("conversion %u DIFFERENT\n", i); bad = 1; }
    }
    for (int i = 0; i < NKERNELS; i++) {
        uint32_t mem = guest_alloc(kernels[i].bytes), frames = kernels[i].frames / 10;
        uint32_t want = kernels[i].native((void *)(uintptr_t)mem, kernels[i].n, frames);
        uint64_t args[] = { mem, kernels[i].n, frames };
        uint32_t got = (uint32_t)guest_run(kernels[i].name, 3, args);
        printf("%-12s native %08x  recompiled %08x  %s\n", kernels[i].name, want, got, want == got ? "ok" : "DIFFERENT");
        bad |= want != got;
    }
    return bad;
}
