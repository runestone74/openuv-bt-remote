#include "remote_proto.h"

static void memmove_local(uint8_t *to, const uint8_t *from, unsigned n);
static void memcpy_local(uint8_t *to, const uint8_t *from, unsigned n);
static void memset_local(uint8_t *p, uint8_t v, unsigned n);

static void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static uint16_t get16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (uint16_t)p[1] << 8);
}

void rp_stream_init(RpStream *s)
{
	s->n = 0;
}

bool rp_stream_feed(RpStream *s, const uint8_t *data, unsigned n,
                    RpMsgFn on_msg, void *user)
{
	unsigned i;

	for (i = 0; i < n; i++) {
		if (s->n >= RP_STREAM_MAX)
			return false;
		s->buf[s->n++] = data[i];
		while (s->n >= 2u) {
			uint16_t len = get16(s->buf);
			RpMsg msg;

			if (len == 0u || len > RP_MAX_MESSAGE)
				return false;
			if (s->n < (uint16_t)(2u + len))
				break;
			if (!rp_unpack(s->buf + 2, len, &msg))
				return false;
			if (on_msg)
				on_msg(user, &msg);
			s->n = (uint16_t)(s->n - (2u + len));
			if (s->n)
				memmove_local(s->buf, s->buf + 2u + len, s->n);
		}
	}
	return true;
}

/* OpenUV app headers declare memcpy and memset, not memmove. */
static void memmove_local(uint8_t *to, const uint8_t *from, unsigned n)
{
	unsigned i;

	if (to == from || n == 0u)
		return;
	if (to < from) {
		for (i = 0; i < n; i++)
			to[i] = from[i];
	} else {
		for (i = n; i > 0u; i--)
			to[i - 1u] = from[i - 1u];
	}
}

static void memcpy_local(uint8_t *to, const uint8_t *from, unsigned n)
{
	unsigned i;

	for (i = 0; i < n; i++)
		to[i] = from[i];
}

static void memset_local(uint8_t *p, uint8_t v, unsigned n)
{
	unsigned i;

	for (i = 0; i < n; i++)
		p[i] = v;
}

unsigned rp_pack(uint8_t *out, unsigned max, uint8_t type,
                 const uint8_t *payload, unsigned len)
{
	unsigned total = 3u + len;

	if (len > RP_MAX_PAYLOAD || max < total)
		return 0;
	put16(out, (uint16_t)(1u + len));
	out[2] = type;
	if (len && payload) {
		unsigned i;
		for (i = 0; i < len; i++)
			out[3 + i] = payload[i];
	}
	return total;
}

bool rp_unpack(const uint8_t *in, unsigned n, RpMsg *msg)
{
	unsigned i;

	if (!in || !msg || n < 1u || n > RP_MAX_MESSAGE)
		return false;
	msg->type = in[0];
	msg->len = (uint8_t)(n - 1u);
	for (i = 0; i < msg->len; i++)
		msg->payload[i] = in[1 + i];
	return true;
}

unsigned rp_hello(uint8_t *out, unsigned max, uint8_t version)
{
	return rp_pack(out, max, RP_HELLO, &version, 1);
}

unsigned rp_ready(uint8_t *out, unsigned max, uint8_t version)
{
	return rp_pack(out, max, RP_READY, &version, 1);
}

unsigned rp_palette(uint8_t *out, unsigned max, const uint16_t pal[RP_PALETTE_N])
{
	uint8_t body[RP_PALETTE_N * 2u];
	unsigned i;

	for (i = 0; i < RP_PALETTE_N; i++)
		put16(body + i * 2u, pal[i]);
	return rp_pack(out, max, RP_PALETTE, body, sizeof body);
}

unsigned rp_frame(uint8_t *out, unsigned max, uint8_t seq, uint8_t flags)
{
	uint8_t body[2] = { seq, flags };
	return rp_pack(out, max, RP_FRAME, body, 2);
}

unsigned rp_tile(uint8_t *out, unsigned max, uint8_t seq, uint8_t index,
                 const uint8_t data[RP_TILE_BYTES])
{
	uint8_t body[2u + RP_TILE_BYTES];
	unsigned i;

	if (index >= RP_TILE_COUNT)
		return 0;
	body[0] = seq;
	body[1] = index;
	for (i = 0; i < RP_TILE_BYTES; i++)
		body[2 + i] = data[i];
	return rp_pack(out, max, RP_TILE, body, sizeof body);
}

unsigned rp_frame_end(uint8_t *out, unsigned max, uint8_t seq, uint16_t crc)
{
	uint8_t body[3];

	body[0] = seq;
	put16(body + 1, crc);
	return rp_pack(out, max, RP_FRAME_END, body, 3);
}

unsigned rp_key(uint8_t *out, unsigned max, uint8_t key, uint8_t action)
{
	uint8_t body[2];

	if (!rp_key_allowed(key) || action > RP_ACT_RELEASE)
		return 0;
	body[0] = key;
	body[1] = action;
	return rp_pack(out, max, RP_KEY, body, 2);
}

unsigned rp_view(uint8_t *out, unsigned max, uint8_t half)
{
	uint8_t body = half ? 1u : 0u;
	return rp_pack(out, max, RP_VIEW, &body, 1);
}

unsigned rp_resync(uint8_t *out, unsigned max)
{
	return rp_pack(out, max, RP_RESYNC, 0, 0);
}

unsigned rp_ping(uint8_t *out, unsigned max)
{
	return rp_pack(out, max, RP_PING, 0, 0);
}

unsigned rp_pong(uint8_t *out, unsigned max)
{
	return rp_pack(out, max, RP_PONG, 0, 0);
}

unsigned rp_bye(uint8_t *out, unsigned max)
{
	return rp_pack(out, max, RP_BYE, 0, 0);
}

bool rp_key_allowed(uint8_t key)
{
	return key < RP_KEY_COUNT;
}

uint16_t rp_crc16(const uint8_t *p, unsigned n)
{
	uint16_t c = 0xFFFFu;
	unsigned i, b;

	if (!p)
		return c;
	for (i = 0; i < n; i++) {
		c ^= (uint16_t)p[i] << 8;
		for (b = 0; b < 8u; b++)
			c = (c & 0x8000u) ? (uint16_t)((c << 1) ^ 0x1021u) : (uint16_t)(c << 1);
	}
	return c;
}

void rp_tile_pack(const uint8_t *pixels, unsigned stride,
                  unsigned x, unsigned y, uint8_t out[RP_TILE_BYTES])
{
	unsigned row, col, o = 0;

	for (row = 0; row < RP_TILE_H; row++) {
		for (col = 0; col < RP_TILE_W; col += 2u) {
			uint8_t a = pixels[(y + row) * stride + (x + col)] & 0x0Fu;
			uint8_t b = pixels[(y + row) * stride + (x + col + 1u)] & 0x0Fu;
			out[o++] = (uint8_t)((a << 4) | b);
		}
	}
}

void rp_tile_unpack(const uint8_t in[RP_TILE_BYTES], uint8_t *pixels,
                    unsigned stride, unsigned x, unsigned y)
{
	unsigned row, col, o = 0;

	for (row = 0; row < RP_TILE_H; row++) {
		for (col = 0; col < RP_TILE_W; col += 2u) {
			uint8_t v = in[o++];
			pixels[(y + row) * stride + (x + col)] = (uint8_t)(v >> 4);
			pixels[(y + row) * stride + (x + col + 1u)] = (uint8_t)(v & 0x0Fu);
		}
	}
}

void rp_tile_unpack4(const uint8_t in[RP_TILE_BYTES], uint8_t *frame4,
                     unsigned index)
{
	unsigned x, y, row, col, o = 0;

	if (!in || !frame4 || index >= RP_TILE_COUNT)
		return;
	x = (index % RP_TILE_COLS) * RP_TILE_W;
	y = (index / RP_TILE_COLS) * RP_TILE_H;
	for (row = 0; row < RP_TILE_H; row++) {
		for (col = 0; col < RP_TILE_W; col += 2u) {
			uint8_t v = in[o++];
			frame4[(y + row) * (RP_SCREEN_W / 2u) + (x + col) / 2u] = v;
		}
	}
}

void rp_fb_init(RpFb *fb)
{
	if (!fb)
		return;
	memset_local(fb->committed, 0, RP_FRAME_BYTES);
	memset_local(fb->pending, 0, RP_FRAME_BYTES);
	fb->seq = 0;
	fb->assembling = 0;
	fb->have = 0;
}

void rp_fb_on_frame(RpFb *fb, uint8_t seq, uint8_t flags)
{
	if (!fb)
		return;
	fb->seq = seq;
	fb->assembling = 1;
	if (flags & RP_FRAME_FULL)
		memset_local(fb->pending, 0, RP_FRAME_BYTES);
	else
		memcpy_local(fb->pending, fb->committed, RP_FRAME_BYTES);
}

bool rp_fb_on_tile(RpFb *fb, uint8_t seq, uint8_t index,
                   const uint8_t data[RP_TILE_BYTES])
{
	if (!fb || !fb->assembling || seq != fb->seq || index >= RP_TILE_COUNT)
		return false;
	rp_tile_unpack4(data, fb->pending, index);
	return true;
}

bool rp_fb_on_end(RpFb *fb, uint8_t seq, uint16_t crc)
{
	if (!fb || !fb->assembling || seq != fb->seq) {
		if (fb)
			fb->assembling = 0;
		return false;
	}
	fb->assembling = 0;
	if (rp_crc16(fb->pending, RP_FRAME_BYTES) != crc)
		return false;
	memcpy_local(fb->committed, fb->pending, RP_FRAME_BYTES);
	fb->have = 1;
	return true;
}
