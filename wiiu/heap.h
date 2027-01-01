#ifndef HEAP_H
#define HEAP_H
#include <stdint.h>
/* Instead of the C library's malloc, which the linker then leaves out */
const void *heap_holder(unsigned *seconds);                      /* the thread that is in it, and for how long; or 0 */
int heap_let_go(void);                                           /* of a thread that broke, from that thread: whether it was in it */
void heap_tell(void (*say)(const char *fmt, ...));               /* what it found broken since the last time, and its longest wait */
#endif
