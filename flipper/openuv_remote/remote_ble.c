/* Stock Flipper Zero 1.5.1 GATT peripheral for the BT Remote service.
 * The radio is the central: it writes screen messages here, and this side
 * notifies key messages back. */
#include "remote_ble.h"
#include "remote_proto.h"

#include <furi.h>
#include <furi_hal_version.h>
#include <furi_ble/event_dispatcher.h>
#include <furi_ble/gatt.h>
#include <ble/core/ble_defs.h>
#include <ble/core/ble_std.h>
#include <gap.h>
#include <ble/core/auto/ble_types.h>

#include <stdlib.h>
#include <string.h>

#define TAG "OpenUvRemoteBle"

#define HCI_DISCONNECTION_COMPLETE_EVT_CODE    0x05U
#define ACI_GATT_ATTRIBUTE_MODIFIED_VSEVT_CODE 0x0C01U
#define ACI_ATT_EXCHANGE_MTU_RESP_VSEVT_CODE   0x0C03U
#define ADV_IND_MAX_LEN                        31U

typedef struct __attribute__((packed)) {
    uint8_t type;
    uint8_t data[];
} HciUartPckt;

typedef struct __attribute__((packed)) {
    uint8_t evt;
    uint8_t plen;
    uint8_t data[];
} HciEventPckt;

typedef struct __attribute__((packed)) {
    uint16_t ecode;
    uint8_t data[];
} EvtBlecoreAci;

typedef struct {
    const uint8_t* data;
    uint16_t len;
} CharUpdateCtx;

typedef struct {
    FuriHalBleProfileBase base;
    uint16_t svc_handle;
    BleGattCharacteristicInstance char_inst;
    GapSvcEventHandler* event_handler;
    RemoteBleCallbacks cbs;
    bool subscribed;
    uint16_t att_mtu;
} RemoteBleProfile;

_Static_assert(offsetof(RemoteBleProfile, base) == 0, "base must be at offset 0");

static const uint8_t k_svc_uuid_le[16] = RP_SVC_UUID_LE;

static bool char_data_cb(const void* context, const uint8_t** data, uint16_t* data_len) {
    if(!data) {
        *data_len = REMOTE_BLE_CHAR_MAX_LEN;
        return false;
    }
    const CharUpdateCtx* ctx = (const CharUpdateCtx*)context;
    if(ctx) {
        *data = ctx->data;
        *data_len = ctx->len;
    } else {
        *data = NULL;
        *data_len = 0;
    }
    return false;
}

static const BleGattCharacteristicParams k_char_params = {
    .name = "BT Remote",
    .descriptor_params = NULL,
    .data_prop_type = FlipperGattCharacteristicDataCallback,
    .data.callback =
        {
            .fn = char_data_cb,
            .context = NULL,
        },
    .uuid.Char_UUID_128 = RP_CHR_UUID_LE,
    .uuid_type = UUID_TYPE_128,
    .char_properties =
        CHAR_PROP_READ | CHAR_PROP_WRITE | CHAR_PROP_WRITE_WITHOUT_RESP | CHAR_PROP_NOTIFY,
    .security_permissions = ATTR_PERMISSION_NONE,
    .gatt_evt_mask = GATT_NOTIFY_ATTRIBUTE_WRITE,
    .is_variable = CHAR_VALUE_LEN_VARIABLE,
};

static BleEventAckStatus remote_ble_event_handler(void* event, void* context) {
    RemoteBleProfile* prof = (RemoteBleProfile*)context;
    BleEventAckStatus ret = BleEventNotAck;
    const HciUartPckt* uart_pckt = (const HciUartPckt*)event;
    const HciEventPckt* evt_pckt = (const HciEventPckt*)uart_pckt->data;

    if(evt_pckt->evt == HCI_DISCONNECTION_COMPLETE_EVT_CODE) {
        bool was_sub = prof->subscribed;
        prof->subscribed = false;
        prof->att_mtu = 23;
        if(was_sub && prof->cbs.on_subscribe) {
            prof->cbs.on_subscribe(false, prof->cbs.context);
        }
        return BleEventNotAck;
    }

    if(evt_pckt->evt == HCI_VENDOR_SPECIFIC_DEBUG_EVT_CODE) {
        const EvtBlecoreAci* aci = (const EvtBlecoreAci*)evt_pckt->data;

        if(aci->ecode == ACI_GATT_ATTRIBUTE_MODIFIED_VSEVT_CODE) {
            const aci_gatt_attribute_modified_event_rp0* attr =
                (const aci_gatt_attribute_modified_event_rp0*)aci->data;

            if(attr->Attr_Handle == prof->char_inst.handle + 2) {
                bool sub = (attr->Attr_Data_Length >= 1) && ((attr->Attr_Data[0] & 0x01U) != 0);
                prof->subscribed = sub;
                if(prof->cbs.on_subscribe) {
                    prof->cbs.on_subscribe(sub, prof->cbs.context);
                }
                ret = BleEventAckFlowEnable;
            } else if(attr->Attr_Handle == prof->char_inst.handle + 1) {
                if(attr->Attr_Data_Length > 0 && prof->cbs.on_rx) {
                    prof->cbs.on_rx(attr->Attr_Data, attr->Attr_Data_Length, prof->cbs.context);
                }
                ret = BleEventAckFlowEnable;
            }
        } else if(aci->ecode == ACI_ATT_EXCHANGE_MTU_RESP_VSEVT_CODE) {
            const aci_att_exchange_mtu_resp_event_rp0* mtu_ev =
                (const aci_att_exchange_mtu_resp_event_rp0*)aci->data;
            if(mtu_ev->Server_RX_MTU >= 23) {
                prof->att_mtu = mtu_ev->Server_RX_MTU;
            }
            ret = BleEventNotAck;
        }
    }

    return ret;
}

static FuriHalBleProfileBase* remote_ble_start(FuriHalBleProfileParams profile_params) {
    RemoteBleProfile* prof = calloc(1, sizeof(RemoteBleProfile));
    prof->base.config = remote_ble_profile;
    prof->att_mtu = 23;
    prof->subscribed = false;

    if(profile_params) {
        prof->cbs = *(const RemoteBleCallbacks*)profile_params;
    }

    Service_UUID_t svc_uuid;
    memcpy(svc_uuid.Service_UUID_128, k_svc_uuid_le, sizeof(k_svc_uuid_le));

    if(!ble_gatt_service_add(UUID_TYPE_128, &svc_uuid, PRIMARY_SERVICE, 5, &prof->svc_handle)) {
        FURI_LOG_E(TAG, "Failed to add BT Remote GATT service");
        free(prof);
        return NULL;
    }

    ble_gatt_characteristic_init(prof->svc_handle, &k_char_params, &prof->char_inst);
    prof->event_handler = ble_event_dispatcher_register_svc_handler(remote_ble_event_handler, prof);
    return &prof->base;
}

static void remote_ble_stop(FuriHalBleProfileBase* profile) {
    furi_check(profile);
    furi_check(profile->config == remote_ble_profile);

    RemoteBleProfile* prof = (RemoteBleProfile*)profile;
    if(prof->event_handler) {
        ble_event_dispatcher_unregister_svc_handler(prof->event_handler);
        prof->event_handler = NULL;
    }
    ble_gatt_characteristic_delete(prof->svc_handle, &prof->char_inst);
    ble_gatt_service_delete(prof->svc_handle);
    free(prof);
}

static void remote_ble_get_gap_config(GapConfig* config, FuriHalBleProfileParams profile_params) {
    UNUSED(profile_params);
    furi_check(config);
    memset(config, 0, sizeof(GapConfig));

    config->adv_service.UUID_Type = UUID_TYPE_128;
    memcpy(config->adv_service.Service_UUID_128, k_svc_uuid_le, sizeof(k_svc_uuid_le));

    /* Flags + TX power + 128-bit UUID leave room for a short local name. */
    _Static_assert(
        (3U + 3U + 18U + 2U + (sizeof(REMOTE_BLE_ADV_NAME) - 1U)) <= ADV_IND_MAX_LEN,
        "ADV_IND exceeds 31 bytes");
    config->adv_name[0] = AD_TYPE_COMPLETE_LOCAL_NAME;
    memcpy(config->adv_name + 1, REMOTE_BLE_ADV_NAME, sizeof(REMOTE_BLE_ADV_NAME));

    config->appearance_char = 0x0000;
    config->bonding_mode = false;
    config->pairing_method = GapPairingNone;

    memcpy(config->mac_address, furi_hal_version_get_ble_mac(), sizeof(config->mac_address));
    config->mac_address[2] += 3;

    config->conn_param.conn_int_min = 0x06;
    config->conn_param.conn_int_max = 0x24;
    config->conn_param.slave_latency = 0;
    config->conn_param.supervisor_timeout = 0;
}

static const FuriHalBleProfileTemplate k_remote_ble_template = {
    .start = remote_ble_start,
    .stop = remote_ble_stop,
    .get_gap_config = remote_ble_get_gap_config,
};

const FuriHalBleProfileTemplate* const remote_ble_profile = &k_remote_ble_template;

static bool notify_raw(RemoteBleProfile* prof, const uint8_t* data, size_t len) {
    if(!prof || !data || len == 0 || len > REMOTE_BLE_NOTIFY_MAX_LEN) return false;
    CharUpdateCtx ctx = {
        .data = data,
        .len = (uint16_t)len,
    };
    /* Stock 1.5.1 returns false on success. */
    bool err = ble_gatt_characteristic_update(prof->svc_handle, &prof->char_inst, &ctx);
    return !err;
}

bool remote_ble_send(FuriHalBleProfileBase* profile, const uint8_t* data, size_t len) {
    if(!profile || profile->config != remote_ble_profile || !data || len == 0) {
        return false;
    }
    RemoteBleProfile* prof = (RemoteBleProfile*)profile;
    if(!prof->subscribed) return false;

    size_t max_chunk = (prof->att_mtu > 3) ? (size_t)(prof->att_mtu - 3) : 20;
    if(max_chunk > REMOTE_BLE_NOTIFY_MAX_LEN) max_chunk = REMOTE_BLE_NOTIFY_MAX_LEN;

    for(size_t off = 0; off < len; off += max_chunk) {
        size_t clen = len - off;
        if(!prof->subscribed) return false;
        if(clen > max_chunk) clen = max_chunk;
        if(!notify_raw(prof, data + off, clen)) return false;
        if(off + clen < len) furi_delay_ms(8);
    }
    return true;
}

bool remote_ble_is_subscribed(FuriHalBleProfileBase* profile) {
    if(!profile || profile->config != remote_ble_profile) return false;
    return ((RemoteBleProfile*)profile)->subscribed;
}
