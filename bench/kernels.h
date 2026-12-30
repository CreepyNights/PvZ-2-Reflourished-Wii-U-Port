#include <stdint.h>
typedef uint32_t Kernel(void *mem, uint32_t n, uint32_t frames);
Kernel k_entities, k_sprites, k_unpack, k_hash64, k_calls, k_edges;
/* n and frames are what the console runs; the tests divide frames */
static const struct { const char *name; Kernel *native; uint32_t n, frames, bytes; } kernels[] = {
    { "k_entities", k_entities, 2000, 200, 2000 * 64 },
    { "k_sprites", k_sprites, 2000, 100, 2000 * 80 + 64 },
    { "k_unpack", k_unpack, 65536, 40, 65536 },
    { "k_hash64", k_hash64, 8192, 50, 65536 },
    { "k_calls", k_calls, 1000, 60, 64 },
    { "k_edges", k_edges, 77, 20, 64 },
};
enum { NKERNELS = sizeof kernels / sizeof *kernels };
