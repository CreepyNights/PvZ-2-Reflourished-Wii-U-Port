/* Playing with the sticks and the buttons, much as in the first game on Xbox 360: in a level a square goes over the board, L and R
 * choose the packet of seeds and A plants; in the menus and the maps a frame goes from one thing that can be touched to the next.
 * All of it ends as touches, of fingers 2 and 3, which nobody has: the rules of the game decide as with any other finger.
 *   Finger 2 holds what is chosen over the board, so that the game draws the plant and lights its row and its column, and presses
 * buttons. Finger 3 collects suns and presses what has a button of its own on the pad.
 * Places are in the game's own measure, in which the picture is 1365 by 768. Addresses are of libPVZ2.so (pvz.h). */
#include "pad.h"
#include "game.h"
#include "pvz.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#define GET(v) __atomic_load_n(&(v), __ATOMIC_ACQUIRE)
#define PIXELS (720.f / 768)
enum { WIDE = 1365, TALL = 768, MOST = 900 };

/* ---- what is pressed */
static unsigned held_, pressed_;
static int stick_[4];                                            /* in thousandths */
static struct { unsigned held, down; float lx, ly, rx, ry; int dx, dy; double now, dt; } in;
static int on;                                                   /* the pad was used after the last touch: what it has chosen is shown */
void pad_set(unsigned buttons, float lx, float ly, float rx, float ry) {
    const float v[4] = { lx, ly, rx, ry };
    const unsigned was = __atomic_exchange_n(&held_, buttons, __ATOMIC_ACQ_REL);
    __atomic_fetch_or(&pressed_, buttons & ~was, __ATOMIC_ACQ_REL);
    for (int k = 0; k < 4; k++) __atomic_store_n(&stick_[k], (int)(fminf(fmaxf(v[k], -1), 1) * 1000), __ATOMIC_RELEASE);
}
static void look_pad(void) {
    static double next, t;                                       /* of this one a picture that takes long counts little: nothing is pressed twice by it */
    static int dx, dy;
    const double now = (double)guest_ticks() * 1e-9;
    in.dt = now - in.now < .1 ? now - in.now : .1; in.now = now; t += in.dt;
    in.down = __atomic_exchange_n(&pressed_, 0, __ATOMIC_ACQ_REL); in.held = GET(held_) | in.down;
    in.lx = (float)GET(stick_[0]) / 1000; in.ly = (float)GET(stick_[1]) / 1000; in.rx = (float)GET(stick_[2]) / 1000; in.ry = (float)GET(stick_[3]) / 1000;
    /* one step at a time: at once, and again while it is kept there, sooner the further the stick is */
    int x = !!(in.held & PAD_RIGHT) - !!(in.held & PAD_LEFT), y = !!(in.held & PAD_DOWN) - !!(in.held & PAD_UP);
    float how = 1;
    if (!x && !y) {
        const float ax = fabsf(in.lx), ay = fabsf(in.ly), least = dx || dy ? .4f : .55f;
        how = ax > ay ? ax : ay;
        if (how > least) { if (ax > ay) x = in.lx > 0 ? 1 : -1; else y = in.ly > 0 ? -1 : 1; }
    } else if (x && y) y = 0;
    in.dx = in.dy = 0;
    if (x != dx || y != dy) { next = t + .32; in.dx = x; in.dy = y; }
    else if ((x || y) && t >= next) { next = t + (how > .85f ? .1 : .17); in.dx = x; in.dy = y; }
    dx = x; dy = y;
}

/* ---- the fingers */
enum { FREE = 0, HOLDS, PRESSES, SLIDES_ };                      /* what finger 2 is down for */
static struct { int why, x, y; double since; } finger;
static int px(float v) { return (int)lroundf(v * PIXELS); }
static void put(int why, float x, float y) {
    const int a = px(x), b = px(y);
    if (!finger.why) { game_touch(2, 0, a, b); finger.since = in.now; }
    else if (a != finger.x || b != finger.y) game_touch(2, 1, a, b);
    finger.why = why; finger.x = a; finger.y = b;
}
static void lift(void) { if (finger.why) game_touch(2, 3, finger.x, finger.y); finger.why = FREE; }
static void let_go(void) { if (finger.why) game_touch(2, 4, finger.x, finger.y); finger.why = FREE; }
static void tap(float x, float y) { game_touch(3, 0, px(x), px(y)); game_touch(3, 3, px(x), px(y)); }

/* ---- what there is to touch */
enum { PRESSED = 1, SLIDES = 2, SCROLLS = 4, GIVES = 8, BOARD = 16, MAP = 32, WORLDS = 64, NOTICES = 128, GARDEN = 256, PAUSED = 512 };
static unsigned kind(uint32_t o) {
    static const struct { uint32_t type; unsigned is; } classes[] = {
        { 0x24e1690, PRESSED }, { 0x24e0320, PRESSED | SLIDES }, { 0x24e19e0, PRESSED },      /* buttons, sliders and places to write */
        { 0x23c4710, PRESSED }, { 0x248d7f0, PRESSED | SLIDES }, { 0x242fba0, PRESSED },      /* the same of the game's newer set, */
        { 0x23b2dd0, PRESSED }, { 0x249fe60, PRESSED }, { 0x23bab80, PRESSED },               /* and its packets, links and powers */
        { 0x23b25b0, PRESSED }, { 0x23b2590, PRESSED }, { 0x24d5aa0, PRESSED },               /* offers, and the upgrades of the almanac */
        { 0x24e55a0, SCROLLS },
        { 0x23cb410, GIVES | BOARD }, { 0x239b520, GIVES | MAP }, { 0x239aa60, GIVES | WORLDS }, { 0x23b6060, NOTICES }, { 0x24bd2c0, PAUSED }, { 0x2391960, GIVES | GARDEN }, { 0x23886f0, GIVES }, { 0x2420240, GIVES }, { 0x23c35f0, GIVES }, { 0x241d370, GIVES },
    };                                                           /* GIVES: a window that gives what is touched to the bars that are over it */
    static struct { uint32_t table; unsigned is; } seen[256];
    const uint32_t table = ldu32(o), k = (table >> 4) % 256;
    if (seen[k].table != table) {
        seen[k].table = table; seen[k].is = 0;
        for (unsigned n = 0; n < sizeof classes / sizeof *classes; n++) if (pvz_is(o, classes[n].type)) seen[k].is |= classes[n].is;
    }
    return seen[k].is;
}
typedef struct { float x, y, w, h; } Box;
static float mid_x(const Box *b) { return b->x + b->w / 2; }
static float mid_y(const Box *b) { return b->y + b->h / 2; }
static int inside(const Box *b, float x, float y) { return x >= b->x && y >= b->y && x < b->x + b->w && y < b->y + b->h; }
static int within(const Box *a, const Box *b) { return a->x > b->x - 5 && a->y > b->y - 5 && a->x + a->w < b->x + b->w + 5 && a->y + a->h < b->y + b->h + 5; }

static uint32_t ask(Ctx *c, uint32_t f, int n, const uint64_t *a) { Ctx t = *c; return (uint32_t)guest_apply(&t, f, n, a); }
static uint32_t manager(void) { const uint32_t app = pvz_global(0x25a4618); return app ? ldu32(app + 0x380) : 0; }
static uint32_t window_at(Ctx *c, float x, float y) {            /* the window that would get a touch there, as the game finds it */
    static uint8_t out[16];
    const uint32_t m = manager();
    if (!m) return 0;
    const uint32_t f = ldu8(m + 0xc4) ? ldu32(m + 0x260) : (ldu32(m + 0x260) | ldu32(m + 0xf0)) & ~ldu32(m + 0xf4);
    const uint32_t o = ask(c, pvz_at + 0x163e82c, 7, (uint64_t[]){ m, (uint32_t)(int)x, (uint32_t)(int)y, f, ADDR(out), ADDR(out + 4), ADDR(out + 8) });
    return o && !ldu8(o + 0xb4) ? o : 0;
}
static uint32_t widget_at(Ctx *c, float x, float y) { return ask(c, pvz_at + 0x5bfdbc, 3, (uint64_t[]){ (uint32_t)(int)x, (uint32_t)(int)y, 200 }); }
static Box window_box(uint32_t w) {
    Box b = { 0, 0, (float)lds32(w + 0x4c), (float)lds32(w + 0x50) };
    for (uint32_t m = manager(), k = 0; w && w != m && k < 40; w = ldu32(w + 0x28), k++) { b.x += (float)lds32(w + 0x44); b.y += (float)lds32(w + 0x48); }
    return b;
}
static Box widget_box(uint32_t w) {
    PvzRect r = pvz_rect(w + UI_RECT);
    const Box b = { 0, 0, (float)r.w, (float)r.h };
    for (int k = 0; k < 16 && (w = pvz_behind(w + 0x70)); k++) { r.x += lds32(w + UI_RECT); r.y += lds32(w + UI_RECT + 4); }
    return (Box){ (float)r.x, (float)r.y, b.w, b.h };
}
enum { UI_TOUCHED = 4 };
static int touchable(uint32_t w) { return (ldu32(w + UI_FLAGS) & (UI_VISIBLE | UI_TOUCHED)) == (UI_VISIBLE | UI_TOUCHED) && pvz_visible(w); }
static uint32_t bar_at(float x, float y) {                       /* something of the bars is there: the same answer without asking the game, for each frame */
    for (uint32_t at = 0, w; (w = pvz_next(PVZ_WIDGETS, &at));) if (touchable(w)) { const Box b = widget_box(w); if (inside(&b, x, y)) return w; }
    return 0;
}

typedef struct { int kind; unsigned is; uint32_t o, in; Box b; int wanted; } Target;   /* wanted: how much sooner than others it is what one begins with */
enum { WIDGET = 1, WINDOW, NODE, DROP, SPOT, NOTICE };
static Target targets[MOST];
static unsigned count;
enum { LOST = 10, WON = 13 };                                     /* the state of a board, at 0xe0; playing is 5 or 7 */
static uint32_t map, worlds, garden, board, chooser, paused, noticed;            /* the windows of these, when they are there; and the window of a notice */
static Box closes;                                               /* what closes the notice */
static void add(int what, unsigned is, uint32_t o, uint32_t inside_of, Box b, int wanted) {
    if (count < MOST && b.w > 6 && b.h > 6) targets[count++] = (Target){ what, is, o, inside_of, b, wanted };
}
/* a small notice that a map or a window draws itself: it has a button, and a corner that closes it, where nothing is drawn. That of a
 * map goes with it */
static int notice(uint32_t n, uint32_t owner) {
    if (!n || !ldu8(n + 0x48)) return 0;
    for (uint32_t k = 0xe8; k >= 0xe0; k -= 8) {
        const uint32_t o = ldu32(n + k);
        if (!o || !ldu8(o + 0x70)) continue;
        const PvzRect r = pvz_rect(o + 0x44);
        const Box b = { (float)r.x - (owner == map ? ldf32(map + 0x1f8) : 0), (float)r.y - (owner == map ? ldf32(map + 0x1fc) : 0), (float)r.w, (float)r.h };
        if (!noticed) add(NOTICE, 0, o, owner, b, 2);
        noticed = owner; closes = b;
    }
    return 1;
}
static void windows(uint32_t w, float x, float y, uint32_t scroller, Box clip, int deep) {
    const uint32_t end = w + 8;                                  /* a list: the one before, the one after, the window */
    for (uint32_t n = ldu32(end + 8), k = 0; n && n != end && k < 3000; n = ldu32(n + 8), k++) {
        const uint32_t o = ldu32(n + 16);
        if (!o || !ldu8(o + 0x70)) continue;
        const unsigned is = kind(o);
        const PvzRect r = pvz_rect(o + 0x44);
        const Box b = { x + (float)r.x, y + (float)r.y, (float)r.w, (float)r.h };
        if (is & MAP) map = o;
        if (is & BOARD) board = o;
        if (is & GARDEN) garden = o;
        if (is & PAUSED) paused = o;
        if (is & WORLDS) { worlds = o; notice(ldu32(o + 0x1e8), o); }
        if (is & NOTICES) notice(ldu32(o + 0xb8), o);
        if (!scroller && !(is & PRESSED) && b.w > 250 && (b.x >= clip.x + clip.w || b.x + b.w <= clip.x)) continue;   /* beside what it is part of: a page of a dialog that is not seen now */
        if (is & PRESSED && !ldu8(o + 0xb4)) add(WINDOW, is, o, scroller, b, 0);
        if (deep < 30) windows(o, b.x, b.y, is & SCROLLS ? o : scroller, b.w > 0 && b.h > 0 ? b : clip, deep + 1);
    }
}

/* ---- the map of a world: each world has a list of what is on its map, in the order of its path */
static int map_takes(void) { return ldu32(map + 0xc0) == 4 && ldu8(map + 0x337) == 1 && !ldu8(map + 0x23c) && !ldu8(map + 0x23d) && !ldu8(map + 0x23e) && !ldu8(map + 0x336) && !ldu8(map + 0x414); }
static int node_box(int type, Box *b) {                          /* how big what is of a kind is, around its place: kept in a tree */
    uint32_t n = ldu32(map + 0x250);
    for (int k = 0; k < 32 && n; k++) {
        const int32_t is = lds32(n + 0x1c);
        if (is == type) { const PvzRect r = pvz_rect(n + 0x20); *b = (Box){ (float)r.x, (float)r.y, (float)r.w, (float)r.h }; return 1; }
        n = ldu32(n + (type < is ? 0 : 8));
    }
    return 0;
}
static void nodes(void) {
    const uint32_t all = pvz_global(0x25947e8), view = ldu32(map + 0x308);
    if (!all || !view || !map_takes()) return;
    const float zx = ldf32(view + 0x10), zy = ldf32(view + 0x14), cx = ldf32(view + 0x18), cy = ldf32(view + 0x1c), sx = ldf32(map + 0x1f8), sy = ldf32(map + 0x1fc);
    for (uint32_t k = ldu32(all + 8), end = ldu32(all + 16); k < end; k += 8) {
        const uint32_t world = ldu32(k), v = world ? ldu32(world + 0xc0) : 0;
        if (!v || !ldu8(v + 0x70)) continue;
        for (uint32_t n = ldu32(world + 0x20), last = ldu32(world + 0x28); n < last; n += 0x180) {
            const int type = lds32(n + 0x14), open = ldu8(n + 0x171), done = ldu8(n + 0x172);
            Box r;
            if (!ldu8(n + 0x170) || !(type == 1 ? open : type == 2 ? open && done : type == 5 ? open && !done : type == 3 || type == 4 || type == 11 || type == 12) || !node_box(type, &r)) continue;
            const float x = cx + (ldf32(n + 8) * 1.28f - cx) * zx - sx, y = cy + (ldf32(n + 12) * 1.28f - cy) * zy - sy;
            add(NODE, 0, n, map, (Box){ x + r.x * 1.28f * zx, y + r.y * 1.28f * zy, r.w * 1.28f * zx, r.h * 1.28f * zy }, type == 1 && !done ? 3 : 1);
        }
    }
}

/* ---- the board: from its own measure to the screen's, with the camera where it is now */
static struct { float s, x, y; float left, top, wide, tall; int columns, rows; } lawn;
static void look_lawn(void) {
    const float s = ldf32(board + 0x460), ox = ldf32(board + 0x464), oy = ldf32(board + 0x468);
    const PvzRect r = pvz_rect(board + 0x440);
    lawn.s = 1.28f * s; lawn.x = ((float)lds32(board + 0x44) - ox) * s + ox; lawn.y = ((float)lds32(board + 0x48) - oy) * s + oy;
    lawn.columns = lds32(board + 0xd8); lawn.rows = lds32(board + 0xdc);
    if (lawn.columns < 1 || lawn.columns > 20) lawn.columns = 9;
    if (lawn.rows < 1 || lawn.rows > 10) lawn.rows = 5;
    lawn.left = lawn.x + (float)r.x * lawn.s; lawn.top = lawn.y + (float)r.y * lawn.s;
    lawn.wide = (float)r.w * lawn.s / (float)lawn.columns; lawn.tall = (float)r.h * lawn.s / (float)lawn.rows;
}
static Box cell(int column, int row) { return (Box){ lawn.left + (float)column * lawn.wide, lawn.top + (float)row * lawn.tall, lawn.wide, lawn.tall }; }
/* what falls or is dropped: suns, coins, plant food, prizes... */
static int falls(uint32_t o) { return !(ldu8(o + 0x88) & 0x80) && ldu32(o + 0x90) != 1; }       /* not taken yet, and it can be */
static void where(uint32_t o, float *x, float *y) { *x = lawn.x + ldf32(o + 0x18) * lawn.s; *y = lawn.y + (ldf32(o + 0x1c) - ldf32(o + 0x20)) * lawn.s; }
enum { IS_PACKET_DROP = 0x23c8670, IS_SUN_BOMB = 0x23c9950 };   /* those that do something at once: only when A asks for it */
static int chosen_only(uint32_t o) { return pvz_is(o, IS_PACKET_DROP) || pvz_is(o, IS_SUN_BOMB); }

static int of_bars(uint32_t w) {                                 /* the packets, the powers, the pause: with the level lost or won they are still there, but for nothing */
    for (int k = 0; k < 16 && w; w = pvz_behind(w + 0x70), k++) if (pvz_named(w, "UIBottomBar") || pvz_named(w, "UITopBar") || pvz_named(w, "UISeedBank")) return 1;
    return 0;
}
static void gather(void) {
    const uint32_t m = manager();
    count = 0; map = worlds = garden = board = chooser = paused = noticed = 0;
    if (!m) return;
    windows(m, 0, 0, 0, (Box){ 0, 0, WIDE, TALL }, 0);
    const uint32_t state = board ? ldu32(board + 0xe0) : 0;
    for (uint32_t at = 0, w; (w = pvz_next(PVZ_WIDGETS, &at));) {
        if (!(ldu32(w + UI_FLAGS) & UI_VISIBLE)) continue;
        if (pvz_named(w, "UISeedChooser")) { chooser = w; continue; }
        if (!touchable(w) || ((state == LOST || state == WON) && of_bars(w))) continue;
        Box b = widget_box(w);
        const uint32_t o = pvz_is(w, 0x24cb750) ? ldu32(w + 0x1f8) : 0;   /* the bar that tells of an event has a button */
        if (o) { const PvzRect r = pvz_rect(o + 0x44); b = (Box){ b.x + (float)r.x, b.y + (float)r.y, (float)r.w, (float)r.h }; }
        add(WIDGET, 0, w, 0, b, 0);
    }
    if (chooser) {                                               /* its packets are parts of it, and it has some buttons that it draws itself */
        for (unsigned k = 0; k < count; k++) if (targets[k].kind == WIDGET && pvz_behind(targets[k].o + 0x70) == chooser) { targets[k].in = chooser; targets[k].wanted = 1; }
        static const Box spots[] = { { 1141, 693, 209, 62 }, { 597, 270, 148, 48 }, { 169, 103, 48, 43 }, { 10, 702, 116, 62 } };   /* to start, the plant's boost, its heart, and another order */
        for (unsigned k = 0; k < 4; k++) add(SPOT, 0, k + 1, 0, spots[k], 0);
    }
    if (worlds) map = 0;                                         /* which is still behind */
    if (map && !notice(ldu32(map + 0x278), map)) nodes();
    if (garden) for (uint32_t at = 0, o; (o = pvz_next(PVZ_POTS, &at));) {
        const PvzRect r = pvz_rect(o + 0x120);                   /* around its place */
        add(DROP, 0, o, 0, (Box){ ldf32(o + 0x38) + (float)r.x, ldf32(o + 0x3c) + (float)r.y, (float)r.w, (float)r.h }, 0);
    }
    if (board) {
        look_lawn();
        for (uint32_t at = 0, o; (o = pvz_next(PVZ_COLLECTABLES, &at));) if (falls(o)) { float x, y; where(o, &x, &y); add(DROP, 0, o, 0, (Box){ x - 50, y - 50, 100, 100 }, 1); }
    }
}

/* ---- going from one to another */
static Target focus;
static int focused, given;                                       /* given: it was not the user who went there */
static struct { int kind; uint32_t o; } way[8];                  /* what A has been pressed on, to go back to it */
static unsigned ways;
static const Target *find(int kind, uint32_t o) { for (unsigned k = 0; k < count; k++) if (targets[k].o == o && targets[k].kind == kind) return &targets[k]; return 0; }
static struct { int on; float x, y; } pointer = { 0, WIDE / 2, TALL / 2 };
static Box view(const Target *t) {                               /* where a target can be seen: part of the picture, or of the window that scrolls it */
    if (t->kind == NODE) return (Box){ 120, 110, WIDE - 240, TALL - 220 };
    if (t->in && t->in == chooser) return (Box){ 130, 345, 680, 395 };
    return t->in && t->kind != NOTICE ? window_box(t->in) : (Box){ 0, 0, WIDE, TALL };
}
static int shown(const Target *t) { const Box v = view(t); return inside(&v, mid_x(&t->b), mid_y(&t->b)); }
static int reachable(Ctx *c, const Target *t) {                  /* the game itself says who would get a touch there */
    const float x = mid_x(&t->b), y = mid_y(&t->b);
    if (x < 3 || y < 3 || x > WIDE - 4 || y > TALL - 4) return 0;
    const uint32_t w = window_at(c, x, y);
    if (!w) return 0;
    if (t->kind == NOTICE) return w == t->in;
    if (t->kind == WINDOW) {                                     /* a window that scrolls gets the touches itself, and then gives them to what it has there */
        for (uint32_t o = w, k = 0; o && k < 40; o = ldu32(o + 0x28), k++) if (o == t->o || o == t->in) return 1;
        return 0;
    }
    if (!(kind(w) & GIVES) && !(worlds && t->kind == WIDGET && ldu32(w + 0x28) == worlds)) return 0;   /* the list of worlds gives them too */
    const uint32_t over = widget_at(c, x, y);
    return t->kind == WIDGET ? over == t->o || (chooser && over == chooser && t->in == chooser) : t->kind == SPOT ? over == chooser : !over;
}
static int scrolls_to(Ctx *c, const Target *t) {                 /* it is not seen now, but what it is in can bring it */
    const Box v = view(t);
    const uint32_t w = window_at(c, mid_x(&v), mid_y(&v));
    if (t->kind == NODE) return w == map;
    if (t->in == chooser) return w && kind(w) & BOARD;
    for (uint32_t o = w, k = 0; o && k < 40; o = ldu32(o + 0x28), k++) if (o == t->in) return 1;
    return 0;
}
static struct { int on; float x, y; } glide;                     /* where the map, or the chooser's list, is going */
static void bring(Ctx *c, const Target *t) {
    if (!t->in || t->kind == NOTICE) return;
    if (t->kind == NODE) {
        const Box v = { 230, 190, WIDE - 460, TALL - 390 };
        const float x = mid_x(&t->b), y = mid_y(&t->b), sx = ldf32(map + 0x1f8), sy = ldf32(map + 0x1fc);
        const PvzRect most = pvz_rect(map + 0x200);
        const float a = sx + (x < v.x ? x - v.x : x > v.x + v.w ? x - v.x - v.w : 0), b = sy + (y < v.y ? y - v.y : y > v.y + v.h ? y - v.y - v.h : 0);
        glide.on = a != sx || b != sy;
        glide.x = fminf(fmaxf(a, (float)most.x), (float)(most.x + most.w)); glide.y = fminf(fmaxf(b, (float)most.y), (float)(most.y + most.h));
    } else if (t->in == chooser) {
        const float s = (float)lds32(chooser + 0x240), up = t->b.y - 353, down = t->b.y + t->b.h - 735;
        glide.on = up < 0 || down > 0; glide.x = 0; glide.y = s + (up < 0 ? up : down > 0 ? down : 0);
        if (glide.y < 0) glide.y = 0;
    } else if (worlds) {                                         /* its own way to go to a world: that one is then the chosen one, and A goes in */
        const uint32_t list = worlds - 0x10 + 0x260, first = ldu32(list + 8), n = (ldu32(list + 16) - first) / 8;
        for (uint32_t k = 0; k < n && k < 100; k++) if (ldu32(first + 8 * k) == t->o) ask(c, pvz_at + 0x12b2b7c, 3, (uint64_t[]){ list, k, t->in });
    } else {
        static int32_t r[4];                                     /* in the measure of what is scrolled */
        const uint32_t content = ldu32(t->in + 0xc8);
        if (!content) return;
        const Box b = window_box(content);
        const float x = fmaxf(t->b.x - b.x - 12, 0), y = fmaxf(t->b.y - b.y - 12, 0);
        const int32_t is[4] = { (int32_t)x, (int32_t)y, (int32_t)fminf(t->b.w + 24, b.w - x), (int32_t)fminf(t->b.h + 24, b.h - y) };
        for (int k = 0; k < 4; k++) stu32(ADDR(&r[k]), (uint32_t)is[k]);
        ask(c, pvz_at + 0x1692ca8, 3, (uint64_t[]){ t->in, ADDR(r), 1 });
    }
}
static void gliding(void) {
    if (!glide.on || (!map && !chooser)) { glide.on = 0; return; }
    const float k = 1 - expf(-(float)in.dt * 11);
    if (map) {
        const float x = ldf32(map + 0x1f8), y = ldf32(map + 0x1fc), dx = glide.x - x, dy = glide.y - y;
        stf32(map + 0x1f8, fabsf(dx) < 1 ? glide.x : x + dx * k); stf32(map + 0x1fc, fabsf(dy) < 1 ? glide.y : y + dy * k);
        stf32(map + 0x210, 0); stf32(map + 0x214, 0);
        if (fabsf(dx) < 1 && fabsf(dy) < 1) glide.on = 0;
    } else {
        const int32_t y = lds32(chooser + 0x240), d = (int32_t)glide.y - y, by = (int32_t)((float)d * k);
        stu32(chooser + 0x240, (uint32_t)(y + (by ? by : d)));
        if (abs(d) < 2) glide.on = 0;
    }
}
static void focus_on(Ctx *c, const Target *t) { focus = *t; focused = 1; given = 0; bring(c, t); }
static int step(Ctx *c, int dx, int dy) {
    static uint8_t no[MOST];
    const Box from = focused && !pointer.on ? focus.b : (Box){ pointer.x - 1, pointer.y - 1, 2, 2 };
    memset(no, 0, count);
    for (int tries = 0; tries < 24; tries++) {
        float best = 1e9f;
        int is = -1;
        for (unsigned k = 0; k < count; k++) {
            const Box *b = &targets[k].b;
            if (no[k] || (focused && targets[k].o == focus.o && targets[k].kind == focus.kind)) continue;
            if (dx && map && focused && focus.kind == NODE && targets[k].kind <= WINDOW) continue;   /* beyond the last level the map goes on: its buttons are up */
            /* ahead: by how much its near edge is beyond the far one of this; aside: how far out of this one's way */
            const float mine = dx ? from.w : from.h, its = dx ? b->w : b->h;
            const float ahead = dx ? (mid_x(b) - mid_x(&from)) * (float)dx : (mid_y(b) - mid_y(&from)) * (float)dy, aside = dx ? fabsf(mid_y(b) - mid_y(&from)) : fabsf(mid_x(b) - mid_x(&from));
            const int part = within(b, &from) || within(&from, b);   /* a row that is a button, and another button in it */
            if (part ? ahead < .2f * fmaxf(mine, its) : ahead < 5 || ahead + its / 2 < mine / 2 + 4 || ahead - its / 2 < 4 - mine / 2) continue;
            const float gap = fmaxf(ahead - (mine + its) / 2, 0), out = fmaxf(aside - (dx ? from.h + b->h : from.w + b->w) / 2, 0);
            const float score = gap + 2 * out + .3f * aside + (out > 0 ? 70 : 0);   /* what is in line, sooner */
            if (out > 2.5f * (gap + 60)) continue;               /* that is not this way */
            if (!shown(&targets[k]) && (!targets[k].in || gap > 900 || (targets[k].kind == WINDOW && targets[k].in != focus.in))) continue;
            if (score < best) { best = score; is = (int)k; }
        }
        if (is < 0) return 0;
        if (shown(&targets[is]) ? reachable(c, &targets[is]) : scrolls_to(c, &targets[is])) { focus_on(c, &targets[is]); return 1; }
        no[is] = 1;
    }
    return 0;
}
static int answers(const Target *t) {                            /* one of the buttons at the foot of a dialog: what goes on is the last one */
    const uint32_t o = t->kind == WINDOW && !t->in ? ldu32(t->o + 0x28) : 0;
    return o && (pvz_is(o, 0x239cf90) || (pvz_is(o, 0x24a8070) && t->b.y > TALL / 2));
}
static int rank(const Target *t) { return 2 * t->wanted + answers(t); }
static void choose(Ctx *c, float x, float y, int anew) {         /* something to begin with: the nearest to a place; in a screen that is new, the first of a list; and sooner than those, what the game waits for */
    static uint8_t no[MOST];
    memset(no, 0, count);
    for (int tries = 0; tries < 24; tries++) {
        float best = 1e9f;
        int is = -1;
        for (unsigned k = 0; k < count; k++) {
            const Target *t = &targets[k];
            if (no[k] || !shown(t)) continue;
            float score = fabsf(mid_x(&t->b) - x) + fabsf(mid_y(&t->b) - y) - t->b.w * .2f;
            if (anew && t->in && (t->kind == WINDOW || t->in == chooser)) { const Box v = view(t); score = 300 + t->b.y - v.y + (t->in == chooser ? t->b.x - v.x : fabsf(mid_x(&t->b) - mid_x(&v))) * .5f; }
            if (anew && answers(t)) score = 100 - mid_x(&t->b) * .05f;
            score -= 5000 * (float)t->wanted;
            if (score < best) { best = score; is = (int)k; }
        }
        if (is < 0) return;
        if (reachable(c, &targets[is])) { focus = targets[is]; focused = given = 1; return; }
        no[is] = 1;
    }
}
/* without anything that way, what is there scrolls: under the frame, or in the middle of the picture */
static int scroll(Ctx *c, float dx, float dy) {
    static float to[2];
    uint32_t w = focused && focus.kind == WINDOW && focus.in ? focus.in : window_at(c, WIDE / 2, TALL / 2);
    for (int k = 0; k < 40 && w && !(kind(w) & SCROLLS); k++) w = ldu32(w + 0x28);
    if (!w || !(kind(w) & SCROLLS)) return 0;
    const uint32_t content = ldu32(w + 0xc8);
    if (!content) return 0;
    const float x = ldf32(w + 0x150), y = ldf32(w + 0x154), lx = fminf((float)(lds32(w + 0x4c) - lds32(content + 0x4c)), 0), ly = fminf((float)(lds32(w + 0x50) - lds32(content + 0x50)), 0);
    const float a = fminf(fmaxf(x - dx, lx), 0), b = fminf(fmaxf(y - dy, ly), 0);
    if (a == x && b == y) return 0;
    stf32(ADDR(&to[0]), a); stf32(ADDR(&to[1]), b);
    ask(c, pvz_at + 0x1692b44, 3, (uint64_t[]){ w, ADDR(to), 0 });
    return 1;
}

/* ---- marks */
static PadMark marks[8];
static unsigned marked;
static void mark(Box b, float grow, float round, float line, uint32_t colour, uint32_t inner) {
    if (marked < 8) marks[marked++] = (PadMark){ (b.x - grow) * PIXELS, (b.y - grow) * PIXELS, (b.w + 2 * grow) * PIXELS, (b.h + 2 * grow) * PIXELS, round, line, colour, inner };
}
unsigned pad_marks(PadMark *m, unsigned most) {
    const unsigned n = marked < most ? marked : most;
    memcpy(m, marks, n * sizeof *m);
    return n;
}
static uint32_t breathing(uint32_t colour) { return (colour & ~0xffu) | (uint32_t)(225 + 30 * sin(in.now * 5)); }
static void mark_pointer(void) {
    if (!pointer.on) return;
    const int pressed = finger.why == PRESSES;
    mark((Box){ pointer.x, pointer.y, 0, 0 }, pressed ? 15 : 20, 60, 4, 0xffffffff, pressed ? 0xffe04080 : 0xffffff30);
    mark((Box){ pointer.x, pointer.y, 0, 0 }, 3, 60, 3, 0xffe040ff, 0xffe040ff);
}
static void move_pointer(float x, float y) {                     /* the right stick: anywhere */
    const float how = sqrtf(in.rx * in.rx + in.ry * in.ry);
    if (how < .2f) return;
    if (!pointer.on) { pointer.on = 1; pointer.x = x; pointer.y = y; }
    const float by = (how - .15f) * (260 + 900 * how) * (float)in.dt / how;
    pointer.x = fminf(fmaxf(pointer.x + in.rx * by, 4), WIDE - 5); pointer.y = fminf(fmaxf(pointer.y - in.ry * by, 4), TALL - 5);
}

/* ---- menus and maps */
static float handle(const Target *t) { return t->kind == WINDOW && pvz_is(t->o, 0x24e0320) ? t->b.x + t->b.w * (.04f + .92f * (float)ldf64(t->o + 0xc0)) : mid_x(&t->b); }   /* where to take it by */
/* Android's key to go back is not listened to everywhere: first, what closes the notice or the dialog that is in front, or goes
 * back from it, which are in its corners, X at the right and an arrow at the left; then the button of the maps. */
static void back(Ctx *c) {
    const uint32_t hands = garden ? pvz_global(0x256cbb8) : 0;
    if (hands && ldu32(hands + 8)) { tap(1299, 715); return; }   /* the garden's shovel or its bee is being used: it is left where the shovel was */
    if (noticed) { tap(mid_x(&closes), mid_y(&closes)); return; }
    const Target *is = 0;
    float best = 1e9f;
    for (unsigned k = 0; k < count; k++) {
        const Target *t = &targets[k];
        float score = 1e9f;
        if (t->kind == WINDOW && !t->in && !(t->is & SLIDES) && t->b.w > 16 && t->b.w < 125 && fabsf(t->b.w - t->b.h) < 20) {
            uint32_t o = ldu32(t->o + 0x28);
            for (int n = 0; n < 12 && o && (lds32(o + 0x4c) < 400 || lds32(o + 0x50) < 280); n++) o = ldu32(o + 0x28);
            const Box d = o ? window_box(o) : (Box){ 0, 0, 0, 0 };
            const float top = t->b.y - d.y, left = t->b.x - d.x, right = d.x + d.w - t->b.x - t->b.w;
            if (o && top < 90 && (left < 90 || right < 90)) score = right < left ? 1 : 2;
        } else if (t->kind == WIDGET && pvz_is(t->o, 0x23c4fd0)) score = 3;
        if (score > 1e8f && answers(t)) {                        /* the first one is to leave it; but in the pause the last goes on with the level */
            uint32_t o = paused ? t->o : 0;
            for (int n = 0; n < 12 && o && o != paused; n++) o = ldu32(o + 0x28);
            score = 4 + (o ? -1e-4f : 1e-4f) * mid_x(&t->b);
        }
        if (score < best && reachable(c, t)) { best = score; is = t; }
    }
    if (is) tap(mid_x(&is->b), mid_y(&is->b));
    else { game_key(4, 1); game_key(4, 0); }
}
static void menus(Ctx *c, int woke) {
    static double looked, lost;
    static unsigned n;
    static float drag_x, drag_y;
    const Box was = focused ? focus.b : (Box){ WIDE / 2, TALL / 2, 0, 0 };
    if (finger.why == HOLDS) let_go();
    gather(); gliding(); n++;
    const float sx = fabsf(in.lx) > .25f ? in.lx : (float)(!!(in.held & PAD_RIGHT) - !!(in.held & PAD_LEFT)), sy = fabsf(in.ly) > .25f ? in.ly : (float)(!!(in.held & PAD_UP) - !!(in.held & PAD_DOWN));
    if (finger.why) {                                            /* while A is down, the stick drags what is under it; what slides needs no A */
        if (!(finger.why == PRESSES ? in.held & PAD_A : sx != 0) && in.now - finger.since > .05) lift();
        else if (pointer.on) { move_pointer(0, 0); put(PRESSES, pointer.x, pointer.y); }
        else {
            drag_x += sx * 420 * (float)in.dt; if (!(focus.is & SLIDES)) drag_y -= sy * 420 * (float)in.dt;
            put(finger.why, drag_x, drag_y);
        }
    }
    static int good, moved;
    if (focused) {                                               /* it may have moved, or be no longer there, or be under something; for a moment it can be, while a list moves */
        const Target *t = find(focus.kind, focus.o);
        if (t) focus = *t;
        if (!(n % 4)) good = t && (glide.on || finger.why || (shown(t) && reachable(c, t)));
        if (t && good) lost = in.now;
        else if (!t || in.now - lost > (shown(t) ? .35 : .9)) { focused = 0; looked = 0; moved = t && !shown(t); }   /* moved: the list was, with a finger */
    }
    if (finger.why) return;
    if (focused && given && !(n % 8)) for (unsigned k = 0; k < count; k++) if (rank(&targets[k]) > rank(&focus) && shown(&targets[k])) { choose(c, WIDE / 2, map ? TALL / 2 : 690, 1); break; }   /* a map has its levels later than its buttons, and a dialog its answers */
    move_pointer(mid_x(&was), mid_y(&was));
    if (!focused && !pointer.on && in.now - looked > .25) {      /* back to what led here, when it is there again; or what there is to begin with */
        looked = in.now;
        if (moved) { const Box v = view(&focus); moved = 0; choose(c, fminf(fmaxf(mid_x(&was), v.x), v.x + v.w), fminf(fmaxf(mid_y(&was), v.y), v.y + v.h), 0); }
        while (ways && !focused && !noticed) { ways--; const Target *t = find(way[ways].kind, way[ways].o); if (t && shown(t) && reachable(c, t)) { focus = *t; focused = 1; given = 0; } }
        if (!focused) choose(c, WIDE / 2, 690, 1);               /* the answers of a dialog are at its foot */
        if (focused && in.down & PAD_A) woke = 1;
    }
    if (in.dx && focused && !pointer.on && !woke && focus.is & SLIDES) {
        drag_x = handle(&focus); drag_y = mid_y(&focus.b);
        put(SLIDES_, drag_x, drag_y);
    } else if (in.dx || in.dy) {
        if (pointer.on) { pointer.on = 0; focused = 0; choose(c, pointer.x, pointer.y, 0); }
        else if (woke || step(c, in.dx, in.dy) || worlds) ;
        else if (!map) scroll(c, (float)in.dx * 120, (float)in.dy * 120);
        else if (!glide.on && (!focused || focus.kind == NODE)) {
            const PvzRect most = pvz_rect(map + 0x200);          /* the map goes on without anything to go to */
            glide.on = 1; glide.x = fminf(fmaxf(ldf32(map + 0x1f8) + (float)in.dx * 300, (float)most.x), (float)(most.x + most.w)); glide.y = fminf(fmaxf(ldf32(map + 0x1fc) + (float)in.dy * 200, (float)most.y), (float)(most.y + most.h));
        }
    }
    if (in.down & (PAD_L | PAD_R)) {                             /* a page */
        const float by = in.down & PAD_R ? 1 : -1;
        if (map) {
            const PvzRect most = pvz_rect(map + 0x200);
            glide.on = 1; glide.x = fminf(fmaxf(ldf32(map + 0x1f8) + by * 900, (float)most.x), (float)(most.x + most.w)); glide.y = ldf32(map + 0x1fc);
            focused = 0; looked = in.now;
        } else if (chooser) for (int k = 0; k < 3; k++) step(c, 0, (int)by);
        else if (worlds && focused && focus.in) for (int k = 0; k < 3; k++) step(c, (int)by, 0);
        else if (!scroll(c, 0, by * 400)) scroll(c, by * 400, 0);
    }
    if (in.down & PAD_A && !woke && focused && !pointer.on && !shown(&focus)) lost = 0;
    else if (in.down & PAD_A && !woke) {
        drag_x = focused ? handle(&focus) : WIDE / 2; drag_y = focused ? mid_y(&focus.b) : TALL / 2;
        if (pointer.on) put(PRESSES, pointer.x, pointer.y);
        else if (focused && shown(&focus)) {
            put(PRESSES, drag_x, drag_y);
            if (!(focus.kind == NODE && lds32(focus.o + 0x14) == 1) && (!ways || way[ways - 1].o != focus.o)) {   /* from a level one comes back to what is next */
                if (ways == 8) { ways--; memmove(way, way + 1, ways * sizeof *way); }
                way[ways].kind = focus.kind; way[ways++].o = focus.o;
            }
        }
        else if (!focused) put(PRESSES, drag_x, drag_y);         /* "tap to continue" */
    }
    if (in.down & PAD_PLUS) { if (paused) back(c); else if (chooser) tap(1246, 724); }
    if (in.down & PAD_B) back(c);
    if (focused && !pointer.on && shown(&focus)) {
        Box b = focus.b;
        if (worlds && focus.in) { b.x -= 32; b.w += 64; }        /* their names are wider than they are */
        mark(b, 5 + 1.5f * (float)sin(in.now * 5), 12, 5, breathing(0xffe040ff), 0);
    }
}

/* ---- a level */
enum { SHOVEL = 1, FOOD };
enum { CHOSEN = 4 };                                             /* the state of a packet, at 0xe0 */
enum { IS_PACKET = 0x24b2b60, IS_START = 0x2395690, IS_PAUSE = 0x24a2690, IS_FASTER = 0x24b2f90, IS_SHOVEL = 0x24cd140, IS_FOOD = 0x24c23a0, IS_FROM_PACKET = 0x2422f80, IS_SHOVEL_CURSOR = 0x24d8bc0, IS_FOOD_CURSOR = 0x241d400 };
static struct { int column, row; uint32_t packet; unsigned index; int none, tool, waits, failed, soon; double retry; } play = { .column = 2, .row = 2 };
static Box found(uint32_t type, uint32_t *o) {                   /* a button of the level's bars */
    for (uint32_t at = 0, w; (w = pvz_next(PVZ_WIDGETS, &at));) if (touchable(w) && pvz_is(w, type)) { *o = w; return widget_box(w); }
    *o = 0;
    return (Box){ 0, 0, 0, 0 };
}
static int press(uint32_t type, float from_left) {
    uint32_t o;
    const Box b = found(type, &o);
    if (!o) return 0;
    tap(from_left ? b.x + from_left : mid_x(&b), mid_y(&b));
    return 1;
}
static int packet_ready(uint32_t p) {                            /* what the packet itself looks at when it is touched */
    const uint32_t f = ldu32(p + 0x1c0);
    return !ldu8(p + 0x1d1) && !(f & 2) && (f & 0x28 || ldu32(p + 0xe0) != 3) && f & 0x29;
}
static int by_height(const void *a, const void *b) { const Box *p = &((const Target *)a)->b, *q = &((const Target *)b)->b; return p->y != q->y ? p->y < q->y ? -1 : 1 : p->x < q->x ? -1 : p->x > q->x; }
static unsigned packets(Target *p, unsigned most) {
    unsigned n = 0;
    for (uint32_t at = 0, w; n < most && (w = pvz_next(PVZ_WIDGETS, &at));)
        if (touchable(w) && pvz_is(w, IS_PACKET) && (ldu64(w + 0x1a0) || ldu8(w + 0x1a8))) p[n++] = (Target){ WIDGET, 0, w, 0, widget_box(w), 0 };
    qsort(p, n, sizeof *p, by_height);
    return n;
}
static uint32_t hand(int *tapped) {                              /* what is being planted or used: chosen with a tap, or held by our finger */
    const uint32_t t = ldu32(board + 0x408);
    *tapped = t != 0;
    if (t) return t;
    for (uint32_t k = ldu32(board + 0x3f0), end = ldu32(board + 0x3f8); k < end; k += 8) { const uint32_t h = ldu32(k); if (h && ldu32(h + 0x30) == 2 && !ldu8(h + 0x20)) return h; }
    return 0;
}
static void drop(float x, float y) {                             /* what was chosen goes back: one that a tap chose first needs a finger that holds it */
    int tapped;
    if (hand(&tapped) && tapped) put(HOLDS, x, y);
    let_go();
}
static int playing(Ctx *c) {                                     /* plants can be put, and nothing is over the board */
    const uint32_t app = pvz_global(0x2593760);
    board = app ? ldu32(app + 0x9a8) : 0;
    const uint32_t state = board ? ldu32(board + 0xe0) : 0;
    if (state != 5 && state != 7) return 0;
    look_lawn();
    if (play.column >= lawn.columns) play.column = lawn.columns - 1;
    if (play.row >= lawn.rows) play.row = lawn.rows - 1;
    const Box b = cell(play.column, play.row);
    return window_at(c, mid_x(&b), mid_y(&b)) == board;
}
static void level(Ctx *c, int woke) {
    static Target p[40];
    const unsigned n = packets(p, 40);
    unsigned k = 0;
    int tapped, dropped = 0;
    uint32_t h = woke ? hand(&tapped) : 0;
    if (h && tapped) {                                           /* chosen with a touch of the screen: it goes on with that */
        play.tool = pvz_is(h, IS_SHOVEL_CURSOR) ? SHOVEL : pvz_is(h, IS_FOOD_CURSOR) ? FOOD : 0;
        for (unsigned j = 0; j < n; j++) if (ldu32(p[j].o + 0xe0) == CHOSEN) { play.packet = p[j].o; play.none = play.failed = 0; }
    }
    while (k < n && p[k].o != play.packet) k++;
    if (k == n && n) { k = play.index < n ? play.index : n - 1; play.packet = p[k].o; play.failed = 0; }   /* the first time, or it has gone: planted from a belt */
    if (in.down & (PAD_L | PAD_R) && n) {
        if (!play.none && !play.tool) k = (k + (in.down & PAD_R ? 1 : n - 1)) % n;
        drop(mid_x(&p[k].b), mid_y(&p[k].b)); dropped = 1;
        play.packet = p[k].o; play.none = play.tool = play.failed = play.waits = play.soon = 0;
    }
    play.index = k;

    if (in.dx || in.dy) {
        if (pointer.on) {                                        /* the square comes to where the pointer was */
            pointer.on = 0;
            play.column = (int)fminf(fmaxf((pointer.x - lawn.left) / lawn.wide, 0), (float)lawn.columns - 1); play.row = (int)fminf(fmaxf((pointer.y - lawn.top) / lawn.tall, 0), (float)lawn.rows - 1);
        } else {
            play.column = (int)fminf(fmaxf((float)(play.column + in.dx), 0), (float)lawn.columns - 1); play.row = (int)fminf(fmaxf((float)(play.row + in.dy), 0), (float)lawn.rows - 1);
        }
    }
    const Box square = cell(play.column, play.row);
    move_pointer(mid_x(&square), mid_y(&square));
    const float x = pointer.on ? pointer.x : mid_x(&square), y = pointer.on ? pointer.y : mid_y(&square);
    const uint32_t over = pointer.on ? bar_at(x, y) : 0;

    if (in.down & (PAD_B | PAD_Y)) { const int t = in.down & PAD_B ? SHOVEL : FOOD; drop(x, y); dropped = 1; play.tool = play.tool == t ? 0 : t; play.failed = play.waits = play.soon = 0; }
    if (in.down & PAD_X) { drop(x, y); dropped = 1; play.tool = play.waits = play.soon = 0; play.none = 1; }
    if (in.down & PAD_A && !woke && over) for (unsigned j = 0; j < n; j++) if (p[j].o == over && (j != k || play.none || play.tool)) {   /* a packet, with the pointer */
        drop(x, y); dropped = 1; in.down &= ~PAD_A;
        k = play.index = j; play.packet = over; play.none = play.tool = play.failed = play.waits = play.soon = 0;
    }
    if (in.down & PAD_PLUS && !press(IS_START, 0)) press(IS_PAUSE, 0);   /* to start, when it waits for that; to pause */
    if (in.down & PAD_MINUS) press(IS_FASTER, 0);                /* faster */

    /* what is chosen is taken as soon as it can be, and held over the square */
    h = dropped ? 0 : hand(&tapped);
    if (finger.why == HOLDS && !h) { let_go(); play.retry = in.now + .15; }
    const float low = pointer.on ? 0 : lawn.tall * .3f;          /* the game draws what is held above the finger, so that it is seen: this way it is in the square */
    if (h && (tapped || finger.why == HOLDS) && finger.why != PRESSES) { put(HOLDS, x, y + low); play.waits = 0; }
    else if (!h && !finger.why && !dropped) {
        if (play.waits && ++play.waits > 4) { play.waits = 0; play.failed = 1; }
        else if (!play.waits && !play.failed && in.now > play.retry) {
            uint32_t o = 0;
            if (play.tool == SHOVEL) play.waits = press(IS_SHOVEL, 0);
            else if (play.tool == FOOD) { found(IS_FOOD, &o); if (o && lds32(o + 0x1a0) > 0) play.waits = press(IS_FOOD, 45); else play.tool = 0; }
            else if (!play.none && n && packet_ready(play.packet)) { tap(mid_x(&p[k].b), mid_y(&p[k].b)); play.waits = 1; }
        }
    }
    const int can = h && finger.why == HOLDS && !over && (!pvz_is(h, IS_FROM_PACKET) || ask(c, ldu32(ldu32(h) + 12 * 8), 1, (uint64_t[]){ h }) & 1);   /* what comes from a packet knows where it can be put */

    /* suns and the like: what is near is taken, and everything with ZL or ZR */
    uint32_t asked = 0;
    float ax = 0, ay = 0;
    int taken = 0;
    for (uint32_t at = 0, o; taken < 6 && (o = pvz_next(PVZ_COLLECTABLES, &at));) {
        float a, b;
        if (!falls(o)) continue;
        where(o, &a, &b);
        const float d = hypotf(a - x, b - y);
        if (chosen_only(o)) { if (d < 75) { asked = o; ax = a; ay = b; } continue; }
        if ((d < 120 || in.held & (PAD_ZL | PAD_ZR)) && a > 2 && b > 2 && a < WIDE - 3 && b < TALL - 3 && !bar_at(a, b)) { tap(a, b); taken++; }
    }

    if (in.down & PAD_A && !woke) {
        if (asked) tap(ax, ay);
        else if (finger.why == HOLDS && !over) {
            if (can) { lift(); play.tool = 0; play.retry = in.now + .12; }
            else { let_go(); play.retry = in.now + .3; put(PRESSES, x, y); }   /* what is there may have something to do when touched */
        } else if (play.waits && !over) play.soon = 1;
        else { if (finger.why == HOLDS) let_go(); play.failed = 0; put(PRESSES, x, y); }
    } else if (play.soon && finger.why == HOLDS) { play.soon = 0; if (can) { lift(); play.tool = 0; play.retry = in.now + .12; } }
    if (finger.why == PRESSES) { if (!(in.held & PAD_A) && in.now - finger.since > .05) lift(); else put(PRESSES, x, y); }

    if (n && !play.none && !play.tool) mark(p[k].b, 2, 9, 5, packet_ready(play.packet) ? breathing(0xffe040ff) : 0xb0b0b0d0, 0);
    if (!pointer.on) mark(square, -2, 10, 5, h && !can ? 0xff6050e0 : breathing(h ? 0x80ff60ff : 0xffffffff), h ? 0 : 0xffffff28);
}

static Ctx *now_;
void pad_frame(Ctx *c) {
    static unsigned touches;
    now_ = c;
    look_pad();
    marked = 0;
    if (game_touches() != touches) { touches = game_touches(); on = 0; finger.why = FREE; pointer.on = 0; play.waits = play.soon = 0; }   /* the screen was touched: these fingers went with that */
    if (game_keyboard()) { let_go(); on = 0; return; }
    const int used = in.down || in.dx || in.dy || hypotf(in.rx, in.ry) > .3f, woke = used && !on;
    if (!on && !used) return;
    on = 1;
    if (!pvz_at) {                                               /* another version of the game: only the pointer */
        if (!finger.why) pointer.on = 1;
        move_pointer(0, 0);
        if (in.down & PAD_A || (finger.why && (in.held & PAD_A || in.now - finger.since < .05))) put(PRESSES, pointer.x, pointer.y); else lift();
        if (in.down & PAD_B) { game_key(4, 1); game_key(4, 0); }
    } else if (playing(c)) { focused = 0; level(c, woke); }
    else menus(c, woke);
    mark_pointer();
}
void pad_tell(void (*say)(const char *fmt, ...)) {
    say("pad: on %d, focus %d %x, finger %d, pointer %d at %d,%d, map %x board %x chooser %x, %u targets; square %d,%d packet %u none %d tool %d waits %d failed %d", on, focused ? focus.kind : 0, (unsigned)focus.o, finger.why, pointer.on,
        (int)pointer.x, (int)pointer.y, (unsigned)map, (unsigned)board, (unsigned)chooser, count, play.column, play.row, play.index, play.none, play.tool, play.waits, play.failed);
    for (unsigned k = 0; k < count && k < 120; k++) if (shown(&targets[k])) say("  %d %x in %x at %d,%d %dx%d%s%s", targets[k].kind, (unsigned)targets[k].o, (unsigned)targets[k].in, (int)targets[k].b.x, (int)targets[k].b.y, (int)targets[k].b.w, (int)targets[k].b.h, targets[k].wanted ? " wanted" : "", reachable(now_, &targets[k]) ? "" : ", under something");
}
