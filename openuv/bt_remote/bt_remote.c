/* BT Remote: OpenUV app that finds a Bluetooth remote advertising the BT
 * Remote service, mirrors this app's colour screen, and applies the remote's
 * key messages as radio keys.
 *
 * The firmware LCD cannot be read back, and APP_MonKey is not exported to
 * apps. This app therefore draws a radio-control screen of its own, keeps a
 * 128 x 128 colour framebuffer, and operates the radio through the public
 * app API. Remote PTT1 and PTT2 hold the transmitter while the key stays
 * down. The public API keys the selected side; it cannot swap to the other
 * VFO the way the physical PTT-B contact does.
 */
#include "app/userapp.h"

#define APP_VERSION "1.1"
#define APP_BT 1
#define APP_SYSTEM "1.0.25"
#define APP_NEEDS "BT_Raw"

#include "app/menu.h"
#include "app/scratch.h"
#include "bt/bt.h"
#include "ble_link.h"
#include "remote_proto.h"

void *memcpy(void *to, const void *from, size_t n);
void *memset(void *to, int v, size_t n);

#define FB_STRIDE (RP_SCREEN_W / 2u)
#define PTT_HOLD_MS 700u
#define PTT_MAX_MS  60000u

static uint8_t *s_fb;
static uint8_t *s_snap;
static uint16_t s_crc[RP_TILE_COUNT];
static uint16_t s_snap_crc[RP_TILE_COUNT];
static uint16_t s_pal[RP_PALETTE_N];
static uint8_t  s_seq;
static uint8_t  s_tile;
static uint8_t  s_sending;
static uint8_t  s_need_full;
static uint8_t  s_was_ready;
static uint8_t  s_digits[7];
static uint8_t  s_ndig;
static uint8_t  s_dirty;
static uint8_t  s_blit_row;
static uint8_t  s_remote_tx;
static uint8_t  s_view;
static uint8_t  s_order[RP_TILE_COUNT];
static uint16_t s_frame_crc;
static uint32_t s_ping_ms;
static uint32_t s_ptt_ms;
static uint32_t s_tx_ms;
static uint32_t s_draw_ms;
static uint32_t s_full_ms;
static char     s_status[22];

static const uint16_t PAL[RP_PALETTE_N] = {
	THEME_DEFAULT_BG, THEME_DEFAULT_BAR, THEME_DEFAULT_TEXT, THEME_DEFAULT_DIM,
	THEME_DEFAULT_FAINT, THEME_DEFAULT_ACCENT, THEME_DEFAULT_INFO, THEME_DEFAULT_RX,
	THEME_DEFAULT_TX, THEME_DEFAULT_WARN, 0, 0, 0, 0, 0, 0
};

/* 5x7 capitals, digits and a few signs. Bit 4 is the left pixel. */
static const uint8_t FONT[][7] = {
	{ 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E },
	{ 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E },
	{ 0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F },
	{ 0x0E, 0x11, 0x01, 0x06, 0x01, 0x11, 0x0E },
	{ 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 },
	{ 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E },
	{ 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E },
	{ 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 },
	{ 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E },
	{ 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C },
	{ 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 },
	{ 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E },
	{ 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E },
	{ 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E },
	{ 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F },
	{ 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 },
	{ 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0E },
	{ 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 },
	{ 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E },
	{ 0x01, 0x01, 0x01, 0x01, 0x11, 0x11, 0x0E },
	{ 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 },
	{ 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F },
	{ 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 },
	{ 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 },
	{ 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },
	{ 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 },
	{ 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D },
	{ 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 },
	{ 0x0E, 0x11, 0x10, 0x0E, 0x01, 0x11, 0x0E },
	{ 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 },
	{ 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },
	{ 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 },
	{ 0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11 },
	{ 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 },
	{ 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 },
	{ 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F },
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
	{ 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 },
	{ 0x00, 0x04, 0x00, 0x00, 0x04, 0x00, 0x00 },
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C },
	{ 0x01, 0x02, 0x04, 0x04, 0x08, 0x10, 0x10 },
	{ 0x0A, 0x1F, 0x0A, 0x0A, 0x1F, 0x0A, 0x00 },
	{ 0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00 },
};

static int glyph_index(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'A' && c <= 'Z')
		return 10 + (c - 'A');
	if (c >= 'a' && c <= 'z')
		return 10 + (c - 'a');
	if (c == ' ')
		return 36;
	if (c == '-')
		return 37;
	if (c == ':')
		return 38;
	if (c == '.')
		return 39;
	if (c == '/')
		return 40;
	if (c == '*')
		return 41;
	if (c == '+')
		return 42;
	return 36;
}

static void set_status(const char *s)
{
	unsigned i = 0;
	while (s[i] && i + 1u < sizeof s_status) {
		s_status[i] = s[i];
		i++;
	}
	s_status[i] = 0;
}

static void fb_pixel(unsigned x, unsigned y, uint8_t idx)
{
	uint8_t *p;
	if (!s_fb || x >= RP_SCREEN_W || y >= RP_SCREEN_H)
		return;
	p = s_fb + y * FB_STRIDE + (x / 2u);
	if (x & 1u)
		*p = (uint8_t)((*p & 0xF0u) | (idx & 0x0Fu));
	else
		*p = (uint8_t)((*p & 0x0Fu) | ((idx & 0x0Fu) << 4));
}

static void fb_fill(unsigned x, unsigned y, unsigned w, unsigned h, uint8_t idx)
{
	unsigned yy, xx;
	for (yy = 0; yy < h; yy++)
		for (xx = 0; xx < w; xx++)
			fb_pixel(x + xx, y + yy, idx);
}

static void fb_char(unsigned x, unsigned y, char c, uint8_t idx, unsigned scale)
{
	const uint8_t *g = FONT[glyph_index(c)];
	unsigned row, col, sy, sx;

	for (row = 0; row < 7u; row++)
		for (col = 0; col < 5u; col++)
			if (g[row] & (uint8_t)(0x10u >> col))
				for (sy = 0; sy < scale; sy++)
					for (sx = 0; sx < scale; sx++)
						fb_pixel(x + col * scale + sx, y + row * scale + sy, idx);
}

static void fb_text(unsigned x, unsigned y, const char *s, uint8_t idx, unsigned scale)
{
	while (*s) {
		fb_char(x, y, *s++, idx, scale);
		x += 6u * scale;
	}
}

static uint8_t fb_index_in(const uint8_t *fb, unsigned x, unsigned y)
{
	uint8_t packed = fb[y * FB_STRIDE + x / 2u];
	return (x & 1u) ? (uint8_t)(packed & 0x0Fu) : (uint8_t)(packed >> 4);
}

static uint8_t fb_index(unsigned x, unsigned y)
{
	return fb_index_in(s_fb, x, y);
}

static void tile_bytes_in(const uint8_t *fb, unsigned index, uint8_t tile[RP_TILE_BYTES])
{
	unsigned x0 = (index % RP_TILE_COLS) * RP_TILE_W;
	unsigned y0 = (index / RP_TILE_COLS) * RP_TILE_H;
	unsigned y, x, o = 0;

	for (y = 0; y < RP_TILE_H; y++)
		for (x = 0; x < RP_TILE_W; x += 2u)
			tile[o++] = (uint8_t)((fb_index_in(fb, x0 + x, y0 + y) << 4) |
			                      fb_index_in(fb, x0 + x + 1u, y0 + y));
}

static uint16_t tile_crc_in(const uint8_t *fb, unsigned index)
{
	uint8_t tile[RP_TILE_BYTES];
	unsigned i;
	uint16_t c = 0xFFFFu;

	tile_bytes_in(fb, index, tile);
	for (i = 0; i < RP_TILE_BYTES; i++) {
		c ^= tile[i];
		c = (uint16_t)((c << 5) | (c >> 11));
	}
	return c;
}

static unsigned text_len(const char *s)
{
	unsigned n = 0;
	while (s && s[n])
		n++;
	return n;
}

static unsigned fit_scale(const char *s, unsigned want)
{
	unsigned n = text_len(s);
	unsigned scale = want;

	if (!n)
		return 1;
	while (scale > 1u && n * 6u * scale > RP_SCREEN_W)
		scale--;
	return scale;
}

static void fb_text_center(unsigned y, const char *s, uint8_t idx, unsigned scale)
{
	unsigned w = text_len(s) * 6u * scale;
	unsigned x = w < RP_SCREEN_W ? (RP_SCREEN_W - w) / 2u : 0;
	fb_text(x, y, s, idx, scale);
}

static void put_u(char *b, unsigned v, unsigned digits)
{
	unsigned i;
	for (i = digits; i > 0u; i--) {
		b[i - 1u] = (char)('0' + (v % 10u));
		v /= 10u;
	}
	b[digits] = 0;
}

static void draw_ui(void)
{
	char line[22];
	const Vfo_t *v = APP_Vfo();
	uint32_t freq = v ? v->freq : 0;
	unsigned mhz = freq / 100000u;
	unsigned khz = (freq / 100u) % 1000u;
	int ch = APP_Channel();
	const char *name = APP_ChannelName();
	RadioState_t st = RADIO_State();
	uint16_t rssi = RADIO_Rssi();
	unsigned bars = rssi > 80u ? (rssi - 80u) / 12u : 0;
	const MenuFeature_t *menu = (const MenuFeature_t *)SYS_Feature(SYS_FEATURE_MENU, MENU_FEATURE_REV);
	int scanning = menu ? menu->scanning() : 0;

	if (bars > 8u)
		bars = 8u;

	fb_fill(0, 0, 128, 128, 0);
	fb_fill(0, 0, 128, 12, 1);
	fb_text(2, 2, "BT REMOTE", 2, 1);
	fb_text(68, 2, ble_link_status(), ble_link_ready() ? 7 : 9, 1);

	line[0] = APP_Side();
	line[1] = ' ';
	if (APP_ChannelMode()) {
		line[2] = 'M';
		line[3] = 'R';
	} else {
		line[2] = 'V';
		line[3] = 'F';
	}
	line[4] = 'O';
	line[5] = 0;
	fb_text(4, 18, line, 5, 1);

	put_u(line, mhz, 3);
	line[3] = '.';
	put_u(line + 4, khz, 3);

	if (s_ndig) {
		unsigned i;
		fb_text(8, 30, line, 2, 2);
		for (i = 0; i < s_ndig; i++)
			line[i] = (char)('0' + s_digits[i]);
		line[s_ndig] = 0;
		fb_text(8, 48, line, 9, 1);
	} else if (APP_ChannelMode() && ch >= 0) {
		char sub[22];
		unsigned scale;

		/* Memory mode: the channel name is the large primary text. */
		if (name && name[0]) {
			scale = fit_scale(name, 2);
			fb_text_center(scale == 2u ? 26 : 28, name, 2, scale);
		} else {
			char chline[8];
			chline[0] = 'C';
			chline[1] = 'H';
			chline[2] = ' ';
			put_u(chline + 3, (unsigned)(ch + 1), 3);
			scale = fit_scale(chline, 2);
			fb_text_center(26, chline, 2, scale);
		}
		sub[0] = 'C';
		sub[1] = 'H';
		sub[2] = ' ';
		put_u(sub + 3, (unsigned)(ch + 1), 3);
		sub[6] = ' ';
		sub[7] = ' ';
		sub[8] = line[0];
		sub[9] = line[1];
		sub[10] = line[2];
		sub[11] = line[3];
		sub[12] = line[4];
		sub[13] = line[5];
		sub[14] = line[6];
		sub[15] = 0;
		fb_text_center(48, sub, 6, 1);
	} else {
		fb_text(8, 30, line, 2, 2);
		if (ch >= 0) {
			fb_text(4, 48, "CH", 3, 1);
			put_u(line, (unsigned)(ch + 1), 3);
			fb_text(20, 48, line, 6, 1);
			if (name && name[0])
				fb_text(44, 48, name, 6, 1);
		} else {
			fb_text(4, 48, "VFO", 3, 1);
		}
	}

	fb_fill(0, 63, 128, 1, 4);

	fb_text(4, 70, st == RADIO_TX ? "TX" : (st == RADIO_RX_OPEN ? "RX" : "SQ"),
	        st == RADIO_TX ? 8 : (st == RADIO_RX_OPEN ? 7 : 3), 2);
	fb_text(40, 74, scanning == 1 ? "SCAN" : (scanning == 2 ? "HOLD" : "IDLE"), 6, 1);

	fb_text(4, 92, "RSSI", 3, 1);
	fb_fill(32, 92, 80, 8, 4);
	if (bars)
		fb_fill(32, 92, bars * 10u, 8, 7);

	fb_text(4, 106, "BAT", 3, 1);
	put_u(line, BATTERY_Percent(), 3);
	fb_text(28, 106, line, 2, 1);
	fb_text(52, 106, "%", 2, 1);

	fb_text(4, 118, s_status[0] ? s_status : "HOLD PTT TO TALK", 3, 1);
	s_dirty = 1;
	s_blit_row = 0;
}

static void blit_some(void)
{
	unsigned row, col;

	if (!s_fb || s_blit_row >= RP_SCREEN_H)
		return;
	for (row = 0; row < 16u && s_blit_row < RP_SCREEN_H; row++, s_blit_row++) {
		ST7735S_SetWindow(0, s_blit_row, 128, 1);
		for (col = 0; col < RP_SCREEN_W; col++)
			ST7735S_PushPixel(s_pal[fb_index(col, s_blit_row)]);
		ST7735S_End();
	}
}

static void end_remote_tx(void)
{
	if (!s_remote_tx)
		return;
	RADIO_EndTx();
	s_remote_tx = 0;
}

static void start_remote_tx(uint8_t which)
{
	const char *why;

	s_ptt_ms = gAppsUptimeMs;
	if (s_remote_tx)
		return;
	APP_OwnSide();
	why = RADIO_TxRefusal();
	if (why) {
		set_status(why);
		draw_ui();
		return;
	}
	if (!RADIO_StartTx()) {
		why = RADIO_TxRefusal();
		set_status(why ? why : "TX REFUSED");
		draw_ui();
		return;
	}
	s_remote_tx = which;
	s_tx_ms = gAppsUptimeMs;
	set_status(which == RP_KEY_PTT2 ? "TX PTT2" : "TX PTT1");
	draw_ui();
}

static KEY_Code_t unmap_key(uint8_t k)
{
	static const KEY_Code_t T[] = {
		KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9,
		KEY_STAR, KEY_HASH, KEY_MENU, KEY_UP, KEY_DOWN, KEY_EXIT, KEY_VM, KEY_AB, KEY_LAMP
	};
	return k < RP_KEY_PTT1 ? T[k] : KEY_INVALID;
}

static void tune_digits(void)
{
	uint32_t f = 0;
	unsigned i;

	if (s_ndig < 3u) {
		s_ndig = 0;
		return;
	}
	for (i = 0; i < s_ndig; i++)
		f = f * 10u + s_digits[i];
	while (s_ndig < 6u) {
		f *= 10u;
		s_ndig++;
	}
	APP_SetChannelMode(false);
	if (!APP_TuneFreq(f * 100u))
		set_status("BAD FREQ");
	else
		s_status[0] = 0;
	s_ndig = 0;
}

static AppsResult_t handle_key(KEY_Code_t k, bool remote)
{
	const MenuFeature_t *menu = (const MenuFeature_t *)SYS_Feature(SYS_FEATURE_MENU, MENU_FEATURE_REV);
	KEY_Code_t base = KEY_BASE(k);
	int d = KEY_Digit(base);
	bool lng = KEY_IS_LONG(k);

	if (base == KEY_EXIT && !s_ndig)
		return remote ? APPS_STAY : APPS_EXIT;
	if (base == KEY_EXIT) {
		s_ndig = 0;
		draw_ui();
		return APPS_STAY;
	}
	if (d >= 0) {
		if (s_ndig < 6u)
			s_digits[s_ndig++] = (uint8_t)d;
		draw_ui();
		return APPS_STAY;
	}
	if (base == KEY_MENU) {
		if (s_ndig)
			tune_digits();
		else if (menu)
			menu->scan(menu->scanning() ? 0 : 1);
		draw_ui();
		return APPS_STAY;
	}
	if (base == KEY_UP) {
		APP_Step(1);
		draw_ui();
		return APPS_STAY;
	}
	if (base == KEY_DOWN) {
		APP_Step(-1);
		draw_ui();
		return APPS_STAY;
	}
	if (base == KEY_VM) {
		APP_SetChannelMode(!APP_ChannelMode());
		draw_ui();
		return APPS_STAY;
	}
	if (base == KEY_HASH && menu) {
		menu->scan(lng ? 0 : 1);
		draw_ui();
		return APPS_STAY;
	}
	if (base == KEY_STAR && gVfo.freq) {
		gVfo.narrow = !gVfo.narrow;
		RADIO_Apply();
		draw_ui();
		return APPS_STAY;
	}
	draw_ui();
	return APPS_STAY;
}

static void send_hello(void)
{
	uint8_t msg[8];
	ble_link_send(msg, rp_hello(msg, sizeof msg, RP_VERSION));
}

static void send_palette(void)
{
	uint8_t msg[40];
	ble_link_send(msg, rp_palette(msg, sizeof msg, s_pal));
}

static void build_tile_order(void)
{
	unsigned i, n = 0;
	unsigned first = s_view ? RP_HALF_TILES : 0;
	unsigned second = s_view ? 0 : RP_HALF_TILES;

	for (i = 0; i < RP_HALF_TILES; i++)
		s_order[n++] = (uint8_t)(first + i);
	for (i = 0; i < RP_HALF_TILES; i++)
		s_order[n++] = (uint8_t)(second + i);
}

static void pump_screen(void)
{
	uint8_t msg[80];
	unsigned n;
	unsigned i;

	if (!ble_link_ready() || !s_fb || !s_snap)
		return;

	if (!s_sending) {
		uint8_t any;
		if (gAppsUptimeMs >= s_full_ms)
			s_need_full = 1;
		any = s_need_full;
		memcpy(s_snap, s_fb, RP_FRAME_BYTES);
		for (i = 0; i < RP_TILE_COUNT; i++) {
			s_snap_crc[i] = tile_crc_in(s_snap, i);
			if (!any && s_snap_crc[i] != s_crc[i])
				any = 1;
		}
		if (!any)
			return;
		s_frame_crc = rp_crc16(s_snap, RP_FRAME_BYTES);
		s_seq++;
		n = rp_frame(msg, sizeof msg, s_seq, s_need_full ? RP_FRAME_FULL : 0);
		if (!n || !ble_link_send(msg, n))
			return;
		s_sending = 1;
		s_tile = 0;
		build_tile_order();
	}

	/* Queue as many snapshot tiles as the BLE TX buffer will take this tick. */
	while (s_tile < RP_TILE_COUNT) {
		unsigned index = s_order[s_tile];
		uint8_t tile[RP_TILE_BYTES];

		if (!s_need_full && s_snap_crc[index] == s_crc[index]) {
			s_tile++;
			continue;
		}
		tile_bytes_in(s_snap, index, tile);
		n = rp_tile(msg, sizeof msg, s_seq, (uint8_t)index, tile);
		if (!n || !ble_link_send(msg, n))
			return;
		s_tile++;
	}
	n = rp_frame_end(msg, sizeof msg, s_seq, s_frame_crc);
	if (!ble_link_send(msg, n))
		return;
	for (i = 0; i < RP_TILE_COUNT; i++)
		s_crc[i] = s_snap_crc[i];
	s_sending = 0;
	s_need_full = 0;
	s_full_ms = gAppsUptimeMs + 2000u;
}

static void on_remote(const RpMsg *msg)
{
	if (msg->type == RP_READY) {
		s_need_full = 1;
		s_sending = 0;
		send_palette();
		draw_ui();
	} else if (msg->type == RP_KEY && msg->len == 2u && rp_key_allowed(msg->payload[0])) {
		uint8_t key = msg->payload[0];
		uint8_t act = msg->payload[1];
		if (key == RP_KEY_PTT1 || key == RP_KEY_PTT2) {
			if (act == RP_ACT_PRESS)
				start_remote_tx(key);
			else if (act == RP_ACT_RELEASE)
				end_remote_tx();
			draw_ui();
		} else if (act == RP_ACT_TAP || act == RP_ACT_LONG) {
			KEY_Code_t k = unmap_key(key);
			if (act == RP_ACT_LONG)
				k = KEY_LONG(k);
			handle_key(k, true);
		}
	} else if (msg->type == RP_VIEW && msg->len == 1u) {
		s_view = msg->payload[0] ? 1u : 0u;
	} else if (msg->type == RP_RESYNC) {
		s_need_full = 1;
		s_sending = 0;
	} else if (msg->type == RP_PING) {
		uint8_t out[8];
		ble_link_send(out, rp_pong(out, sizeof out));
	} else if (msg->type == RP_BYE) {
		end_remote_tx();
		s_need_full = 1;
	}
}

static void enter(void)
{
	uint32_t len = 0;

	s_fb = SCRATCH_Get(&len);
	if (!s_fb || len < RP_FRAME_BYTES) {
		s_fb = 0;
		s_snap = 0;
		return;
	}
	s_snap = (len >= RP_FRAME_BYTES * 2u) ? (s_fb + RP_FRAME_BYTES) : s_fb;
	memset(s_fb, 0, RP_FRAME_BYTES);
	if (s_snap != s_fb)
		memset(s_snap, 0, RP_FRAME_BYTES);
	memset(s_crc, 0, sizeof s_crc);
	memset(s_snap_crc, 0, sizeof s_snap_crc);
	memcpy(s_pal, PAL, sizeof s_pal);
	s_seq = 0;
	s_sending = 0;
	s_need_full = 1;
	s_ndig = 0;
	s_status[0] = 0;
	s_was_ready = 0;
	s_remote_tx = 0;
	s_view = 0;
	s_ping_ms = gAppsUptimeMs + 2000u;
	s_draw_ms = gAppsUptimeMs + 250u;
	s_full_ms = gAppsUptimeMs + 2000u;
	if (!ble_link_start())
		set_status("NO BLE SCAN");
	draw_ui();
}

static void leave(void)
{
	uint8_t msg[8];
	end_remote_tx();
	if (ble_link_ready())
		ble_link_send(msg, rp_bye(msg, sizeof msg));
	ble_link_stop();
	s_fb = 0;
	s_snap = 0;
}

static AppsResult_t key(KEY_Code_t k)
{
	return handle_key(k, false);
}

static AppsResult_t tick(bool full)
{
	RpMsg msg;
	bool ready;

	ble_link_tick(gAppsUptimeMs);
	ready = ble_link_ready();
	if (ready && !s_was_ready) {
		send_hello();
		s_need_full = 1;
		draw_ui();
	}
	if (!ready && s_was_ready) {
		end_remote_tx();
		s_need_full = 1;
		draw_ui();
	}
	s_was_ready = ready;
	while (ble_link_recv(&msg))
		on_remote(&msg);
	if (s_remote_tx && (gAppsUptimeMs - s_ptt_ms > PTT_HOLD_MS ||
	                    gAppsUptimeMs - s_tx_ms > PTT_MAX_MS)) {
		end_remote_tx();
		set_status("TX ENDED");
		draw_ui();
	}
	if (full || gAppsUptimeMs >= s_draw_ms) {
		draw_ui();
		s_draw_ms = gAppsUptimeMs + 250u;
	}
	if (s_dirty)
		blit_some();
	if (s_blit_row >= RP_SCREEN_H)
		s_dirty = 0;
	pump_screen();
	if (ready && gAppsUptimeMs >= s_ping_ms) {
		uint8_t out[8];
		ble_link_send(out, rp_ping(out, sizeof out));
		s_ping_ms = gAppsUptimeMs + 2000u;
	}
	return APPS_STAY;
}

USER_APP_FULL("BT REMOTE", enter, key, tick, leave, false, true,
	 "MENU  SCAN OR TUNE\n"
	 "UP/DN STEP\n"
	 "0-9   FREQUENCY\n"
	 "V/M   VFO OR MEM\n"
	 "*     WIDE/NARROW\n"
	 "EXIT  LEAVE\n"
	 "PTT   LOCAL TALK",
	 0);
