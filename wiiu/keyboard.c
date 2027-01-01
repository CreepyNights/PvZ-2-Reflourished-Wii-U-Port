/* The keyboard of keyboard.h: five rows of keys, for the GamePad's screen and for its buttons. */
#include "keyboard.h"
#include "font.h"
#include <math.h>
#include <string.h>

enum { SHIFT = 1, PAGE = 2, ERASE = '\b', DONE = '\n' };
enum { ROUND = 14, GAP = 4, DEEP = 6 };                          /* pixels: of the corners, around each key, and of its side */
#define PANEL 0x3a2414ffu
#define YELLOW 0xffd23effu
#define DARK 0x3a2414ffu
#define WHITE 0xffffffffu
static const uint16_t *const pages[2][KEYS_ROWS] = {
    { u"1234567890", u"qwertyuiop", u"asdfghjkl\u00f1", u"\1zxcvbnm\b", u"\2, .\n" },
    { u"1234567890", u"\u00e1\u00e9\u00ed\u00f3\u00fa\u00fc\u00bf?\u00a1!", u"-_'\"():;/@", u"\1#&*+=%$\b", u"\2, .\n" },
};
uint32_t keys_pixels[KEYS_ROWS][KEYS_ROW * KEYS_W];
static struct { int code, x, w; } keys[KEYS_ROWS][10];
static int count[KEYS_ROWS], page, shift;                        /* shift: 1 for one letter, 2 until it is pressed again */
static int down_row, down_key, row, key;                         /* the one under the finger, and the one that the buttons chose; row -1: none */
static unsigned changed, before;
static uint32_t next;

static int letter(int code) { return (code >= 'a' && code <= 'z') || (code >= 0xe0 && code < 0xff); }
static int width(int code) { return code == SHIFT || code == PAGE || code == ERASE ? 192 : code == ' ' ? 576 : code == DONE ? 256 : 128; }

static uint32_t mix(uint32_t a, uint32_t b, int part) {          /* part of 256 of b */
    uint32_t v = 0;
    for (int s = 0; s < 32; s += 8) v |= (uint32_t)((int)(a >> s & 255) + (((int)(b >> s & 255) - (int)(a >> s & 255)) * part + 128) / 256) << s;
    return v;
}
static void box(uint32_t *to, int x, int y, int w, int h, uint32_t color) {
    static uint16_t corner[ROUND][ROUND];
    if (!corner[ROUND - 1][ROUND - 1]) for (int v = 0; v < ROUND; v++) for (int u = 0; u < ROUND; u++) {
        const float a = (float)u + 0.5f, b = (float)v + 0.5f, in = (float)ROUND + 0.5f - sqrtf(a * a + b * b);
        corner[ROUND - 1 - v][ROUND - 1 - u] = (uint16_t)(in <= 0 ? 0 : in >= 1 ? 256 : in * 256);
    }
    for (int v = 0; v < h; v++) for (int u = 0; u < w; u++) {
        const int a = u < w - 1 - u ? u : w - 1 - u, b = v < h - 1 - v ? v : h - 1 - v;
        uint32_t *p = &to[(y + v) * KEYS_W + x + u];
        *p = a < ROUND && b < ROUND ? mix(*p, color, corner[b][a]) : color;
    }
}
static void bar(uint32_t *to, int x, int y, int w, uint32_t color) { for (int v = 0; v < 5; v++) for (int u = 0; u < w; u++) to[(y + v) * KEYS_W + x + u] = color; }
/* A letter of 8x8 points, as large as is wanted: between the points it goes gradually, and its edge is where it is half. */
static void draw(uint32_t *to, uint64_t points, int x, int y, int size, uint32_t color) {
    for (int v = 0; v < size; v++) for (int u = 0; u < size; u++) {
        const int a = (2 * u + 1) * 1024 / size - 128 + 256, b = (2 * v + 1) * 1024 / size - 128 + 256, fa = a & 255, fb = b & 255;
        int at[2][2];
        for (int k = 0; k < 4; k++) {
            const int i = (a >> 8) - 1 + (k & 1), j = (b >> 8) - 1 + (k >> 1);
            at[k >> 1][k & 1] = i >= 0 && i < 8 && j >= 0 && j < 8 && (points >> (8 * j + i) & 1);
        }
        const int in = (at[0][0] * (256 - fa) + at[0][1] * fa) * (256 - fb) + (at[1][0] * (256 - fa) + at[1][1] * fa) * fb;   /* of 65536 */
        const int part = ((in - 32768) >> 8) * size / 8 + 128;
        if (part > 0) { uint32_t *p = &to[(y + v) * KEYS_W + x + u]; *p = mix(*p, color, part > 256 ? 256 : part); }
    }
}
static void draw_letter(uint32_t *to, int code, int x, int y, int size, uint32_t color) {
    static const struct { uint8_t code, plain; uint16_t mark; } marked[] = {
        { 0xe1, 'a', 0x1830 }, { 0xe9, 'e', 0x1830 }, { 0xed, 'i', 0x1830 }, { 0xf3, 'o', 0x1830 }, { 0xfa, 'u', 0x1830 }, { 0xfc, 'u', 0x33 }, { 0xf1, 'n', 0x3b6e },
    };
    uint64_t points = 0;
    for (unsigned k = 0; k < sizeof marked / sizeof *marked; k++) {
        const int large = code == marked[k].code - 32;
        if (!large && code != marked[k].code) continue;
        code = marked[k].plain - (large ? 32 : 0);
        points = code == 'i' ? ~0xffffull : ~0ull;               /* without its dot */
        if (large) y += size / 8;
        draw(to, marked[k].mark, x, y - size / 8 * (large ? 3 : 1), size, color);
    }
    if (!points) points = ~0ull;
    if (code == 0xbf || code == 0xa1) {                          /* upside down */
        const uint64_t was = letters[(code == 0xbf ? '?' : '!') - 32];
        points = 0;
        for (int k = 0; k < 64; k++) points |= (was >> k & 1) << (63 - k);
        if (code == 0xbf) points >>= 2;                          /* its two empty columns are now on the left */
    } else points &= letters[code - 32];
    draw(to, points, x, y, size, color);
}
static void draw_row(int r) {
    uint32_t *to = keys_pixels[r];
    for (int k = 0; k < KEYS_ROW * KEYS_W; k++) to[k] = PANEL;
    for (int k = 0; k < count[r]; k++) {
        const int code = keys[r][k].code, pressed = r == down_row && k == down_key, x = keys[r][k].x + GAP, w = keys[r][k].w - 2 * GAP, h = KEYS_ROW - 2 * GAP - DEEP;
        const int special = code < ' ', y = GAP + (pressed ? DEEP : 0), on = code == SHIFT && shift;
        const uint32_t face = pressed || on ? YELLOW : code == DONE ? 0x5fa02affu : special ? 0x9c6230ffu : 0xf6ebd0ffu, ink = pressed || on || !special ? DARK : WHITE;
        if (r == row && k == key) box(to, x - GAP, 0, w + 2 * GAP, KEYS_ROW, WHITE);
        box(to, x, GAP + DEEP, w, h, mix(face, 0x000000ffu, 110));
        box(to, x, y, w, h, face);
        const int middle = x + w / 2, top = y + (h - 35) / 2;
        switch (code) {
        case SHIFT: draw(to, 0x003c3c3cff7e3c18ull, middle - 20, top, 40, ink); if (shift == 2) bar(to, middle - 20, top + 39, 40, ink); break;
        case ERASE: draw(to, 0x00080cfefffe0c08ull, middle - 20, top, 40, ink); break;
        case ' ': bar(to, middle - 120, y + h / 2 + 8, 240, ink); break;
        case DONE: draw_letter(to, 'O', middle - 36, top, 40, ink); draw_letter(to, 'K', middle + 2, top, 40, ink); break;
        case PAGE: for (int n = 0; n < 3; n++) draw_letter(to, page ? "abc"[n] : "?!\xf1"[n] & 255, middle - 48 + 32 * n, top + 3, 32, ink); break;
        default: draw_letter(to, code, middle - 20 + 3, top, 40, ink);
        }
    }
    changed |= 1u << r;
}
static void lay(void) {                                          /* all of it */
    for (int r = 0; r < KEYS_ROWS; r++) {
        int x = 0, n = 0;
        for (const uint16_t *s = pages[page][r]; *s; s++, n++) {
            keys[r][n].code = shift && letter(*s) ? *s - 32 : *s; keys[r][n].x = x; keys[r][n].w = width(*s);
            x += width(*s);
        }
        count[r] = n;
        draw_row(r);
    }
}
static int key_at(int r, int x) { int k = count[r] - 1; while (k && x < keys[r][k].x) k--; return k; }

void keys_open(void) {
    page = 0; shift = 1; down_row = row = -1; before = ~0u;      /* what is already held was not for it */
    lay();
}
unsigned keys_changed(void) { const unsigned c = changed; changed = 0; return c; }

static const char *press(int r, int k) {
    static char s[3];
    int code = keys[r][k].code;
    if (code == SHIFT) { shift = (shift + 1) % 3; lay(); return 0; }
    if (code == PAGE) { page = !page; shift = 0; lay(); return 0; }
    if (code == ERASE) return "\b";
    if (code == DONE) return "\n";
    if (code < 0x80) { s[0] = (char)code; s[1] = 0; }
    else { s[0] = (char)(0xc0 | code >> 6); s[1] = (char)(0x80 | (code & 63)); s[2] = 0; }
    if (shift == 1 && letter(pages[page][r][k])) { shift = 0; lay(); }
    return s;
}
static void go(unsigned to) {                                    /* the buttons choose another key */
    const int was = row;
    if (row < 0) { row = 2; key = 4; draw_row(row); return; }
    const int middle = keys[row][key].x + keys[row][key].w / 2;
    if (to & KEYS_LEFT) key = key ? key - 1 : count[row] - 1;
    if (to & KEYS_RIGHT) key = key + 1 < count[row] ? key + 1 : 0;
    if (to & KEYS_UP) row = row ? row - 1 : KEYS_ROWS - 1;
    if (to & KEYS_DOWN) row = row + 1 < KEYS_ROWS ? row + 1 : 0;
    if (row != was) { key = key_at(row, middle); draw_row(was); }
    draw_row(row);
}
const char *keys_input(uint32_t ms, unsigned held, int x, int y) {
    enum { MOVES = KEYS_LEFT | KEYS_RIGHT | KEYS_UP | KEYS_DOWN };
    const unsigned fresh = held & ~before;
    const char *s = 0;
    if (before != ~0u && before & ~held & KEYS_TOUCH && down_row >= 0) { const int r = down_row; down_row = -1; draw_row(r); }
    before = held;
    unsigned act = fresh;
    if (fresh) next = ms + 400;
    else if ((int32_t)(ms - next) >= 0) {                        /* some go on while they are held */
        act = held & (MOVES | KEYS_ERASE);
        if (held & KEYS_TOUCH && down_row >= 0 && keys[down_row][down_key].code == ERASE) act |= KEYS_ERASE;
        next = ms + 80;
    }
    if (fresh & KEYS_TOUCH && y >= KEYS_TOP && y < 720) {
        const int r = (y - KEYS_TOP) / KEYS_ROW, k = key_at(r, x);
        down_row = r; down_key = k;
        s = press(r, k);
        draw_row(r);
    }
    if (act & MOVES) go(act);
    if (s) return s;
    if (fresh & KEYS_SHIFT) { shift = (shift + 1) % 3; lay(); }
    if (fresh & KEYS_PRESS) { if (row < 0) go(0); else if ((s = press(row, key))) return s; }
    return fresh & KEYS_DONE ? "\n" : act & KEYS_ERASE ? "\b" : fresh & KEYS_SPACE ? " " : 0;
}
