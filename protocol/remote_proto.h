/* BT Remote link protocol.
 *
 * The radio app is the BLE central. A Bluetooth remote is the peripheral and
 * advertises the BT Remote service. The protocol names radio keys and screen
 * tiles only, so a later remote (for example a Garmin) can use the same link.
 * This repository ships the OpenUV Remote app for Flipper Zero.
 *
 * After the GATT link is up, both sides exchange length-prefixed messages:
 *
 *   u16le length, then `length` bytes: u8 type, payload
 *
 * Screen frames are the radio's full 128 x 128 pixels, 4 bits per pixel, two
 * pixels per byte (left pixel in the high nibble). The palette is 16 RGB565
 * colours, little endian. A 128 x 64 remote shows one half at a time, at full
 * resolution, in landscape.
 *
 * A frame is a snapshot: the radio copies its framebuffer, sends FRAME, the
 * changed tiles, then FRAME_END with a CRC-16 of that snapshot. The remote
 * writes tiles into a pending buffer and commits only when the CRC matches,
 * so a dropped Write Command or a mid-transfer redraw cannot tear the picture.
 * The remote reports which half it is showing (VIEW) so the radio can send
 * that half first. RESYNC asks for a full frame after a CRC miss.
 *
 * PTT1 and PTT2 are hold keys: PRESS starts transmit, RELEASE ends it.
 * A remote should repeat PRESS while the key stays held.
 */
#ifndef REMOTE_PROTO_H
#define REMOTE_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RP_VERSION        2u
#define RP_SCREEN_W       128u
#define RP_SCREEN_H       128u
#define RP_VIEW_H         64u
#define RP_PALETTE_N      16u
#define RP_TILE_W         16u
#define RP_TILE_H         8u
#define RP_TILE_COLS      (RP_SCREEN_W / RP_TILE_W)
#define RP_TILE_ROWS      (RP_SCREEN_H / RP_TILE_H)
#define RP_TILE_COUNT     (RP_TILE_COLS * RP_TILE_ROWS)
#define RP_TILE_BYTES     ((RP_TILE_W * RP_TILE_H) / 2u)
#define RP_FRAME_BYTES    ((RP_SCREEN_W * RP_SCREEN_H) / 2u)
#define RP_HALF_TILES     (RP_TILE_COUNT / 2u)
#define RP_MAX_PAYLOAD    96u
#define RP_MAX_MESSAGE    (1u + RP_MAX_PAYLOAD)
#define RP_STREAM_MAX     256u

#define RP_FRAME_FULL     1u

enum {
	RP_HELLO     = 0x01, /* radio -> remote: version */
	RP_READY     = 0x02, /* remote -> radio: version */
	RP_PALETTE   = 0x10, /* radio -> remote: 16 RGB565 colours */
	RP_FRAME     = 0x11, /* radio -> remote: seq, flags (1 = full) */
	RP_TILE      = 0x12, /* radio -> remote: seq, index, 64 bytes */
	RP_FRAME_END = 0x13, /* radio -> remote: seq, crc16 of the snapshot */
	RP_KEY       = 0x20, /* remote -> radio: key, action */
	RP_VIEW      = 0x21, /* remote -> radio: half, 0 upper, 1 lower */
	RP_RESYNC    = 0x22, /* remote -> radio: send a full frame */
	RP_PING      = 0x30,
	RP_PONG      = 0x31,
	RP_BYE       = 0x40
};

enum {
	RP_KEY_0 = 0,
	RP_KEY_1,
	RP_KEY_2,
	RP_KEY_3,
	RP_KEY_4,
	RP_KEY_5,
	RP_KEY_6,
	RP_KEY_7,
	RP_KEY_8,
	RP_KEY_9,
	RP_KEY_STAR,
	RP_KEY_HASH,
	RP_KEY_MENU,
	RP_KEY_UP,
	RP_KEY_DOWN,
	RP_KEY_EXIT,
	RP_KEY_VM,
	RP_KEY_AB,
	RP_KEY_LAMP,
	RP_KEY_PTT1,
	RP_KEY_PTT2,
	RP_KEY_COUNT
};

enum {
	RP_ACT_TAP     = 0,
	RP_ACT_LONG    = 1,
	RP_ACT_PRESS   = 2,
	RP_ACT_RELEASE = 3
};

/* Service a7c4e210-5b8d-4f31-9c6a-2d1e8f0b4a71, characteristic ...4a72.
 * Bytes are little endian, as they appear on air. */
#define RP_SVC_UUID_LE { \
	0x71, 0x4A, 0x0B, 0x8F, 0x1E, 0x2D, 0x6A, 0x9C, \
	0x31, 0x4F, 0x8D, 0x5B, 0x10, 0xE2, 0xC4, 0xA7 }
#define RP_CHR_UUID_LE { \
	0x71, 0x4A, 0x0B, 0x8F, 0x1E, 0x2D, 0x6A, 0x9C, \
	0x31, 0x4F, 0x8D, 0x5B, 0x11, 0xE2, 0xC4, 0xA7 }

typedef struct {
	uint8_t  type;
	uint8_t  len;                 /* payload length */
	uint8_t  payload[RP_MAX_PAYLOAD];
} RpMsg;

typedef struct {
	uint8_t  buf[RP_STREAM_MAX];
	uint16_t n;
} RpStream;

/* Double-buffered 4-bit frame. Tiles land in pending; FRAME_END commits only
 * when seq matches and the CRC of pending equals the radio snapshot CRC. */
typedef struct {
	uint8_t  committed[RP_FRAME_BYTES];
	uint8_t  pending[RP_FRAME_BYTES];
	uint8_t  seq;
	uint8_t  assembling;
	uint8_t  have;
} RpFb;

typedef void (*RpMsgFn)(void *user, const RpMsg *msg);

void     rp_stream_init(RpStream *s);
/* Feed raw link bytes. Calls on_msg for each complete message. Returns false
 * if the stream is corrupt; the caller should drop the link. */
bool     rp_stream_feed(RpStream *s, const uint8_t *data, unsigned n,
                        RpMsgFn on_msg, void *user);

unsigned rp_pack(uint8_t *out, unsigned max, uint8_t type,
                 const uint8_t *payload, unsigned len);
bool     rp_unpack(const uint8_t *in, unsigned n, RpMsg *msg);

unsigned rp_hello(uint8_t *out, unsigned max, uint8_t version);
unsigned rp_ready(uint8_t *out, unsigned max, uint8_t version);
unsigned rp_palette(uint8_t *out, unsigned max, const uint16_t pal[RP_PALETTE_N]);
unsigned rp_frame(uint8_t *out, unsigned max, uint8_t seq, uint8_t flags);
unsigned rp_tile(uint8_t *out, unsigned max, uint8_t seq, uint8_t index,
                 const uint8_t data[RP_TILE_BYTES]);
unsigned rp_frame_end(uint8_t *out, unsigned max, uint8_t seq, uint16_t crc);
unsigned rp_key(uint8_t *out, unsigned max, uint8_t key, uint8_t action);
unsigned rp_view(uint8_t *out, unsigned max, uint8_t half);
unsigned rp_resync(uint8_t *out, unsigned max);
unsigned rp_ping(uint8_t *out, unsigned max);
unsigned rp_pong(uint8_t *out, unsigned max);
unsigned rp_bye(uint8_t *out, unsigned max);

bool     rp_key_allowed(uint8_t key);
uint16_t rp_crc16(const uint8_t *p, unsigned n);
void     rp_tile_pack(const uint8_t *pixels, unsigned stride,
                      unsigned x, unsigned y, uint8_t out[RP_TILE_BYTES]);
void     rp_tile_unpack(const uint8_t in[RP_TILE_BYTES], uint8_t *pixels,
                        unsigned stride, unsigned x, unsigned y);
void     rp_tile_unpack4(const uint8_t in[RP_TILE_BYTES], uint8_t *frame4,
                         unsigned index);

void     rp_fb_init(RpFb *fb);
void     rp_fb_on_frame(RpFb *fb, uint8_t seq, uint8_t flags);
bool     rp_fb_on_tile(RpFb *fb, uint8_t seq, uint8_t index,
                       const uint8_t data[RP_TILE_BYTES]);
/* True when the pending snapshot is committed. False on seq or CRC mismatch. */
bool     rp_fb_on_end(RpFb *fb, uint8_t seq, uint16_t crc);

#endif
