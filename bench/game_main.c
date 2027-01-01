#include "game.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
static void say(const char *l) {                                 /* what the game says as it is, the rest with a mark in every line */
    if (l[0] == '[') { fprintf(stderr, "%s\n", l); return; }
    for (const char *e; l; l = *e ? e + 1 : 0) { e = l + strcspn(l, "\n"); fprintf(stderr, "-- %.*s\n", (int)(e - l), l); }
}
static void nap(void) { struct timespec t = { 0, 2000000 }, r; nanosleep(&t, &r); }
static void more(unsigned n) { unsigned to = game_frames() + n; for (int k = 0; k < 5000 && game_frames() < to; k++) nap(); }
int main(int argc, char **argv) {
    if (argc < 2) return 2;
    snprintf(guest_root, sizeof guest_root, "%s", argv[1]);
    host_say = say;
    GameHost h = { .width = 1280, .height = 720 };
    if (!game_start(&h)) return 3;
    more(3);
    game_touch(1, 0, 100, 200); more(3);
    java_lock(); java_unlock();
    game_touch(1, 1, 110, 210); more(3); game_touch(1, 3, 120, 220); more(3);
    game_key(4, 1); game_key(4, 0); more(3);
    for (int k = 0; k < 5000 && !game_keyboard(); k++) nap();
    game_text("A"); game_text("\xc3\xb1" "os"); game_key(67, 1); game_key(67, 0); more(3);
    game_keyboard_closed(); more(3); game_key(66, 1); game_key(66, 0); more(3);
    more(300);                                                   /* long enough for a leak or a lost lock to show */
    game_stop();
    for (int k = 0; k < 5000 && !game_stopped(); k++) nap();
    printf("-- frames %d\n", game_frames() > 300);
    return !game_stopped();
}
