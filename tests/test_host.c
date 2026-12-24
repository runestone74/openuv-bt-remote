/* Host tests for the BT Remote link: screen transfer, keys, reconnect,
 * grayscale display modes, invert, half-screen crop, and snapshot frames. */
#include <stdio.h>
#include <string.h>

#include "gray.h"
#include "remote_proto.h"

static int g_fail;
static int g_pass;

#define CHECK(cond) do { \
	if (cond) { g_pass++; } \
	else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

/* OpenUV theme defaults, RGB565. */
static const uint16_t THEME[RP_PALETTE_N] = {
	0x0000, /* BG */
	0x18C4, /* BAR  RGB565(22,26,36) approx rebuilt below */
	0xFFFF, /* TEXT */
	0x94B4, /* DIM */
	0x2967, /* FAINT */
	0x241F, /* ACCENT */
	0x767F, /* INFO */
	0x06EA, /* RX */
	0xF945, /* TX */
	0xFE60, /* WARN */
	0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000
};

static uint16_t rgb565(unsigned r, unsigned g, unsigned b)
{
	return (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

static void fill_theme(uint16_t pal[RP_PALETTE_N])
{
	unsigned i;

	pal[0] = rgb565(0, 0, 0);
	pal[1] = rgb565(22, 26, 36);
	pal[2] = rgb565(255, 255, 255);
	pal[3] = rgb565(148, 153, 163);
	pal[4] = rgb565(45, 48, 56);
	pal[5] = rgb565(40, 130, 255);
	pal[6] = rgb565(120, 200, 255);
	pal[7] = rgb565(0, 220, 80);
	pal[8] = rgb565(255, 40, 40);
	pal[9] = rgb565(255, 200, 0);
	for (i = 10; i < RP_PALETTE_N; i++)
		pal[i] = 0;
	(void)THEME;
}

typedef struct {
	RpMsg last;
	unsigned count;
	unsigned keys;
	unsigned tiles;
	unsigned frames;
	unsigned readies;
	unsigned hellos;
	uint8_t last_key;
	uint8_t last_act;
	uint8_t last_seq;
} Sink;

static void on_msg(void *user, const RpMsg *msg)
{
	Sink *s = (Sink *)user;

	s->last = *msg;
	s->count++;
	if (msg->type == RP_KEY && msg->len == 2u) {
		s->keys++;
		s->last_key = msg->payload[0];
		s->last_act = msg->payload[1];
	} else if (msg->type == RP_TILE) {
		s->tiles++;
		s->last_seq = msg->payload[0];
	} else if (msg->type == RP_FRAME_END) {
		s->frames++;
		s->last_seq = msg->payload[0];
	} else if (msg->type == RP_READY) {
		s->readies++;
	} else if (msg->type == RP_HELLO) {
		s->hellos++;
	}
}

static void feed_chunked(RpStream *st, const uint8_t *p, unsigned n, Sink *sink)
{
	unsigned i = 0;

	while (i < n) {
		unsigned chunk = (n - i) > 7u ? 7u : (n - i);
		CHECK(rp_stream_feed(st, p + i, chunk, on_msg, sink));
		i += chunk;
	}
}

static void test_pack_roundtrip(void)
{
	uint8_t buf[128];
	RpMsg msg;
	unsigned n;
	uint16_t pal[RP_PALETTE_N];
	uint8_t tile[RP_TILE_BYTES];
	unsigned i;

	fill_theme(pal);
	n = rp_hello(buf, sizeof buf, RP_VERSION);
	CHECK(n > 0);
	CHECK(rp_unpack(buf + 2, n - 2, &msg));
	CHECK(msg.type == RP_HELLO && msg.len == 1 && msg.payload[0] == RP_VERSION);

	n = rp_palette(buf, sizeof buf, pal);
	CHECK(rp_unpack(buf + 2, n - 2, &msg));
	CHECK(msg.type == RP_PALETTE && msg.len == 32);
	CHECK(msg.payload[0] == (uint8_t)pal[0] && msg.payload[1] == (uint8_t)(pal[0] >> 8));

	for (i = 0; i < RP_TILE_BYTES; i++)
		tile[i] = (uint8_t)(i * 3u);
	n = rp_tile(buf, sizeof buf, 9, 4, tile);
	CHECK(rp_unpack(buf + 2, n - 2, &msg));
	CHECK(msg.type == RP_TILE && msg.payload[0] == 9 && msg.payload[1] == 4);
	CHECK(memcmp(msg.payload + 2, tile, RP_TILE_BYTES) == 0);

	CHECK(rp_key(buf, sizeof buf, RP_KEY_MENU, RP_ACT_TAP) > 0);
	CHECK(rp_key(buf, sizeof buf, RP_KEY_COUNT, RP_ACT_TAP) == 0);
	CHECK(!rp_key_allowed(RP_KEY_COUNT));
}

static void test_screen_transfer(void)
{
	uint8_t pixels[RP_SCREEN_W * RP_SCREEN_H];
	uint8_t rebuilt[RP_SCREEN_W * RP_SCREEN_H];
	uint8_t frame4[RP_FRAME_BYTES];
	uint8_t tile[RP_TILE_BYTES];
	uint8_t wire[128];
	uint16_t pal[RP_PALETTE_N];
	RpStream st;
	Sink sink;
	unsigned x, y, i, n;

	fill_theme(pal);
	memset(pixels, 0, sizeof pixels);
	memset(rebuilt, 0, sizeof rebuilt);
	memset(&sink, 0, sizeof sink);
	rp_stream_init(&st);

	for (y = 0; y < RP_SCREEN_H; y++)
		for (x = 0; x < RP_SCREEN_W; x++)
			pixels[y * RP_SCREEN_W + x] = (uint8_t)((x / 16u + y / 8u) & 0x0Fu);

	n = rp_palette(wire, sizeof wire, pal);
	feed_chunked(&st, wire, n, &sink);
	n = rp_frame(wire, sizeof wire, 1, 1);
	feed_chunked(&st, wire, n, &sink);

	for (i = 0; i < RP_TILE_COUNT; i++) {
		unsigned tx = (i % RP_TILE_COLS) * RP_TILE_W;
		unsigned ty = (i / RP_TILE_COLS) * RP_TILE_H;
		rp_tile_pack(pixels, RP_SCREEN_W, tx, ty, tile);
		n = rp_tile(wire, sizeof wire, 1, (uint8_t)i, tile);
		feed_chunked(&st, wire, n, &sink);
		rp_tile_unpack(tile, rebuilt, RP_SCREEN_W, tx, ty);
	}
	for (y = 0; y < RP_SCREEN_H; y++) {
		for (x = 0; x < RP_SCREEN_W; x += 2u) {
			uint8_t a = pixels[y * RP_SCREEN_W + x];
			uint8_t b = pixels[y * RP_SCREEN_W + x + 1u];
			frame4[y * (RP_SCREEN_W / 2u) + x / 2u] = (uint8_t)((a << 4) | b);
		}
	}
	n = rp_frame_end(wire, sizeof wire, 1, rp_crc16(frame4, RP_FRAME_BYTES));
	feed_chunked(&st, wire, n, &sink);

	CHECK(sink.tiles == RP_TILE_COUNT);
	CHECK(sink.frames == 1);
	CHECK(memcmp(pixels, rebuilt, sizeof pixels) == 0);
	CHECK(frame4[0] == (uint8_t)((pixels[0] << 4) | pixels[1]));
}

static void test_keys(void)
{
	uint8_t wire[16];
	RpStream st;
	Sink sink;
	unsigned n;
	uint8_t k;

	memset(&sink, 0, sizeof sink);
	rp_stream_init(&st);
	for (k = 0; k < RP_KEY_COUNT; k++) {
		n = rp_key(wire, sizeof wire, k, (k & 1u) ? RP_ACT_LONG : RP_ACT_TAP);
		CHECK(n > 0);
		feed_chunked(&st, wire, n, &sink);
		CHECK(sink.last_key == k);
	}
	CHECK(sink.keys == RP_KEY_COUNT);

	/* PTT1 and PTT2 are hold keys. Codes past the table are refused. */
	CHECK(RP_KEY_COUNT == 21);
	CHECK(rp_key_allowed(RP_KEY_PTT1));
	CHECK(rp_key_allowed(RP_KEY_PTT2));
	n = rp_key(wire, sizeof wire, RP_KEY_PTT1, RP_ACT_PRESS);
	CHECK(n > 0);
	feed_chunked(&st, wire, n, &sink);
	CHECK(sink.last_key == RP_KEY_PTT1 && sink.last_act == RP_ACT_PRESS);
	CHECK(rp_key(wire, sizeof wire, RP_KEY_PTT1, RP_ACT_RELEASE) > 0);
	CHECK(rp_key(wire, sizeof wire, RP_KEY_PTT1, 4) == 0);
	CHECK(!rp_key_allowed(RP_KEY_COUNT));
	CHECK(!rp_key_allowed(0xFF));
}

static void test_reconnect(void)
{
	uint8_t wire[64];
	RpStream radio, flipper;
	Sink radio_sink, flipper_sink;
	unsigned n;

	memset(&radio_sink, 0, sizeof radio_sink);
	memset(&flipper_sink, 0, sizeof flipper_sink);
	rp_stream_init(&radio);
	rp_stream_init(&flipper);

	/* First session. */
	n = rp_hello(wire, sizeof wire, RP_VERSION);
	feed_chunked(&flipper, wire, n, &flipper_sink);
	n = rp_ready(wire, sizeof wire, RP_VERSION);
	feed_chunked(&radio, wire, n, &radio_sink);
	n = rp_key(wire, sizeof wire, RP_KEY_UP, RP_ACT_TAP);
	feed_chunked(&radio, wire, n, &radio_sink);
	CHECK(flipper_sink.hellos == 1);
	CHECK(radio_sink.readies == 1);
	CHECK(radio_sink.keys == 1);

	/* Link drops: both sides reset the stream. A partial leftover must not
	 * poison the next session. */
	wire[0] = 0x20;
	CHECK(rp_stream_feed(&radio, wire, 1, on_msg, &radio_sink));
	CHECK(radio.n == 1);
	rp_stream_init(&radio);
	rp_stream_init(&flipper);
	CHECK(radio.n == 0 && flipper.n == 0);

	/* Second session starts clean and carries a new full frame sequence. */
	n = rp_hello(wire, sizeof wire, RP_VERSION);
	feed_chunked(&flipper, wire, n, &flipper_sink);
	n = rp_ready(wire, sizeof wire, RP_VERSION);
	feed_chunked(&radio, wire, n, &radio_sink);
	n = rp_frame(wire, sizeof wire, 2, 1);
	feed_chunked(&flipper, wire, n, &flipper_sink);
	n = rp_frame_end(wire, sizeof wire, 2, 0);
	feed_chunked(&flipper, wire, n, &flipper_sink);
	n = rp_key(wire, sizeof wire, RP_KEY_DOWN, RP_ACT_LONG);
	feed_chunked(&radio, wire, n, &radio_sink);

	CHECK(flipper_sink.hellos == 2);
	CHECK(radio_sink.readies == 2);
	CHECK(flipper_sink.frames == 1);
	CHECK(flipper_sink.last_seq == 2);
	CHECK(radio_sink.keys == 2);
	CHECK(radio_sink.last_key == RP_KEY_DOWN);
	CHECK(radio_sink.last_act == RP_ACT_LONG);
}

static void fill_swatch(uint8_t *frame4, uint8_t idx)
{
	unsigned i;

	for (i = 0; i < RP_FRAME_BYTES; i++)
		frame4[i] = (uint8_t)((idx << 4) | idx);
}

static void test_grayscale_and_invert(void)
{
	uint16_t pal[RP_PALETTE_N];
	uint8_t frame4[RP_FRAME_BYTES];
	uint8_t bits[RP_VIEW_H * (RP_SCREEN_W / 8u)];
	uint8_t other[RP_VIEW_H * (RP_SCREEN_W / 8u)];
	uint8_t inv[RP_VIEW_H * (RP_SCREEN_W / 8u)];
	unsigned i, j, nbytes = sizeof bits;
	unsigned fills[10];

	fill_theme(pal);

	/* Black stays dark, white stays lit, before invert. */
	CHECK(gray_pixel(pal[0], 3, 5, false) == 0);
	CHECK(gray_pixel(pal[2], 3, 5, false) == 1);
	CHECK(gray_pixel(pal[0], 3, 5, true) == 1);
	CHECK(gray_pixel(pal[2], 3, 5, true) == 0);

	for (i = 0; i < 10u; i++) {
		fill_swatch(frame4, (uint8_t)i);
		gray_render_half(frame4, pal, false, 0, bits);
		fills[i] = 0;
		for (j = 0; j < nbytes; j++) {
			uint8_t v = bits[j];
			while (v) {
				fills[i] += v & 1u;
				v = (uint8_t)(v >> 1);
			}
		}
	}

	CHECK(fills[0] == 0);
	CHECK(fills[2] == RP_SCREEN_W * RP_VIEW_H);
	/* Mid colours produce a mixed dither, not a flat field. */
	CHECK(fills[5] > 0 && fills[5] < RP_SCREEN_W * RP_VIEW_H);
	CHECK(fills[7] > 0 && fills[7] < RP_SCREEN_W * RP_VIEW_H);
	CHECK(fills[8] > 0 && fills[8] < RP_SCREEN_W * RP_VIEW_H);
	CHECK(fills[9] > 0 && fills[9] < RP_SCREEN_W * RP_VIEW_H);

	/* Theme colours that a luminance threshold would collapse stay distinct
	 * once hue shifts the Bayer phase. Compare accent, RX, TX, warn, info. */
	{
		uint8_t rendered[5][sizeof bits];
		uint8_t ids[5] = { 5, 6, 7, 8, 9 };
		for (i = 0; i < 5u; i++) {
			fill_swatch(frame4, ids[i]);
			gray_render_half(frame4, pal, false, 0, rendered[i]);
		}
		for (i = 0; i < 5u; i++) {
			for (j = i + 1u; j < 5u; j++) {
				unsigned diff = gray_diff_bits(rendered[i], rendered[j], nbytes);
				CHECK(diff > 64u);
			}
		}
	}

	fill_swatch(frame4, 7);
	gray_render_half(frame4, pal, false, 0, bits);
	gray_render_half(frame4, pal, true, 0, inv);
	for (i = 0; i < nbytes; i++)
		CHECK(inv[i] == (uint8_t)~bits[i]);
	gray_render_half(frame4, pal, false, 0, other);
	CHECK(memcmp(bits, other, nbytes) == 0);
	/* Invert twice restores the original dither. */
	for (i = 0; i < nbytes; i++)
		inv[i] = (uint8_t)~inv[i];
	CHECK(memcmp(bits, inv, nbytes) == 0);
}

static void test_half_view(void)
{
	uint16_t pal[RP_PALETTE_N];
	uint8_t frame4[RP_FRAME_BYTES];
	uint8_t upper[RP_VIEW_H * (RP_SCREEN_W / 8u)];
	uint8_t lower[RP_VIEW_H * (RP_SCREEN_W / 8u)];
	unsigned y, x;

	fill_theme(pal);
	/* Upper half white, lower half black: a full-resolution crop must keep
	 * every upper pixel lit and every lower pixel dark. */
	for (y = 0; y < RP_SCREEN_H; y++) {
		for (x = 0; x < RP_SCREEN_W; x += 2u) {
			uint8_t idx = y < RP_VIEW_H ? 2u : 0u;
			frame4[y * (RP_SCREEN_W / 2u) + x / 2u] = (uint8_t)((idx << 4) | idx);
		}
	}
	gray_render_half(frame4, pal, false, 0, upper);
	gray_render_half(frame4, pal, false, RP_VIEW_H, lower);
	for (y = 0; y < sizeof upper; y++) {
		CHECK(upper[y] == 0xFF);
		CHECK(lower[y] == 0x00);
	}
	CHECK(gray_diff_bits(upper, lower, sizeof upper) == RP_SCREEN_W * RP_VIEW_H);
}

static void test_corrupt_stream(void)
{
	RpStream st;
	Sink sink;
	uint8_t bad[4] = { 0x00, 0x00, 0x01, 0x02 };

	memset(&sink, 0, sizeof sink);
	rp_stream_init(&st);
	CHECK(!rp_stream_feed(&st, bad, 2, on_msg, &sink));
}

static unsigned count_bits(const uint8_t *bits, unsigned nbytes)
{
	unsigned i, n = 0;

	for (i = 0; i < nbytes; i++) {
		uint8_t v = bits[i];
		while (v) {
			n += v & 1u;
			v = (uint8_t)(v >> 1);
		}
	}
	return n;
}

static void test_display_modes(void)
{
	uint16_t pal[RP_PALETTE_N];
	uint8_t frame4[RP_FRAME_BYTES];
	uint8_t bits[RP_VIEW_H * (RP_SCREEN_W / 8u)];
	uint8_t inv[RP_VIEW_H * (RP_SCREEN_W / 8u)];
	unsigned i, nbytes = sizeof bits;
	unsigned fills[10];
	unsigned mode;

	fill_theme(pal);

	/* Sharp: black stays dark, white and theme labels stay solid. */
	CHECK(gray_pixel_mode(pal[0], 3, 5, false, GRAY_SHARP, 0) == 0);
	CHECK(gray_pixel_mode(pal[2], 3, 5, false, GRAY_SHARP, 0) == 1);
	CHECK(gray_pixel_mode(pal[5], 3, 5, false, GRAY_SHARP, 0) == 1); /* accent */
	CHECK(gray_pixel_mode(pal[7], 3, 5, false, GRAY_SHARP, 0) == 1); /* RX / LINKED */
	CHECK(gray_pixel_mode(pal[1], 3, 5, false, GRAY_SHARP, 0) == 0); /* bar */
	CHECK(gray_pixel_mode(pal[0], 3, 5, true, GRAY_SHARP, 0) == 1);
	CHECK(gray_pixel_mode(pal[2], 3, 5, true, GRAY_SHARP, 0) == 0);

	fill_swatch(frame4, 7);
	gray_render_half_mode(frame4, pal, false, 0, GRAY_SHARP, 0, bits);
	CHECK(count_bits(bits, nbytes) == RP_SCREEN_W * RP_VIEW_H);
	gray_render_half_mode(frame4, pal, true, 0, GRAY_SHARP, 0, inv);
	for (i = 0; i < nbytes; i++)
		CHECK(inv[i] == (uint8_t)~bits[i]);

	/* Dither still produces mixed fills for mid colours. */
	for (i = 0; i < 10u; i++) {
		fill_swatch(frame4, (uint8_t)i);
		gray_render_half_mode(frame4, pal, false, 0, GRAY_DITHER, 0, bits);
		fills[i] = count_bits(bits, nbytes);
	}
	CHECK(fills[0] == 0);
	CHECK(fills[2] == RP_SCREEN_W * RP_VIEW_H);
	CHECK(fills[5] > 0 && fills[5] < RP_SCREEN_W * RP_VIEW_H);

	fill_swatch(frame4, 7);
	gray_render_half_mode(frame4, pal, false, 0, GRAY_DITHER, 0, bits);
	gray_render_half_mode(frame4, pal, true, 0, GRAY_DITHER, 0, inv);
	for (i = 0; i < nbytes; i++)
		CHECK(inv[i] == (uint8_t)~bits[i]);

	/* Temporal: black and white stay steady; a mid colour changes across frames. */
	fill_swatch(frame4, 0);
	gray_render_half_mode(frame4, pal, false, 0, GRAY_TEMPORAL, 0, bits);
	CHECK(count_bits(bits, nbytes) == 0);
	gray_render_half_mode(frame4, pal, false, 0, GRAY_TEMPORAL, 3, inv);
	CHECK(count_bits(inv, nbytes) == 0);

	fill_swatch(frame4, 2);
	gray_render_half_mode(frame4, pal, false, 0, GRAY_TEMPORAL, 0, bits);
	CHECK(count_bits(bits, nbytes) == RP_SCREEN_W * RP_VIEW_H);

	fill_swatch(frame4, 5);
	{
		unsigned on0, on4, differ = 0;
		gray_render_half_mode(frame4, pal, false, 0, GRAY_TEMPORAL, 0, bits);
		on0 = count_bits(bits, nbytes);
		gray_render_half_mode(frame4, pal, false, 0, GRAY_TEMPORAL, 4, inv);
		on4 = count_bits(inv, nbytes);
		differ = gray_diff_bits(bits, inv, nbytes);
		CHECK(on0 != on4);
		CHECK(differ > 0);
		gray_render_half_mode(frame4, pal, true, 0, GRAY_TEMPORAL, 0, inv);
		for (i = 0; i < nbytes; i++)
			CHECK(inv[i] == (uint8_t)~bits[i]);
	}

	/* Invert works in every mode. */
	for (mode = 0; mode < GRAY_MODE_COUNT; mode++) {
		fill_swatch(frame4, 6);
		gray_render_half_mode(frame4, pal, false, 0, (uint8_t)mode, 1, bits);
		gray_render_half_mode(frame4, pal, true, 0, (uint8_t)mode, 1, inv);
		for (i = 0; i < nbytes; i++)
			CHECK(inv[i] == (uint8_t)~bits[i]);
	}
}

static void pack_frame4(const uint8_t *pixels, uint8_t *frame4)
{
	unsigned x, y;

	for (y = 0; y < RP_SCREEN_H; y++) {
		for (x = 0; x < RP_SCREEN_W; x += 2u) {
			uint8_t a = pixels[y * RP_SCREEN_W + x];
			uint8_t b = pixels[y * RP_SCREEN_W + x + 1u];
			frame4[y * (RP_SCREEN_W / 2u) + x / 2u] = (uint8_t)((a << 4) | b);
		}
	}
}

static void test_snapshot_commit(void)
{
	uint8_t pixels[RP_SCREEN_W * RP_SCREEN_H];
	uint8_t next[RP_SCREEN_W * RP_SCREEN_H];
	uint8_t frame4[RP_FRAME_BYTES];
	uint8_t next4[RP_FRAME_BYTES];
	uint8_t tile[RP_TILE_BYTES];
	uint8_t wire[128];
	RpMsg msg;
	RpFb fb;
	unsigned x, y, i, n;
	uint16_t crc, bad;

	memset(pixels, 0, sizeof pixels);
	memset(next, 0, sizeof next);
	rp_fb_init(&fb);

	for (y = 0; y < RP_SCREEN_H; y++)
		for (x = 0; x < RP_SCREEN_W; x++)
			pixels[y * RP_SCREEN_W + x] = (uint8_t)((x / 8u + y / 8u) & 0x0Fu);
	pack_frame4(pixels, frame4);
	crc = rp_crc16(frame4, RP_FRAME_BYTES);

	rp_fb_on_frame(&fb, 1, RP_FRAME_FULL);
	for (i = 0; i < RP_TILE_COUNT; i++) {
		unsigned tx = (i % RP_TILE_COLS) * RP_TILE_W;
		unsigned ty = (i / RP_TILE_COLS) * RP_TILE_H;
		rp_tile_pack(pixels, RP_SCREEN_W, tx, ty, tile);
		CHECK(rp_fb_on_tile(&fb, 1, (uint8_t)i, tile));
	}
	/* The committed picture stays empty until FRAME_END with a matching CRC. */
	CHECK(!fb.have);
	CHECK(fb.committed[0] == 0);
	CHECK(rp_fb_on_end(&fb, 1, crc));
	CHECK(fb.have);
	CHECK(memcmp(fb.committed, frame4, RP_FRAME_BYTES) == 0);

	/* A later snapshot must not leak into the committed frame while tiles arrive. */
	for (y = 0; y < RP_SCREEN_H; y++)
		for (x = 0; x < RP_SCREEN_W; x++)
			next[y * RP_SCREEN_W + x] = (uint8_t)((pixels[y * RP_SCREEN_W + x] + 1u) & 0x0Fu);
	pack_frame4(next, next4);
	rp_fb_on_frame(&fb, 2, 0);
	rp_tile_pack(next, RP_SCREEN_W, 0, 0, tile);
	CHECK(rp_fb_on_tile(&fb, 2, 0, tile));
	CHECK(memcmp(fb.committed, frame4, RP_FRAME_BYTES) == 0);

	/* Drop one tile: CRC fails, committed frame stays, remote would RESYNC. */
	for (i = 1; i < RP_TILE_COUNT; i++) {
		unsigned tx = (i % RP_TILE_COLS) * RP_TILE_W;
		unsigned ty = (i / RP_TILE_COLS) * RP_TILE_H;
		if (i == 7u)
			continue;
		rp_tile_pack(next, RP_SCREEN_W, tx, ty, tile);
		CHECK(rp_fb_on_tile(&fb, 2, (uint8_t)i, tile));
	}
	bad = rp_crc16(next4, RP_FRAME_BYTES);
	CHECK(!rp_fb_on_end(&fb, 2, bad));
	CHECK(memcmp(fb.committed, frame4, RP_FRAME_BYTES) == 0);

	n = rp_view(wire, sizeof wire, 1);
	CHECK(rp_unpack(wire + 2, n - 2, &msg));
	CHECK(msg.type == RP_VIEW && msg.len == 1 && msg.payload[0] == 1);
	n = rp_resync(wire, sizeof wire);
	CHECK(rp_unpack(wire + 2, n - 2, &msg));
	CHECK(msg.type == RP_RESYNC && msg.len == 0);
	n = rp_frame_end(wire, sizeof wire, 9, 0xBEEF);
	CHECK(rp_unpack(wire + 2, n - 2, &msg));
	CHECK(msg.type == RP_FRAME_END && msg.len == 3 && msg.payload[0] == 9);
	CHECK(msg.payload[1] == 0xEF && msg.payload[2] == 0xBE);
	CHECK(RP_VERSION == 2);
}

int main(void)
{
	test_pack_roundtrip();
	test_screen_transfer();
	test_keys();
	test_reconnect();
	test_grayscale_and_invert();
	test_half_view();
	test_corrupt_stream();
	test_display_modes();
	test_snapshot_commit();
	printf("%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
