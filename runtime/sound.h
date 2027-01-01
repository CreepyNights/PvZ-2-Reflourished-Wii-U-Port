#ifndef SOUND_H
#define SOUND_H
void sound_start(void);                                          /* from the main thread, before the game; without it nothing is heard */
void sound_end(void);
void sound_tell(void);                                           /* in the log: how it went since the last time */
extern volatile int sound_beep;                                  /* while it is on, a note is heard in place of the program's sound */
#endif
