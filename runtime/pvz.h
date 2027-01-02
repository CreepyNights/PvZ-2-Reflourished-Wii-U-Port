/* Where the game keeps what the files that help it look at: addresses of libPVZ2.so, which is the second library of the image. */
#ifndef PVZ_H
#define PVZ_H
#include "host.h"
extern uint32_t pvz_at;                                          /* where that library is; 0: it is not the version that these addresses are of */
int pvz_known(void);                                             /* looks, once it is loaded */
static inline uint32_t pvz_global(uint32_t at) { return ldu32(pvz_at + at); }
int pvz_is(uint32_t o, uint32_t type);                           /* whether an object is of this class or one that comes from it: type is where the record that describes it is */
uint32_t pvz_behind(uint32_t at);                                /* the object that the reference kept there is to; 0: it is no longer */
/* The game keeps its objects in numbered tables. NULL: that is all; *at begins as 0. */
enum { PVZ_WIDGETS = 0x3e, PVZ_COLLECTABLES = 0x48, PVZ_POTS = 0x51 };
uint32_t pvz_next(unsigned table, uint32_t *at);
/* What is drawn over the board and the maps: buttons, bars, the packets of seeds... */
typedef struct { int32_t x, y, w, h; } PvzRect;
enum { UI_NAME = 0x38, UI_RECT = 0x58, UI_FLAGS = 0x90, UI_PLACE = 0x98, UI_VISIBLE = 1, UI_ROW = 8 };
static inline PvzRect pvz_rect(uint32_t at) { return (PvzRect){ lds32(at), lds32(at + 4), lds32(at + 8), lds32(at + 12) }; }
int pvz_named(uint32_t widget, const char *name);
int pvz_visible(uint32_t widget);                                /* and what it is part of */

void mods_start(void);                                           /* runtime/mods.c: once the libraries are loaded */
void mods_frame(Ctx *c);                                         /* before each frame, on the game's drawing thread */
#endif
