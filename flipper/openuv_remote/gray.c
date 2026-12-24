#include "gray.h"

/* 4x4 Bayer matrix, values 0..15 scaled later to 0..255. */
static const uint8_t BAYER[4][4] = {
	{ 0, 8, 2, 10 },
	{ 12, 4, 14, 6 },
	{ 3, 11, 1, 9 },
	{ 15, 7, 13, 5 }
};

static void rgb565_unpack(uint16_t c, uint8_t *r, uint8_t *g, uint8_t *b)
{
	*r = (uint8_t)(((c >> 11) & 0x1Fu) * 255u / 31u);
	*g = (uint8_t)(((c >> 5) & 0x3Fu) * 255u / 63u);
	*b = (uint8_t)((c & 0x1Fu) * 255u / 31u);
}

uint8_t gray_luma(uint16_t rgb565)
{
	uint8_t r, g, b;

	rgb565_unpack(rgb565, &r, &g, &b);
	return (uint8_t)((r * 77u + g * 150u + b * 29u) >> 8);
}

uint8_t gray_hue(uint16_t rgb565)
{
	uint8_t r, g, b, mx, mn, d;

	rgb565_unpack(rgb565, &r, &g, &b);
	mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
	mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
	d = (uint8_t)(mx - mn);
	if (d < 16u)
		return 0; /* near grey: no hue phase */
	if (mx == r)
		return (g >= b) ? 1u : 6u;
	if (mx == g)
		return (b >= r) ? 3u : 2u;
	return (r >= g) ? 5u : 4u;
}

static uint8_t apply_invert(uint8_t on, bool invert)
{
	if (invert)
		on = (uint8_t)!on;
	return on;
}

static uint8_t pixel_sharp(uint8_t lum)
{
	return lum >= GRAY_SHARP_LEVEL ? 1u : 0u;
}

static uint8_t pixel_dither(uint16_t rgb565, uint8_t lum, unsigned x, unsigned y)
{
	uint8_t hue = gray_hue(rgb565);
	unsigned bx = (x + hue) & 3u;
	unsigned by = (y + (hue * 2u)) & 3u;
	uint8_t thresh = (uint8_t)(BAYER[by][bx] * 16u + 8u);

	if (lum < 12u)
		return 0;
	if (lum > 243u)
		return 1;
	return lum > thresh ? 1u : 0u;
}

static uint8_t pixel_temporal(uint8_t lum, unsigned frame)
{
	unsigned phase = frame % GRAY_TEMPORAL_FRAMES;
	uint8_t thresh = (uint8_t)(phase * (256u / GRAY_TEMPORAL_FRAMES) +
	                           (256u / GRAY_TEMPORAL_FRAMES) / 2u);

	if (lum < 12u)
		return 0;
	if (lum > 243u)
		return 1;
	return lum > thresh ? 1u : 0u;
}

uint8_t gray_pixel_mode(uint16_t rgb565, unsigned x, unsigned y, bool invert,
                        uint8_t mode, unsigned frame)
{
	uint8_t lum = gray_luma(rgb565);
	uint8_t on;

	if (mode == GRAY_SHARP)
		on = pixel_sharp(lum);
	else if (mode == GRAY_TEMPORAL)
		on = pixel_temporal(lum, frame);
	else
		on = pixel_dither(rgb565, lum, x, y);
	return apply_invert(on, invert);
}

uint8_t gray_pixel(uint16_t rgb565, unsigned x, unsigned y, bool invert)
{
	return gray_pixel_mode(rgb565, x, y, invert, GRAY_DITHER, 0);
}

void gray_render_half_mode(const uint8_t *frame4, const uint16_t pal[RP_PALETTE_N],
                           bool invert, unsigned y0, uint8_t mode, unsigned frame,
                           uint8_t *bits)
{
	unsigned y, x;

	if (y0 + RP_VIEW_H > RP_SCREEN_H)
		y0 = 0;
	for (y = 0; y < RP_VIEW_H; y++) {
		unsigned src_y = y0 + y;
		for (x = 0; x < RP_SCREEN_W; x += 8u) {
			uint8_t byte = 0;
			unsigned b;

			for (b = 0; b < 8u; b++) {
				unsigned px = x + b;
				uint8_t packed = frame4[src_y * (RP_SCREEN_W / 2u) + (px / 2u)];
				uint8_t idx = (px & 1u) ? (packed & 0x0Fu) : (packed >> 4);
				if (gray_pixel_mode(pal[idx], px, src_y, invert, mode, frame))
					byte |= (uint8_t)(1u << b);
			}
			bits[y * (RP_SCREEN_W / 8u) + (x / 8u)] = byte;
		}
	}
}

void gray_render_half(const uint8_t *frame4, const uint16_t pal[RP_PALETTE_N],
                      bool invert, unsigned y0, uint8_t *bits)
{
	gray_render_half_mode(frame4, pal, invert, y0, GRAY_DITHER, 0, bits);
}

unsigned gray_diff_bits(const uint8_t *a, const uint8_t *b, unsigned nbytes)
{
	unsigned i, n = 0;

	for (i = 0; i < nbytes; i++) {
		uint8_t v = (uint8_t)(a[i] ^ b[i]);
		while (v) {
			n += v & 1u;
			v = (uint8_t)(v >> 1);
		}
	}
	return n;
}
