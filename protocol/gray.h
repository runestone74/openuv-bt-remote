/* Colour to 1-bit conversion for a monochrome remote LCD.
 *
 * The radio screen is RGB565. A 1-bit panel cannot show those colours. Each colour is
 * turned into a luminance, then drawn with an ordered Bayer dither whose
 * phase depends on hue. Similar brightness with different hue therefore
 * keeps a different texture, so the radio's theme colours stay distinct.
 * Invert flips every output bit after dithering.
 */
#ifndef REMOTE_GRAY_H
#define REMOTE_GRAY_H

#include <stdbool.h>
#include <stdint.h>

#include "remote_proto.h"

uint8_t gray_luma(uint16_t rgb565);
uint8_t gray_hue(uint16_t rgb565);
/* 1 = lit pixel on the Flipper, 0 = dark. */
uint8_t gray_pixel(uint16_t rgb565, unsigned x, unsigned y, bool invert);

/* Render one 128 x 64 half of the 128 x 128 4-bit frame into an XBM buffer.
 * y0 is 0 for the upper half and 64 for the lower half.
 * bits: row-major, 16 bytes per row, LSB is the left pixel (Flipper XBM). */
void gray_render_half(const uint8_t *frame4, const uint16_t pal[RP_PALETTE_N],
                      bool invert, unsigned y0, uint8_t *bits);

/* Count differing bits between two packed frames. */
unsigned gray_diff_bits(const uint8_t *a, const uint8_t *b, unsigned nbytes);

#endif
