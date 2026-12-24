#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <bt/bt_service/bt.h>
#include <furi_ble/profile_interface.h>

#ifdef __cplusplus
extern "C" {
#endif

#define REMOTE_BLE_CHAR_MAX_LEN   512
#define REMOTE_BLE_NOTIFY_MAX_LEN 240
#define REMOTE_BLE_ADV_NAME       "UVREM"

typedef void (*RemoteBleRxCallback)(const uint8_t* data, size_t len, void* context);
typedef void (*RemoteBleSubCallback)(bool subscribed, void* context);

typedef struct {
    RemoteBleRxCallback on_rx;
    RemoteBleSubCallback on_subscribe;
    void* context;
} RemoteBleCallbacks;

extern const FuriHalBleProfileTemplate* const remote_ble_profile;

bool remote_ble_send(FuriHalBleProfileBase* profile, const uint8_t* data, size_t len);
bool remote_ble_is_subscribed(FuriHalBleProfileBase* profile);

#ifdef __cplusplus
}
#endif
