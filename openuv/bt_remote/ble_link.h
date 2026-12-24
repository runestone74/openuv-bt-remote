/* BLE central link from the OpenUV radio to a BT Remote peripheral. */
#ifndef FLIPPER_REMOTE_BLE_LINK_H
#define FLIPPER_REMOTE_BLE_LINK_H

#include <stdbool.h>
#include <stdint.h>

#include "remote_proto.h"

enum {
	BLE_OFF = 0,
	BLE_NO_BT,
	BLE_SCAN,
	BLE_CONNECTING,
	BLE_DISCOVER,
	BLE_LINKED,
	BLE_WAIT
};

bool ble_link_start(void);
void ble_link_stop(void);
void ble_link_tick(uint32_t now_ms);
int  ble_link_state(void);
bool ble_link_ready(void);
bool ble_link_send(const uint8_t *msg, unsigned n);
bool ble_link_recv(RpMsg *msg);
unsigned ble_link_payload_max(void);
const char *ble_link_status(void);

#endif
