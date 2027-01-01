/* A keyboard for when the game asks for letters. It only draws itself in memory and says what is typed on it. */
#ifndef KEYBOARD_H
#define KEYBOARD_H
#include <stdint.h>
#define KEYS_ROWS 5
#define KEYS_ROW 80                                              /* pixels */
#define KEYS_W 1296                                              /* in memory; the screen is 1280 */
#define KEYS_TOP (720 - KEYS_ROWS * KEYS_ROW)                    /* what is above it on the screen is still the game's */
extern uint32_t keys_pixels[KEYS_ROWS][KEYS_ROW * KEYS_W];       /* 0xrrggbbaa */
enum { KEYS_LEFT = 1, KEYS_RIGHT = 2, KEYS_UP = 4, KEYS_DOWN = 8, KEYS_PRESS = 16, KEYS_ERASE = 32, KEYS_SPACE = 64, KEYS_SHIFT = 128, KEYS_DONE = 256, KEYS_TOUCH = 512 };
void keys_open(void);
/* What is held now, and where on the screen is the touch, several times a second. It returns what was typed: a letter in
 * UTF-8, "\b" to delete one, "\n" to finish, or 0. */
const char *keys_input(uint32_t milliseconds, unsigned held, int x, int y);
unsigned keys_changed(void);                                     /* the rows that are drawn anew since it was last asked, a bit each */
#endif
