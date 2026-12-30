#include "guest.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

uint32_t guest_base;
void (**guest_table)(Ctx *);
static uint32_t stack_top;

float g_sqrtf(float v) { return sqrtf(v); }
double g_sqrt(double v) { return sqrt(v); }

void guest_trap(uint32_t va) {
    fprintf(stderr, "guest trap at %#x\n", (unsigned)va);
    abort();
}

uint32_t guest_alloc(uint32_t size) {
    uint8_t *p = calloc(1, size + 16);
    return p ? ((uint32_t)(uintptr_t)p + 15) & ~15u : 0;
}

int guest_load(void) {
    uint8_t *p = calloc(1, guest_image_size + 4096);
    guest_table = calloc(guest_image_size / 4 + 1, sizeof *guest_table);
    uint32_t stack = guest_alloc(256 << 10);
    if (!p || !guest_table || !stack) return 0;
    guest_base = ((uint32_t)(uintptr_t)p + 4095) & ~4095u;       /* adrp works in 4 KiB pages */
    memcpy((void *)(uintptr_t)guest_base, guest_image, guest_image_size);
    for (uint32_t i = 0; i < guest_reloc_count; i++)
        stu64(guest_base + guest_relocs[i].at, GUEST(guest_relocs[i].target));
    for (uint32_t i = 0; i < guest_fn_count; i++) guest_table[guest_fns[i].va >> 2] = guest_fns[i].fn;
    stack_top = stack + (256 << 10) - 64;
    return 1;
}

uint64_t guest_run(const char *name, int nargs, const uint64_t *args) {
    for (uint32_t i = 0; i < guest_fn_count; i++) {
        if (strcmp(guest_fns[i].name, name)) continue;
        Ctx c;
        memset(&c, 0, sizeof c);
        for (int k = 0; k < nargs; k++) c.x[k] = args[k];
        c.x[31] = stack_top;
        guest_fns[i].fn(&c);
        return c.x[0];
    }
    fprintf(stderr, "no guest function %s\n", name);
    abort();
}
