#ifndef SOUND_H
#define SOUND_H
void sound_start(void);                                          /* from the main thread, before the game; without it nothing is heard */
void sound_end(void);
#endif
