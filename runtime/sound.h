#ifndef SOUND_H
#define SOUND_H
#include <stdint.h>
void sound_start(void);                                          /* from the main thread, before the game; without it nothing is heard */
void sound_end(void);
int sound_keep(const int16_t **from, uint32_t *at, uint32_t *n);   /* the last seconds that were handed over, left and right, in Intel's order: a ring of n numbers whose oldest is at; then nothing is added until */
void sound_kept(void);
void sound_tell(void);                                           /* in the log: how it went since the last time */
#endif
