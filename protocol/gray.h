/* Colour to 1-bit conversion for a monochrome remote LCD.
 *
 * The radio screen is RGB565. A 1-bit panel cannot show those colours.
 * Three modes are available:
 *
 *   Sharp     luminance threshold: text and labels are solid pixels
 *   Dither    ordered Bayer dither whose phase depends on hue
 *   Temporal  frame-rate modulation: pixels toggle across frames so the
 *             average brightness follows luminance without a dot pattern
 *
 * Invert flips every output bit after the chosen mode.
 */
#ifndef REMOTE_GRAY_H
#define REMOTE_GRAY_H

#include <stdbool.h>
#include <stdint.h>

#include "remote_proto.h"

enum {
	GRAY_SHARP    = 0,
	GRAY_DITHER   = 1,
	GRAY_TEMPORAL = 2,
	GRAY_MODE_COUNT
};

#define GRAY_SHARP_LEVEL     80u
#define GRAY_TEMPORAL_FRAMES 8u

uint8_t gray_luma(uint16_t rgb565);
uint8_t gray_hue(uint16_t rgb565);
/* 1 = lit pixel on the Flipper, 0 = dark. Dither mode, kept for callers
 * that do not pass a display mode. */
uint8_t gray_pixel(uint16_t rgb565, unsigned x, unsigned y, bool invert);
uint8_t gray_pixel_mode(uint16_t rgb565, unsigned x, unsigned y, bool invert,
                        uint8_t mode, unsigned frame);

/* Render one 128 x 64 half of the 128 x 128 4-bit frame into an XBM buffer.
 * y0 is 0 for the upper half and 64 for the lower half.
 * bits: row-major, 16 bytes per row, LSB is the left pixel (Flipper XBM). */
void gray_render_half(const uint8_t *frame4, const uint16_t pal[RP_PALETTE_N],
                      bool invert, unsigned y0, uint8_t *bits);
void gray_render_half_mode(const uint8_t *frame4, const uint16_t pal[RP_PALETTE_N],
                           bool invert, unsigned y0, uint8_t mode, unsigned frame,
                           uint8_t *bits);

/* Count differing bits between two packed frames. */
unsigned gray_diff_bits(const uint8_t *a, const uint8_t *b, unsigned nbytes);

#endif
