/* Pictures as the game gives them, turned into what the console's GPU reads: whole small tiles, and blocks it knows. */
#ifndef TEXELS_H
#define TEXELS_H
#include <stdint.h>
/* A surface in tiles of 8x8 elements (GX2_TILE_MODE_TILED_1D_THIN1). An element is a pixel, or a block of 4x4. */
typedef struct { uint8_t *data; uint32_t pitch, size; } Tiles;       /* pitch in elements, a multiple of 8; size: 1, 2, 4, 8 or 16 bytes */
void tiles_row(const Tiles *t, uint32_t x, uint32_t y, uint32_t n, const void *row);
void texels_start(void);                                            /* once, before etc1_to_bc1 */
void etc1_to_bc1(const uint8_t from[8], uint8_t to[8]);              /* the GPU has no ETC1; the result has the same size */
void etc2_to_bc1(const uint8_t from[8], uint8_t to[8]);              /* ETC2 is ETC1 with three more kinds of blocks */
void etc2_to_bc3(const uint8_t from[16], uint8_t to[16]);            /* and eight bytes of transparency before each one */
void etc2_pixels(const uint8_t from[8], uint8_t rgb[16][3]);
void etc1_pixels(const uint8_t from[8], uint8_t rgb[16][3]);         /* what it stands for, by rows */
#endif
