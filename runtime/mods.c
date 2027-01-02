/* Changes to the game itself, made while it runs: the translation stays as the original, and each of these goes in the place of
 * one of its functions, or moves something of its own between two frames. Addresses are of libPVZ2.so (pvz.h). */
#include "pvz.h"
#include <stdio.h>
#define SAY host_sayf

uint32_t pvz_at;
int pvz_known(void) {
    /* some functions that are used here and in pad.c, and how they begin: another version of the game would have others there */
    static const struct { uint32_t at, first; } same[] = {
        { 0x1764d3c, 0x6db82beb }, { 0x5c1a08, 0x320003e8 }, { 0x5bdc04, 0xd10103ff }, { 0x5bfdbc, 0xd10203ff }, { 0x163e82c, 0xd10243ff }, { 0x1692ca8, 0xd10103ff }, { 0x1692b44, 0xf81e0ff3 }, { 0x12b2b7c, 0xd10143ff }, { 0x9578d8, 0xd10183ff }, { 0x105cc38, 0xd10143ff }, { 0x5b5dd8, 0xd10203ff }, { 0x6861f4, 0xf940f800 }, { 0x686208, 0xd101c3ff }, { 0xd0b718, 0xd10143ff }, { 0xce4224, 0xb000c168 }, { 0xce41dc, 0xb000c168 }, { 0x81cc84, 0xf81e0ff3 },
    };
    for (uint32_t k = 0; !pvz_at && k < guest_lib_count; k++) if (!strcmp(guest_libs[k].name, "libPVZ2.so")) pvz_at = guest_base + guest_libs[k].start;
    for (unsigned k = 0; pvz_at && k < sizeof same / sizeof *same; k++) if (pvz_at - guest_base + same[k].at >= guest_image_size || ldu32(pvz_at + same[k].at) != same[k].first) { SAY("mods: another version of the game, %#x is not as expected", (unsigned)same[k].at); pvz_at = 0; }
    return pvz_at != 0;
}

/* ---- the game's objects: { table's number, records, how many }, and a record of 48 bytes has the object at 16 */
uint32_t pvz_next(unsigned table, uint32_t *at) {
    const uint32_t all = pvz_global(0x2599a18), first = all ? ldu32(all + 0x18) : 0, n = all ? (ldu32(all + 0x20) - first) / 8 : 0, t = table < n ? ldu32(first + 8 * table) : 0;
    if (!t) return 0;
    for (const uint32_t count = ldu32(t + 0x10), records = ldu32(t + 8); *at < count;) { const uint32_t o = ldu32(records + 48 * (*at)++ + 16); if (o) return o; }
    return 0;
}
uint32_t pvz_behind(uint32_t at) {                            /* a reference to an object: where its record is, and which of those that have been there it was */
    const uint64_t r = ldu64(at);
    const int big = (int)(r >> 48 & 1);
    const uint32_t table = (uint32_t)(r >> 49) & 0x3fff, k = (uint32_t)r & (big ? 0xffffff : 0xffff), which = (uint32_t)(r >> (big ? 24 : 16)) & (big ? 0xffffff : 0xffffffff);
    const uint32_t all = pvz_global(0x2599a18);
    if (!r || r >> 63 || !all) return 0;
    const uint32_t list = all + (table & 0x2000 ? 0 : 0x18), first = ldu32(list), t = (table & 0x1fff) < (ldu32(list + 8) - first) / 8 ? ldu32(first + 8 * (table & 0x1fff)) : 0;
    if (!t || ldu32(t) != table || k >= ldu32(t + 0x10)) return 0;
    const uint32_t record = ldu32(t + 8) + 48 * k;
    return ldu32(record + 24) == which ? ldu32(record + 16) : 0;
}
int pvz_is(uint32_t o, uint32_t type) {                           /* the word before a class's virtual functions leads to its record: how it is made, its name, what it comes from */
    enum { ONE = 0x24e1690, SEVERAL = 0x24e55a0 };               /* the records of a class with one base and of one with more */
    const uint32_t table = o && !ldu32(o + 4) ? ldu32(o) : 0;
    uint32_t t = table - guest_base < guest_image_size && !(table & 7) ? ldu32(table - 8) : 0;
    for (int k = 0; k < 16 && t; k++) {
        if (t == pvz_at + type) return 1;
        if (t - guest_base >= guest_image_size) return 0;
        t = ldu32(t) == pvz_global(ONE) ? ldu32(t + 16) : ldu32(t) == pvz_global(SEVERAL) ? ldu32(t + 24) : 0;
    }
    return 0;
}
int pvz_named(uint32_t w, const char *name) {                    /* its name is of letters of 32 bits; a short one is kept inside */
    const uint32_t s = w + UI_NAME, head = ldu8(s), n = head & 1 ? ldu32(s + 8) : head >> 1, at = head & 1 ? ldu32(s + 16) : s + 4;
    if (n != strlen(name)) return 0;
    for (uint32_t k = 0; k < n; k++) if (ldu32(at + 4 * k) != (uint8_t)name[k]) return 0;
    return 1;
}
int pvz_visible(uint32_t w) {
    for (int k = 0; k < 16 && w; k++) {
        const uint32_t f = ldu32(w + UI_FLAGS);
        if (!(f & UI_VISIBLE)) return 0;
        if (f & UI_ROW) return 1;                                /* it does not matter what it is part of */
        w = pvz_behind(w + 0x70);
    }
    return 1;
}

/* ---- The icons of the maps are put in a row, one after another. The mod has one more, a way to the options from the garden too, that
 * stays where it was made: in the maps, that is the place of the row's last one. It goes after the last one, whichever that is. */
static void icons_apart(Ctx *c) {
    uint32_t extra = 0, at = 0, w;
    while ((w = pvz_next(PVZ_WIDGETS, &at))) if (ldu32(w + UI_FLAGS) & UI_VISIBLE && pvz_named(w, "UIWorldMapSettingsButtonAlt")) { extra = w; break; }
    if (!extra) return;
    const PvzRect is = pvz_rect(extra + UI_RECT);
    int32_t x = 0, y = 0;
    for (at = 0; (w = pvz_next(PVZ_WIDGETS, &at));) {
        if (w == extra || (ldu32(w + UI_FLAGS) & (UI_VISIBLE | UI_ROW)) != (UI_VISIBLE | UI_ROW)) continue;
        const PvzRect r = pvz_rect(w + UI_RECT);
        if (r.w == is.w && r.h == is.h && r.x < 600 && r.x + r.w + 11 > x) { x = r.x + r.w + 11; y = r.y; }
    }
    if (!x || (x == is.x && y == is.y)) return;
    const uint32_t from = (uint32_t)guest_apply(c, pvz_at + 0x5bdc04, 1, (uint64_t[]){ extra });
    Ctx t = *c;
    t.x[0] = extra;
    t.f[0].s = ldf32(from) + (float)(x - is.x); t.f[1].s = ldf32(from + 4) + (float)(y - is.y);
    guest_call(&t, pvz_at + 0x5c1a08);
    static int told;
    if (told++ < 4) SAY("mods: the second button of options goes from %d, %d to %d, %d", (int)is.x, (int)is.y, (int)x, (int)y);
}

/* ---- What is drawn in a window of its own, as the letters of the news, is cut at its edges one triangle at a time, with memory asked
 * for and given back for each; also those that are wholly inside, and those wholly outside, which are most of a long text. Here only
 * what crosses an edge goes that way: what is inside is drawn without cutting, and what is outside is not drawn.
 * x1 the device, x3 triangles of 3 vertices of 32 bytes, x4 how many, x6 the window { x, y, w, h }; s0 and s1 are added to each place,
 * and then goes the last of the device's matrices. */
enum { CUT = 0x1764d3c };
static uint32_t cut;
static void cut_less(Ctx *c) {
    const uint32_t dev = (uint32_t)c->x[1], from = (uint32_t)c->x[3], window = (uint32_t)c->x[6], stack = ldu32(dev + 0x50);
    const int n = (int)(int32_t)c->x[4];
    float m[6] = { 1, 0, 0, 0, 1, 0 };
    if (!window || n < 1 || n > 65536) { guest_call(c, cut); return; }
    const PvzRect r = pvz_rect(window);
    if (!r.x && !r.y && r.w == lds32(dev + 0x3c) && r.h == lds32(dev + 0x40)) { guest_call(c, cut); return; }
    if (stack != ldu32(dev + 0x48)) for (unsigned k = 0; k < 6; k++) m[k] = ldf32(stack - 0x24 + 4 * k);
    if (m[1] != 0 || m[3] != 0 || !(m[0] > 0) || !(m[4] > 0)) { guest_call(c, cut); return; }   /* something that turns */
    /* the window, where the vertices are before they are moved; what is less than a pixel from an edge counts as across it */
    const float mx = m[2] / m[0] + c->f[0].s, my = m[5] / m[4] + c->f[1].s, px = 1 / m[0], py = 1 / m[4];
    const float left = (float)r.x / m[0] - mx, right = (float)(r.x + r.w) / m[0] - mx, top = (float)r.y / m[4] - my, foot = (float)(r.y + r.h) / m[4] - my;
    for (int k = 0, start = 0, kind = -1; k <= n; k++) {
        int is = -2;                                             /* 0 outside, 1 inside, 2 across an edge */
        if (k < n) {
            const uint32_t v = from + 96 * (uint32_t)k;
            const float a = ldf32(v + 4), b = ldf32(v + 36), d = ldf32(v + 68);
            if ((a < top - py && b < top - py && d < top - py) || (a > foot + py && b > foot + py && d > foot + py)) is = 0;
            else {
                const float e = ldf32(v), f = ldf32(v + 32), g = ldf32(v + 64);
                if ((e < left - px && f < left - px && g < left - px) || (e > right + px && f > right + px && g > right + px)) is = 0;
                else is = a >= top + py && b >= top + py && d >= top + py && a <= foot - py && b <= foot - py && d <= foot - py
                       && e >= left + px && f >= left + px && g >= left + px && e <= right - px && f <= right - px && g <= right - px ? 1 : 2;
            }
        }
        if (is == kind) continue;
        if (kind > 0) {
            Ctx t = *c;
            t.x[3] = from + 96 * (uint32_t)start; t.x[4] = (uint32_t)(k - start);
            if (kind == 1) t.x[6] = 0;
            guest_call(&t, cut);
        }
        start = k; kind = is;
    }
}

/* ---- Pictures that the game asks for by a name that its files do not have: the whole screen of the minigames and the front of a world
 * that is not open yet. A purple one with an X is drawn for each. In their place go others that the files do have: the lawn of that
 * world, and for the minigames the picture of the title and the buttons of the other menus. Those of a group that is not in memory are
 * read when they are first asked for, and given back when the screen is closed. */
enum { PICTURE = 0x9578d8, PICTURE2 = 0x105cc38, PICTURE3 = 0x5b5dd8, GROUP_LOAD = 0xce4224, GROUP_FREE = 0xce41dc, PREVIEW = 0xd0b718, SHOW = 0x81cc84, CHOSEN = 0x6861f4, PRESSED = 0x686208 };
static uint32_t picture, picture2, picture3, preview;
enum { MINIGAMES, FRONT, GROUPS };
static struct { const char *group; uint32_t screen; int loaded; } groups[GROUPS] = { { "MainMenu_Background", 0x24328a0, 0 }, { "UI_VaseBreakerMenu", 0x24271c0, 0 } };   /* and the class of the screen that has it */
static uint32_t text(const char *from) {                         /* a std::string, good until four more have been made */
    static struct { uint64_t size, n, at; char s[72]; } all[4] __attribute__((aligned(8)));
    static unsigned k;
    const unsigned i = k++ & 3;
    snprintf(all[i].s, sizeof all[i].s, "%s", from);
    stu64(ADDR(&all[i].size), sizeof all[i].s | 1); stu64(ADDR(&all[i].n), strlen(all[i].s)); stu64(ADDR(&all[i].at), ADDR(all[i].s));
    return ADDR(&all[i]);
}
static void need(Ctx *c, int g) {
    if (groups[g].loaded) return;
    groups[g].loaded = 1;
    guest_apply(c, pvz_at + GROUP_LOAD, 1, (uint64_t[]){ text(groups[g].group) });
}
static uint32_t other_name(Ctx *c, uint32_t s) {
    static const struct { const char *name, *use; } game_room[] = {
        { "BACKDROP", "IMAGE_MAINMENU_BACKGROUND" },
        { "EXIT_BTTN", "IMAGE_UI_GENERIC_CLOSE_CIRCLE" }, { "EXIT_BTTN_DOWN", "IMAGE_UI_GENERIC_CLOSE_CIRCLE_DOWN" },
        { "BUTTON", "IMAGE_UI_GENERIC_GREENBUTTON" }, { "BUTTON_DWN", "IMAGE_UI_GENERIC_GREENBUTTON_DOWN" },
        { "VASEBREAKER_ICON", "IMAGE_UI_GENERIC_BUTTON_HUD_MINIGAMES_NORMAL" }, { "BEGHOULED_ICON", "IMAGE_UI_SUNFLOWER" },
    };
    static const struct { const char *world, *lawn; } fronts[] = {
        { "EGYPT", "EGYPT" }, { "PIRATE", "PIRATE" }, { "COWBOY", "WEST" }, { "FUTURE", "FUTURE" }, { "DARK", "DARKAGES" }, { "BEACH", "BEACH" }, { "ICEAGE", "ICEAGE" },
        { "LOSTCITY", "LOSTCITY" }, { "EIGHTIES", "EIGHTIES" }, { "DINO", "DINO" }, { "MODERN", "MODERN" }, { "STEAM", "STEAM" }, { "CARNIVAL", "CARNIVAL" }, { "HOLIDAY", "HOLIDAY" },
    };
    static const char room[] = "IMAGE_UI_GAME_ROOM_GAME_ROOM_", front[] = "IMAGE_UI_WORLD_PREVIEW_";
    const uint32_t big = ldu8(s) & 1, n = big ? ldu32(s + 8) : ldu8(s) >> 1, at = big ? ldu32(s + 16) : s + 1;
    char name[80], use[72];
    if (n < sizeof front || n >= sizeof name || memcmp(PTR(char, at), "IMAGE_UI_", 9)) return s;
    memcpy(name, PTR(char, at), n); name[n] = 0;
    if (!strncmp(name, room, sizeof room - 1)) {
        for (unsigned k = 0; k < sizeof game_room / sizeof *game_room; k++) if (!strcmp(name + sizeof room - 1, game_room[k].name)) { need(c, MINIGAMES); return text(game_room[k].use); }
    } else if (!strncmp(name, front, sizeof front - 1) && n > sizeof front + 4 && !strcmp(name + n - 5, "_HERO")) {
        const char *lawn = "TUTORIAL";
        name[n - 5] = 0;
        for (unsigned k = 0; k < sizeof fronts / sizeof *fronts; k++) if (!strcmp(name + sizeof front - 1, fronts[k].world)) lawn = fronts[k].lawn;
        snprintf(use, sizeof use, "IMAGE_UI_ARCADEMENU_BG_%s", lawn);
        need(c, FRONT);
        return text(use);
    }
    return s;
}
static void find_picture(Ctx *c) { c->x[1] = other_name(c, (uint32_t)c->x[1]); guest_call(c, picture); }
static void find_picture2(Ctx *c) { c->x[0] = other_name(c, (uint32_t)c->x[0]); guest_call(c, picture2); }
static void find_picture3(Ctx *c) { c->x[0] = other_name(c, (uint32_t)c->x[0]); guest_call(c, picture3); }
static void no_mark(Ctx *c) { (void)c; }                          /* beside the minigame that is chosen goes something that moves, that is not there either: a sun is in its place */
/* when one is pressed, that which moves has to end before the minigame is opened, and as it is not there, it never does: what was to be
 * called then is called in the next frame. It is a record of 48 bytes: for whom at 24, and by what at 40 */
static uint8_t then[48] __attribute__((aligned(8)));
static void pressed(Ctx *c) { memcpy(then, PTR(uint8_t, (uint32_t)c->x[1]), sizeof then); }
static void open_preview(Ctx *c) {                               /* it has two pictures, one for when the files are not complete, and that one is on top */
    const uint32_t screen = (uint32_t)c->x[0];
    guest_call(c, preview);
    Ctx t = *c;
    guest_apply(&t, pvz_at + SHOW, 3, (uint64_t[]){ screen, text("WorldImage50MBBox"), 0 });
}
static int open(uint32_t screen, uint32_t which) {               /* whether a screen of this class is open; which: that one, 0: any */
    const uint32_t app = pvz_global(0x25a4618), all = app ? ldu32(app + 0x380) : 0;
    for (uint32_t n = all ? ldu32(all + 16) : 0, k = 0; n && n != all + 8 && k < 2000; n = ldu32(n + 8), k++) if (pvz_is(ldu32(n + 16), screen) && (!which || ldu32(n + 16) == which)) return 1;
    return 0;
}
static void open_minigame(Ctx *c) {
    const uint32_t whom = ldu32(ADDR(then + 24)), f = ldu32(ADDR(then + 40));
    if (!f) return;
    stu32(ADDR(then + 40), 0);
    if (open(groups[MINIGAMES].screen, whom)) guest_apply(c, f, 2, (uint64_t[]){ ADDR(then), text("animation2") });
}
static void give_back(Ctx *c) {                                  /* loaded: 1 while its screen is open, more the longer it is not */
    for (int g = 0; g < GROUPS; g++) if (groups[g].loaded) {
        if (open(groups[g].screen, 0)) { groups[g].loaded = 1; continue; }
        if (++groups[g].loaded < 3) continue;
        groups[g].loaded = 0;
        guest_apply(c, pvz_at + GROUP_FREE, 1, (uint64_t[]){ text(groups[g].group) });
        SAY("mods: %s is given back", groups[g].group);
    }
}

void mods_start(void) {
    if (!pvz_known()) return;
    cut = guest_hook(pvz_at + CUT, guest_export(cut_less));
    picture = guest_hook(pvz_at + PICTURE, guest_export(find_picture));
    picture2 = guest_hook(pvz_at + PICTURE2, guest_export(find_picture2));
    picture3 = guest_hook(pvz_at + PICTURE3, guest_export(find_picture3));
    guest_hook(pvz_at + CHOSEN, guest_export(no_mark));
    guest_hook(pvz_at + PRESSED, guest_export(pressed));
    preview = guest_hook(pvz_at + PREVIEW, guest_export(open_preview));
    SAY("mods: %d", (cut != 0) + (picture != 0) + (picture2 != 0) + (picture3 != 0) + (preview != 0));
}
void mods_frame(Ctx *c) {
    static uint32_t n;
    if (!pvz_at) return;
    open_minigame(c);
    if (!(n++ % 8)) { icons_apart(c); give_back(c); }
}
