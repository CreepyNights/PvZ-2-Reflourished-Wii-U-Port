/* PvZ2 Reflourished on top of the runtime: what its Java half answers, how it starts and how a frame is made. */
#ifndef GAME_H
#define GAME_H
#include "jni.h"
#define GAME_PACKAGE "com.ea.game.pvz2_rfl"
#define GAME_FILES "/sdcard/Android/data/" GAME_PACKAGE "/files"  /* both under guest_root */
#define GAME_OBB "/sdcard/Android/obb/" GAME_PACKAGE
typedef struct {
    int width, height;
    int (*picture)(Ctx *c);                                      /* on the game's drawing thread, once, before anything is drawn; 0: failed */
    void (*show)(void);                                          /* after each frame */
    unsigned core;                                               /* of the console: the drawing thread never leaves it */
} GameHost;
/* Loads the libraries and starts the game, which then runs on a thread of its own. 0: it could not. */
int game_start(const GameHost *host);
unsigned game_frames(void);                                      /* how many have been made */
void game_stop(void);                                            /* asks the drawing thread to end after its frame */
int game_stopped(void);
void game_touch(unsigned finger, int phase, int x, int y);       /* finger 1, the user's, or 2 and 3, the pad's; phase 0 down, 1 move, 3 up, 4 up without doing anything; pixels */
unsigned game_touches(void);                                     /* how many times finger 1 has gone down */
void game_key(unsigned android_key, int down);
void game_text(const char *utf8);                                /* letters typed, up to 15 bytes; to delete one, key 67 */
int game_keyboard(void);                                         /* the game wants a keyboard on the screen */
void game_keyboard_closed(void);                                 /* the user is done with it: the game takes what was typed */
#endif
