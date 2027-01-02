/* The console's screens, and OpenGL ES 2 on them for the game. */
#ifndef GL_H
#define GL_H
#include <stdint.h>
#define GL_CORE 1                                                /* GX2 takes all its calls from one core: that of the main thread */
#define GL_ROWS 36
#define GL_COLUMNS 80
/* On the main thread */
int gl_start(void);                                              /* 0: it cannot be */
/* A picture over the foot of the game's, in bands. Each of its lines has more pixels than are seen, because the emulator Cemu
 * believes that a texture 1280 wide never changes. */
#define GL_BANDS 5
#define GL_BAND 80                                               /* lines */
#define GL_LINE 1296
void gl_over(const uint32_t *pixels, unsigned changed);          /* 0xrrggbbaa; a bit for each band that is new; 0: there is none (any more) */
int gl_text(const char (*rows)[GL_COLUMNS + 1], int n);          /* text on both screens, until the game shows its first picture, and again after a crash; 0: not now */
/* A picture on both screens until the game shows its first one, with three dots that take turns, so that it is seen that it goes
 * on. Red, green and blue, 1280 x 720; 0: the one it was given before. 0 comes back when it cannot be, or not any more. */
int gl_front(const uint8_t *pixels, int step);
void gl_away(void);                                              /* the HOME menu wants the screens: the game waits at its next call */
void gl_inspect(void);                                           /* writes in the log all that the next frame draws */
void gl_back(void);                                              /* they are back */
void gl_leave(void);                                             /* for good: the game goes on without drawing */
/* On others */
int gl_ready(void);                                              /* after gl_start, once, on a thread with 256 KiB of stack or more */
void gl_here(void);                                              /* on the thread that is going to draw, before it does */
void gl_show(void);                                              /* the game's picture is complete; returns when the next one may start */
void gl_crashed(void);                                           /* the game may never leave the call it is in */
void gl_tell(void);                                              /* says how the drawing went since the last time */
#endif
