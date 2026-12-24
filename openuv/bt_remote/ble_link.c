/* OpenUV BLE central: scan for the BT Remote service, connect, discover
 * the data characteristic, subscribe, and carry the length-prefixed protocol.
 * Any peripheral that advertises that service can be the remote.
 *
 * The same controller hooks Bitchat uses are available to an app:
 * BT_LeScanStart, BT_LePoll, ll_hci_create_conn, gBtRaw.evt, gBtRaw.acl,
 * le_hci_send_acl_packet, ll_hci_disconnect.
 */
#include "ble_link.h"

#include "bt/bt.h"

#include <stddef.h>

void *memcpy(void *to, const void *from, size_t n);
void *memset(void *to, int v, size_t n);

/* 128-bit UUIDs, little endian, as they appear on air and in ATT. */
static const uint8_t SVC_UUID[16] = RP_SVC_UUID_LE;
static const uint8_t CHR_UUID[16] = RP_CHR_UUID_LE;

#define RING_N      2048u
#define TXQ_N       1024u
#define L2_MAX      256u
#define RXQ_N       4u
#define CONN_INT    12u   /* 15 ms interval */
#define ATT_MTU_MAX 247u
#define ATT_MTU_MIN 23u
#define TX_WINDOW   6u

enum { K_MORE, K_FIRST, K_UP, K_DOWN };

enum {
	ST_IDLE, ST_MTU, ST_SERVICE, ST_CHAR, ST_CCCD, ST_SUB, ST_READY
};

typedef struct {
	uint8_t  ring[RING_N];
	uint16_t ring_w, ring_r;
	uint8_t  txq[TXQ_N];
	uint16_t tx_n, tx_at, tx_left;
	uint8_t  l2[L2_MAX];
	uint16_t l2_n;
	uint8_t  rxq[RXQ_N][RP_MAX_MESSAGE];
	uint8_t  rxq_len[RXQ_N];
	uint8_t  rxq_w, rxq_r;
	RpStream stream;
	uint16_t handle;
	uint16_t svc_end;
	uint16_t value;
	uint16_t cccd;
	uint8_t  stage;
	uint8_t  up;
	uint8_t  scanning;
	uint8_t  trying;
	uint8_t  sent, done;
	uint8_t  want[7];
	uint16_t mtu;
	uint32_t since;
	uint32_t try_ms;
	uint32_t next_scan;
	int      state;
} LinkRam;

static LinkRam *R;

static bool same(const uint8_t *a, const uint8_t *b, unsigned n)
{
	unsigned i;
	for (i = 0; i < n; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

static void put_ring(uint8_t kind, const uint8_t *handle, const uint8_t *p, unsigned n)
{
	uint16_t w;
	uint8_t h[4];
	unsigned i;

	if (!R)
		return;
	w = R->ring_w;
	if ((uint16_t)(w - R->ring_r) + n + 4u > RING_N)
		return;
	h[0] = (uint8_t)n;
	h[1] = kind;
	h[2] = handle ? handle[0] : 0;
	h[3] = handle ? (uint8_t)(handle[1] & 0x0Fu) : 0;
	for (i = 0; i < 4u + n; i++)
		R->ring[w++ & (RING_N - 1u)] = i < 4u ? h[i] : p[i - 4u];
	R->ring_w = w;
}

static bool acl_cb(const uint8_t *p, uint16_t size)
{
	unsigned n = size < 4u ? 0u : (unsigned)(p[2] | p[3] << 8);

	if (n && n + 4u <= size && n < 252u)
		put_ring((p[1] & 0x30u) != 0x10u ? K_FIRST : K_MORE, p, p + 4, n);
	return true;
}

static bool evt_cb(const uint8_t *p, uint16_t n)
{
	if (p[0] == 0x13) {
		unsigned i;
		for (i = 0; i < p[2] && 7u + 4u * i <= n; i++) {
			const uint8_t *e = p + 3 + 4u * i;
			if (R && R->up && R->handle == (unsigned)(e[0] | (e[1] & 15) << 8))
				R->done = (uint8_t)(R->done + e[2]);
		}
		return true;
	}
	if (p[0] == 0x05 && n >= 6u) {
		put_ring(K_DOWN, p + 3, p, 0);
		return true;
	}
	if (p[0] == 0x3E && n >= 14u && p[2] == 1u) {
		put_ring(p[3] ? K_DOWN : K_UP, p + 4, p + 6, 8);
		return true;
	}
	return false;
}

static uint8_t *tx_frame(uint16_t cid, unsigned n)
{
	uint8_t *f;

	if (!R)
		return 0;
	if (R->tx_n + n + 4u > TXQ_N) {
		unsigned i;
		for (i = R->tx_at; i < R->tx_n; i++)
			R->txq[i - R->tx_at] = R->txq[i];
		R->tx_n = (uint16_t)(R->tx_n - R->tx_at);
		R->tx_at = 0;
	}
	if (R->tx_n + n + 4u > TXQ_N)
		return 0;
	f = R->txq + R->tx_n;
	f[0] = (uint8_t)n;
	f[1] = (uint8_t)(n >> 8);
	f[2] = (uint8_t)cid;
	f[3] = 0;
	R->tx_n = (uint16_t)(R->tx_n + n + 4u);
	return f + 4;
}

static void att_send(const uint8_t *p, unsigned n)
{
	uint8_t *f = tx_frame(4, n);
	if (f)
		memcpy(f, p, n);
}

static void pump_tx(void)
{
	uint8_t b[31];

	if (!R || !R->up)
		return;
	while (R->tx_at < R->tx_n) {
		const uint8_t *f = R->txq + R->tx_at;
		bool first = R->tx_left == 0;
		uint16_t left = first ? (uint16_t)(4u + (f[0] | f[1] << 8)) : R->tx_left;
		uint16_t n = left > 27u ? 27u : left;

		if ((uint8_t)(R->sent - R->done) >= TX_WINDOW)
			break;
		b[0] = (uint8_t)R->handle;
		b[1] = (uint8_t)(R->handle >> 8 | (first ? 0 : 0x10));
		b[2] = (uint8_t)n;
		b[3] = 0;
		{
			uint16_t flen = (uint16_t)(4u + (f[0] | f[1] << 8));
			uint16_t off = (uint16_t)(flen - left);
			memcpy(b + 4, f + off, n);
			(void)le_hci_send_acl_packet(b, (uint16_t)(n + 4u));
			R->sent++;
			left = (uint16_t)(left - n);
			R->tx_left = left;
			if (left == 0)
				R->tx_at = (uint16_t)(R->tx_at + flen);
		}
	}
	if (R->tx_at >= R->tx_n) {
		R->tx_at = R->tx_n = 0;
		R->tx_left = 0;
	}
}

static void ask(uint8_t stage, uint8_t op, uint16_t a, uint16_t b,
                const uint8_t *more, unsigned n)
{
	uint8_t o[23];
	unsigned i;

	R->stage = stage;
	o[0] = op;
	o[1] = (uint8_t)a;
	o[2] = (uint8_t)(a >> 8);
	o[3] = (uint8_t)b;
	o[4] = (uint8_t)(b >> 8);
	for (i = 0; i < n && i + 5u < sizeof o; i++)
		o[5 + i] = more[i];
	att_send(o, (stage == ST_MTU ? 3u : 5u) + n);
}

static void start_discover(void)
{
	uint8_t q[18];

	q[0] = 0x00;
	q[1] = 0x28;
	memcpy(q + 2, SVC_UUID, 16);
	ask(ST_MTU, 0x02, ATT_MTU_MAX, 0, 0, 0);
	(void)q;
	/* MTU response continues discovery. */
}

static void on_att_reply(const uint8_t *p, unsigned n)
{
	uint16_t a = n >= 3u ? (uint16_t)(p[1] | p[2] << 8) : 0;
	uint16_t b = n >= 5u ? (uint16_t)(p[3] | p[4] << 8) : 0;

	if (R->stage == ST_MTU && (p[0] == 3 || p[0] == 1)) {
		uint8_t q[18];
		if (p[0] == 3 && n >= 3u) {
			uint16_t peer = (uint16_t)(p[1] | p[2] << 8);
			if (peer < ATT_MTU_MIN)
				peer = ATT_MTU_MIN;
			R->mtu = peer < ATT_MTU_MAX ? peer : ATT_MTU_MAX;
		}
		q[0] = 0x00;
		q[1] = 0x28;
		memcpy(q + 2, SVC_UUID, 16);
		ask(ST_SERVICE, 0x06, 1, 0xFFFF, q, 18);
	} else if (R->stage == ST_SERVICE && p[0] == 7 && n >= 5u) {
		static const uint8_t CHARS[] = { 0x03, 0x28 };
		R->svc_end = b;
		ask(ST_CHAR, 0x08, a, b, CHARS, 2);
	} else if (R->stage == ST_CHAR && p[0] == 9 && n >= 9u) {
		uint16_t h = 0;
		unsigned i;
		for (i = 2; i + p[1] <= n; i += p[1]) {
			bool is = p[1] == 21;
			int k;
			h = (uint16_t)(p[i] | p[i + 1] << 8);
			for (k = 0; is && k < 16; k++)
				is = p[i + 5 + k] == CHR_UUID[k];
			if (is) {
				R->value = (uint16_t)(p[i + 3] | p[i + 4] << 8);
				ask(ST_CCCD, 0x04, (uint16_t)(R->value + 1u), R->svc_end, p, 0);
				return;
			}
		}
		if (h && h < R->svc_end) {
			static const uint8_t CHARS[] = { 0x03, 0x28 };
			ask(ST_CHAR, 0x08, (uint16_t)(h + 1u), R->svc_end, CHARS, 2);
		} else {
			R->state = BLE_WAIT;
		}
	} else if (R->stage == ST_CCCD && p[0] == 5 && n >= 6u && p[1] == 1) {
		uint16_t h = 0;
		unsigned i;
		for (i = 2; i + 4u <= n; i += 4u) {
			h = (uint16_t)(p[i] | p[i + 1] << 8);
			if (p[i + 2] == 0x02 && p[i + 3] == 0x29) {
				uint8_t on[2] = { 1, 0 };
				R->cccd = h;
				R->stage = ST_SUB;
				{
					uint8_t w[5] = { 0x12, (uint8_t)h, (uint8_t)(h >> 8), 1, 0 };
					att_send(w, 5);
				}
				(void)on;
				return;
			}
		}
		if (h && h < R->svc_end)
			ask(ST_CCCD, 0x04, (uint16_t)(h + 1u), R->svc_end, p, 0);
		else
			R->state = BLE_WAIT;
	} else if (R->stage == ST_SUB && p[0] == 0x13) {
		R->stage = ST_READY;
		R->state = BLE_LINKED;
		rp_stream_init(&R->stream);
	}
}

static void on_notify_bytes(void *user, const RpMsg *msg)
{
	LinkRam *r = (LinkRam *)user;
	uint8_t slot;

	if ((uint8_t)(r->rxq_w - r->rxq_r) >= RXQ_N)
		return;
	slot = r->rxq_w % RXQ_N;
	r->rxq[slot][0] = msg->type;
	memcpy(r->rxq[slot] + 1, msg->payload, msg->len);
	r->rxq_len[slot] = (uint8_t)(1u + msg->len);
	r->rxq_w++;
}

static void on_att(const uint8_t *p, unsigned n)
{
	if (!R || n < 1u)
		return;
	if (p[0] == 0x02 && n >= 3u) {
		uint16_t peer = (uint16_t)(p[1] | p[2] << 8);
		uint8_t rsp[3] = { 3, (uint8_t)ATT_MTU_MAX, 0 };
		if (peer < ATT_MTU_MIN)
			peer = ATT_MTU_MIN;
		R->mtu = peer < ATT_MTU_MAX ? peer : ATT_MTU_MAX;
		att_send(rsp, 3);
		return;
	}
	if (p[0] == 0x1B && n > 3u) {
		uint16_t h = (uint16_t)(p[1] | p[2] << 8);
		if (h == R->value)
			rp_stream_feed(&R->stream, p + 3, n - 3u, on_notify_bytes, R);
		return;
	}
	if (p[0] & 1u)
		on_att_reply(p, n);
}

static void on_l2cap(const uint8_t *p, unsigned n)
{
	uint16_t cid;

	if (n < 4u)
		return;
	cid = (uint16_t)(p[2] | p[3] << 8);
	if (cid == 4)
		on_att(p + 4, n - 4u);
}

static void drop_link(uint32_t now)
{
	if (!R)
		return;
	if (R->up)
		ll_hci_disconnect(R->handle, 0x13);
	R->up = 0;
	R->stage = ST_IDLE;
	R->state = BLE_WAIT;
	R->next_scan = now + 800u;
	R->tx_n = R->tx_at = R->tx_left = 0;
	R->l2_n = 0;
	rp_stream_init(&R->stream);
}

static void drain_ring(uint32_t now)
{
	while (R && R->ring_r != R->ring_w) {
		uint16_t r = R->ring_r;
		unsigned n = R->ring[r & (RING_N - 1u)];
		unsigned kind = R->ring[(r + 1u) & (RING_N - 1u)];
		unsigned handle = R->ring[(r + 2u) & (RING_N - 1u)] |
		                  (unsigned)R->ring[(r + 3u) & (RING_N - 1u)] << 8;
		uint8_t d[8];
		unsigned i;

		r = (uint16_t)(r + 4u);
		if (kind >= K_UP) {
			for (i = 0; i < n && i < 8u; i++)
				d[i] = R->ring[(r + i) & (RING_N - 1u)];
		} else if (R->up && handle == R->handle) {
			if (kind == K_FIRST)
				R->l2_n = 0;
			if ((kind != K_FIRST && !R->l2_n) || R->l2_n + n > L2_MAX)
				R->l2_n = 0;
			else {
				for (i = 0; i < n; i++)
					R->l2[R->l2_n++] = R->ring[(r + i) & (RING_N - 1u)];
			}
		}
		R->ring_r = (uint16_t)(r + n);
		if (kind == K_UP) {
			R->handle = (uint16_t)handle;
			R->up = 1;
			R->trying = 0;
			R->since = now;
			R->state = BLE_DISCOVER;
			R->sent = R->done = 0;
			R->mtu = ATT_MTU_MIN;
			start_discover();
		} else if (kind == K_DOWN) {
			if (R->trying)
				R->trying = 0;
			if (R->up)
				drop_link(now);
			else {
				R->state = BLE_WAIT;
				R->next_scan = now + 800u;
			}
		} else if (R->up && R->l2_n >= 4u) {
			unsigned want = 4u + (unsigned)(R->l2[0] | R->l2[1] << 8);
			if (R->l2_n >= want) {
				R->l2_n = 0;
				on_l2cap(R->l2, want);
			}
		}
	}
}

static bool adv_has_service(const uint8_t *data, uint8_t len)
{
	unsigned i;

	for (i = 0; i + 1u < len && data[i]; i += 1u + data[i]) {
		const uint8_t *e = data + i;
		if (e[0] >= 17 && (e[1] == 6 || e[1] == 7) && same(e + 2, SVC_UUID, 16))
			return true;
	}
	return false;
}

static void scan_tick(uint32_t now)
{
	BT_LeReport_t r;

	if (R->trying) {
		if (now - R->try_ms > 6000u) {
			ll_hci_create_conn_cancel();
			R->trying = 0;
			R->state = BLE_WAIT;
			R->next_scan = now + 1000u;
		}
		return;
	}
	if (now < R->next_scan)
		return;
	if (!R->scanning) {
		if (BT_LeScanStart(true)) {
			R->scanning = 1;
			R->state = BLE_SCAN;
		}
		return;
	}
	while (BT_LePoll(&r)) {
		uint8_t addr_le[6];
		int i;

		if (r.type != BT_ADV_IND && r.type != BT_ADV_SCAN_RSP)
			continue;
		if (!adv_has_service(r.data, r.len))
			continue;
		for (i = 0; i < 6; i++)
			addr_le[i] = r.addr[5 - i];
		BT_LeScanStop();
		R->scanning = 0;
		R->want[0] = r.addr_type;
		memcpy(R->want + 1, addr_le, 6);
		{
			static const uint8_t HOW[6] = { CONN_INT, 0, 0, 0, 0x90, 1 };
			R->trying = 1;
			R->try_ms = now;
			R->state = BLE_CONNECTING;
			(void)ll_hci_create_conn(HOW, R->want);
		}
		return;
	}
}

bool ble_link_start(void)
{
	if (!(BT_Caps() & BT_CAP_LE_SCAN))
		return false;
	R = (LinkRam *)malloc(sizeof(LinkRam));
	if (!R)
		return false;
	memset(R, 0, sizeof *R);
	rp_stream_init(&R->stream);
	gBtRaw.ver = 1;
	gBtRaw.acl = acl_cb;
	gBtRaw.evt = evt_cb;
	gBtRaw.own = R;
	gBtRaw.adv = 0;
	gBtRaw.adv_len = 0;
	if (!BT_Raw(true)) {
		free(R);
		R = 0;
		return false;
	}
	R->state = BLE_SCAN;
	R->next_scan = 0;
	R->mtu = ATT_MTU_MIN;
	return true;
}

void ble_link_stop(void)
{
	if (!R)
		return;
	if (R->scanning)
		BT_LeScanStop();
	if (R->trying)
		ll_hci_create_conn_cancel();
	if (R->up)
		ll_hci_disconnect(R->handle, 0x13);
	gBtRaw.acl = 0;
	gBtRaw.evt = 0;
	gBtRaw.own = 0;
	BT_Raw(false);
	free(R);
	R = 0;
}

void ble_link_tick(uint32_t now_ms)
{
	if (!R)
		return;
	drain_ring(now_ms);
	pump_tx();
	if (R->up && R->stage != ST_READY && now_ms - R->since > 12000u)
		drop_link(now_ms);
	if (!R->up)
		scan_tick(now_ms);
}

int ble_link_state(void)
{
	return R ? R->state : BLE_OFF;
}

bool ble_link_ready(void)
{
	return R && R->up && R->stage == ST_READY;
}

unsigned ble_link_payload_max(void)
{
	uint16_t mtu = (R && R->mtu >= ATT_MTU_MIN) ? R->mtu : ATT_MTU_MIN;
	return (unsigned)(mtu - 3u);
}

bool ble_link_send(const uint8_t *msg, unsigned n)
{
	unsigned off = 0;
	unsigned need = 0;
	unsigned chunk;

	if (!ble_link_ready() || !msg || !n)
		return false;
	chunk = ble_link_payload_max();
	if (chunk < 20u)
		chunk = 20u;
	for (off = 0; off < n; off += chunk) {
		unsigned k = n - off > chunk ? chunk : n - off;
		need += 4u + 3u + k;
	}
	if (R->tx_n - R->tx_at + need > TXQ_N)
		return false;
	for (off = 0; off < n; off += chunk) {
		unsigned k = n - off > chunk ? chunk : n - off;
		uint8_t *f = tx_frame(4, 3u + k);
		if (!f)
			return false;
		f[0] = 0x52; /* Write Command */
		f[1] = (uint8_t)R->value;
		f[2] = (uint8_t)(R->value >> 8);
		memcpy(f + 3, msg + off, k);
	}
	pump_tx();
	return true;
}

bool ble_link_recv(RpMsg *msg)
{
	uint8_t slot;

	if (!R || R->rxq_r == R->rxq_w)
		return false;
	slot = R->rxq_r % RXQ_N;
	if (!rp_unpack(R->rxq[slot], R->rxq_len[slot], msg)) {
		R->rxq_r++;
		return false;
	}
	R->rxq_r++;
	return true;
}

const char *ble_link_status(void)
{
	if (!R)
		return "BT OFF";
	switch (R->state) {
	case BLE_NO_BT: return "NO BLE";
	case BLE_SCAN: return "SCANNING";
	case BLE_CONNECTING: return "CONNECT";
	case BLE_DISCOVER: return "DISCOVER";
	case BLE_LINKED: return "LINKED";
	case BLE_WAIT: return "WAITING";
	default: return "BT OFF";
	}
}
