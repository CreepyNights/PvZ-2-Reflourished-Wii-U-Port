/* The console's screens, and OpenGL ES 2 on them for the game. */
#ifndef GL_H
#define GL_H
#define GL_CORE 1                                                /* GX2 takes all its calls from one core: that of the main thread */
#define GL_ROWS 36
#define GL_COLUMNS 80
/* On the main thread */
int gl_start(void);                                              /* 0: it cannot be */
int gl_text(const char (*rows)[GL_COLUMNS + 1], int n);          /* text on both screens, until the game shows its first picture, and again after a crash; 0: not now */
void gl_away(void);                                              /* the HOME menu wants the screens: the game waits at its next call */
void gl_back(void);                                              /* they are back */
void gl_leave(void);                                             /* for good: the game goes on without drawing */
/* On others */
int gl_ready(void);                                              /* after gl_start, once, on a thread with 256 KiB of stack or more */
void gl_here(void);                                              /* on the thread that is going to draw, before it does */
void gl_show(void);                                              /* the game's picture is complete; returns when the next one may start */
void gl_crashed(void);                                           /* the game may never leave the call it is in */
#endif
