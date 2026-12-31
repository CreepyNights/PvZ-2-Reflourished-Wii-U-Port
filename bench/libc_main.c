#include "host.h"
#include <stdio.h>
static void say(const char *n) { fprintf(stderr, "no import: %s\n", n); }
int main(int argc, char **argv) {
    if (argc < 2 || !guest_load()) return 2;
    guest_missing(say);
    snprintf(guest_root, sizeof guest_root, "%s", argv[1]);
    uint32_t empty = guest_alloc(1);
    puts(PTR(char, guest_run("libc_test", 1, (uint64_t[]){ empty })));
    puts(PTR(char, guest_run("thread_test", 0, 0)));
    return 0;
}
