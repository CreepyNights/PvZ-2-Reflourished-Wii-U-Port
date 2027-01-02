/* Playing with sticks and buttons. What they do depends on where the game is, and it is done with touches of fingers that nobody
 * has: the screen can be touched at any time, and the next stick or button goes on from there. */
#ifndef PAD_H
#define PAD_H
#include "guest.h"
enum {
    PAD_A = 1, PAD_B = 2, PAD_X = 4, PAD_Y = 8, PAD_L = 16, PAD_R = 32, PAD_ZL = 64, PAD_ZR = 128, PAD_PLUS = 256, PAD_MINUS = 512,
    PAD_UP = 1024, PAD_DOWN = 2048, PAD_LEFT = 4096, PAD_RIGHT = 8192
};
void pad_set(unsigned buttons, float lx, float ly, float rx, float ry);   /* from any thread: what is held now and where the sticks are, from -1 to 1; up and right are positive */
void pad_frame(Ctx *c);                                          /* before each frame, on the game's drawing thread */
/* What to draw over the picture, in its pixels: frames with round corners. Colours are red, green, blue and how solid, from the top byte. */
typedef struct { float x, y, w, h, round, line; uint32_t colour, inside; } PadMark;
unsigned pad_marks(PadMark *m, unsigned most);                   /* on the drawing thread, after the frame */
void pad_tell(void (*say)(const char *fmt, ...));                /* what it sees now, to find out why something cannot be reached; the same thread */
#endif
