/* OpenUV Remote: Flipper Zero app for official stock firmware.
 * Advertises the BT Remote service, shows one half of the radio's 128x128
 * colour screen as simulated grayscale, and sends programmable button actions.
 */
#include <furi.h>
#include <furi_hal.h>
#include <bt/bt_service/bt.h>
#include <gui/gui.h>
#include <gui/view.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <storage/storage.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gray.h"
#include "remote_ble.h"
#include "remote_proto.h"

#define MAP_PATH APP_DATA_PATH("buttons.cfg")

typedef enum {
    ViewMirror = 0,
    ViewMenu,
    ViewButtons,
    ViewActions,
} AppView;

typedef enum {
    ActNone = 0,
    ActKey0,
    ActKey1,
    ActKey2,
    ActKey3,
    ActKey4,
    ActKey5,
    ActKey6,
    ActKey7,
    ActKey8,
    ActKey9,
    ActStar,
    ActHash,
    ActMenu,
    ActUp,
    ActDown,
    ActExit,
    ActVm,
    ActAb,
    ActLamp,
    ActPtt1,
    ActPtt2,
    ActUpper,
    ActLower,
    ActInvert,
    ActSettings,
    ActQuit,
    ActCount
} MapAction;

typedef enum {
    BtnUp = 0,
    BtnDown,
    BtnLeft,
    BtnRight,
    BtnOk,
    BtnBack,
    BtnCount
} MapButton;

typedef struct {
    uint8_t frame[RP_FRAME_BYTES];
    uint16_t pal[RP_PALETTE_N];
    uint8_t bits[RP_VIEW_H * (RP_SCREEN_W / 8u)];
    uint8_t half; /* 0 upper, 1 lower */
    uint8_t display;
    bool invert;
    bool linked;
    bool have_frame;
    bool dirty;
    unsigned frame_no;
    char status[24];
} MirrorModel;

typedef struct {
    Gui* gui;
    Bt* bt;
    Storage* storage;
    ViewDispatcher* dispatcher;
    View* mirror;
    Submenu* menu;
    Submenu* buttons;
    Submenu* actions;
    FuriMutex* mutex;
    FuriHalBleProfileBase* profile;
    RpStream stream;
    MapAction map[BtnCount];
    MapButton editing;
    InputKey ptt_key;
    MapAction ptt_action;
    bool ptt_held;
    uint32_t ptt_sent_ms;
    bool invert;
    uint8_t display;
    unsigned frame_no;
    RpFb fb;
    bool running;
} App;

static const char* const k_btn_name[BtnCount] = {
    "Up", "Down", "Left", "Right", "OK", "Back"};

static const char* const k_act_id[ActCount] = {
    "none", "0", "1", "2", "3", "4", "5", "6", "7", "8", "9",
    "star", "hash", "menu", "up", "down", "exit", "vm", "ab", "lamp",
    "ptt1", "ptt2", "upper", "lower", "invert", "settings", "quit"};

static const char* const k_display_id[GRAY_MODE_COUNT] = {"sharp", "dither", "temporal"};
static const char* const k_display_label[GRAY_MODE_COUNT] = {"Sharp", "Dither", "Temporal"};

static const char* const k_act_label[ActCount] = {
    "None", "Radio 0", "Radio 1", "Radio 2", "Radio 3", "Radio 4",
    "Radio 5", "Radio 6", "Radio 7", "Radio 8", "Radio 9",
    "Radio *", "Radio #", "Radio MENU", "Radio UP", "Radio DOWN",
    "Radio EXIT", "Radio V/M", "Radio A/B", "Radio LAMP",
    "Radio PTT1", "Radio PTT2", "Upper half", "Lower half",
    "Invert screen", "Button settings", "Exit app"};

static void map_defaults(App* app) {
    app->map[BtnOk] = ActPtt1;
    app->map[BtnUp] = ActUp;
    app->map[BtnDown] = ActDown;
    app->map[BtnLeft] = ActUpper;
    app->map[BtnRight] = ActLower;
    app->map[BtnBack] = ActExit;
    app->invert = false;
    app->display = GRAY_SHARP;
}

static MapAction action_from_id(const char* id) {
    for(MapAction a = 0; a < ActCount; a++) {
        if(strcmp(k_act_id[a], id) == 0) return a;
    }
    return ActNone;
}

static void map_load(App* app) {
    File* file;
    char buf[256];
    size_t n;
    size_t i = 0;
    static const char* const ids[BtnCount] = {"up", "down", "left", "right", "ok", "back"};

    map_defaults(app);
    file = storage_file_alloc(app->storage);
    if(!storage_file_open(file, MAP_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        storage_file_close(file);
        storage_file_free(file);
        return;
    }
    n = storage_file_read(file, buf, sizeof(buf) - 1u);
    buf[n] = 0;
    storage_file_close(file);
    storage_file_free(file);

    while(i < n) {
        char* line = buf + i;
        char* eq;
        while(i < n && buf[i] != '\n') i++;
        if(i < n) buf[i++] = 0;
        eq = strchr(line, '=');
        if(!eq) continue;
        *eq = 0;
        if(strcmp(line, "invert") == 0) {
            app->invert = eq[1] == '1';
            continue;
        }
        if(strcmp(line, "display") == 0) {
            app->display = GRAY_SHARP;
            for(uint8_t m = 0; m < GRAY_MODE_COUNT; m++) {
                if(strcmp(eq + 1, k_display_id[m]) == 0) app->display = m;
            }
            continue;
        }
        for(MapButton b = 0; b < BtnCount; b++) {
            if(strcmp(line, ids[b]) == 0) app->map[b] = action_from_id(eq + 1);
        }
    }
}

static void map_save(App* app) {
    File* file;
    char line[48];
    static const char* const ids[BtnCount] = {"up", "down", "left", "right", "ok", "back"};

    storage_simply_mkdir(app->storage, STORAGE_APP_DATA_PATH_PREFIX);
    file = storage_file_alloc(app->storage);
    if(!storage_file_open(file, MAP_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        storage_file_close(file);
        storage_file_free(file);
        return;
    }
    for(MapButton b = 0; b < BtnCount; b++) {
        int n = snprintf(line, sizeof(line), "%s=%s\n", ids[b], k_act_id[app->map[b]]);
        storage_file_write(file, line, (size_t)n);
    }
    {
        int n = snprintf(line, sizeof(line), "invert=%d\n", app->invert ? 1 : 0);
        storage_file_write(file, line, (size_t)n);
    }
    {
        uint8_t mode = app->display < GRAY_MODE_COUNT ? app->display : GRAY_SHARP;
        int n = snprintf(line, sizeof(line), "display=%s\n", k_display_id[mode]);
        storage_file_write(file, line, (size_t)n);
    }
    storage_file_close(file);
    storage_file_free(file);
}

static MapButton button_of(InputKey key) {
    switch(key) {
    case InputKeyUp: return BtnUp;
    case InputKeyDown: return BtnDown;
    case InputKeyLeft: return BtnLeft;
    case InputKeyRight: return BtnRight;
    case InputKeyOk: return BtnOk;
    default: return BtnBack;
    }
}

static bool action_is_ptt(MapAction a) {
    return a == ActPtt1 || a == ActPtt2;
}

static uint8_t action_key(MapAction a) {
    if(a >= ActKey0 && a <= ActLamp) return (uint8_t)(a - ActKey0);
    if(a == ActPtt1) return RP_KEY_PTT1;
    if(a == ActPtt2) return RP_KEY_PTT2;
    return 0xFF;
}

static void send_msg(App* app, const uint8_t* msg, unsigned n) {
    if(app->profile && n) remote_ble_send(app->profile, msg, n);
}

static void send_key(App* app, uint8_t key, uint8_t act) {
    uint8_t msg[8];
    unsigned n = rp_key(msg, sizeof msg, key, act);
    send_msg(app, msg, n);
}

static void set_status(App* app, const char* text) {
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    with_view_model(
        app->mirror,
        MirrorModel * model,
        {
            snprintf(model->status, sizeof(model->status), "%s", text);
            model->dirty = true;
        },
        true);
    furi_mutex_release(app->mutex);
}

static void render_half(App* app) {
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    with_view_model(
        app->mirror,
        MirrorModel * model,
        {
            if(model->have_frame) {
                gray_render_half_mode(
                    model->frame,
                    model->pal,
                    model->invert,
                    model->half ? RP_VIEW_H : 0,
                    model->display,
                    model->frame_no,
                    model->bits);
            }
            model->dirty = false;
        },
        true);
    furi_mutex_release(app->mutex);
}

static void send_view(App* app, uint8_t half) {
    uint8_t msg[8];
    send_msg(app, msg, rp_view(msg, sizeof msg, half));
}

static void apply_local(App* app, MapAction act) {
    if(act == ActUpper || act == ActLower) {
        uint8_t half = (act == ActLower) ? 1 : 0;
        with_view_model(
            app->mirror,
            MirrorModel * model,
            { model->half = half; model->dirty = true; },
            true);
        send_view(app, half);
        render_half(app);
    } else if(act == ActInvert) {
        app->invert = !app->invert;
        with_view_model(
            app->mirror, MirrorModel * model, { model->invert = app->invert; model->dirty = true; }, true);
        map_save(app);
        render_half(app);
    } else if(act == ActSettings) {
        view_dispatcher_switch_to_view(app->dispatcher, ViewMenu);
    } else if(act == ActQuit) {
        app->running = false;
        view_dispatcher_stop(app->dispatcher);
    }
}

static void on_radio_msg(void* user, const RpMsg* msg) {
    App* app = user;
    uint8_t out[8];

    if(msg->type == RP_HELLO) {
        uint8_t half = 0;
        send_msg(app, out, rp_ready(out, sizeof out, RP_VERSION));
        with_view_model(app->mirror, MirrorModel * model, { half = model->half; }, false);
        send_view(app, half);
        set_status(app, "Linked");
    } else if(msg->type == RP_PALETTE && msg->len == 32) {
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        with_view_model(
            app->mirror,
            MirrorModel * model,
            {
                for(unsigned i = 0; i < RP_PALETTE_N; i++) {
                    model->pal[i] = (uint16_t)(msg->payload[i * 2u] | (msg->payload[i * 2u + 1u] << 8));
                }
                model->dirty = true;
            },
            false);
        furi_mutex_release(app->mutex);
    } else if(msg->type == RP_FRAME && msg->len == 2u) {
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        rp_fb_on_frame(&app->fb, msg->payload[0], msg->payload[1]);
        furi_mutex_release(app->mutex);
    } else if(msg->type == RP_TILE && msg->len == 2u + RP_TILE_BYTES) {
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        rp_fb_on_tile(&app->fb, msg->payload[0], msg->payload[1], msg->payload + 2);
        furi_mutex_release(app->mutex);
    } else if(msg->type == RP_FRAME_END && msg->len == 3u) {
        uint16_t crc = (uint16_t)(msg->payload[1] | (msg->payload[2] << 8));
        bool ok;
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        ok = rp_fb_on_end(&app->fb, msg->payload[0], crc);
        if(ok) {
            with_view_model(
                app->mirror,
                MirrorModel * model,
                {
                    memcpy(model->frame, app->fb.committed, RP_FRAME_BYTES);
                    model->have_frame = true;
                    model->linked = true;
                    model->dirty = true;
                },
                false);
        }
        furi_mutex_release(app->mutex);
        if(ok) {
            render_half(app);
        } else {
            send_msg(app, out, rp_resync(out, sizeof out));
        }
    } else if(msg->type == RP_PING) {
        send_msg(app, out, rp_pong(out, sizeof out));
    } else if(msg->type == RP_BYE) {
        set_status(app, "Radio closed");
    }
}

static void on_ble_rx(const uint8_t* data, size_t len, void* context) {
    App* app = context;
    if(!rp_stream_feed(&app->stream, data, (unsigned)len, on_radio_msg, app)) {
        rp_stream_init(&app->stream);
        set_status(app, "Bad link data");
    }
}

static void on_ble_sub(bool subscribed, void* context) {
    App* app = context;
    rp_stream_init(&app->stream);
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    with_view_model(
        app->mirror,
        MirrorModel * model,
        {
            model->linked = subscribed;
            if(!subscribed) {
                model->have_frame = false;
                rp_fb_init(&app->fb);
            }
            snprintf(model->status, sizeof(model->status), "%s", subscribed ? "Linked" : "Waiting");
        },
        true);
    furi_mutex_release(app->mutex);
}

static void mirror_draw(Canvas* canvas, void* model_ptr) {
    MirrorModel* model = model_ptr;
    canvas_clear(canvas);
    if(model->have_frame) {
        canvas_draw_xbm(canvas, 0, 0, RP_SCREEN_W, RP_VIEW_H, model->bits);
    } else {
        canvas_set_font(canvas, FontPrimary);
        canvas_draw_str(canvas, 2, 12, "OpenUV Remote");
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str(canvas, 2, 26, model->status);
        canvas_draw_str(canvas, 2, 38, "Open BT Remote");
        canvas_draw_str(canvas, 2, 50, "Hold Back: settings");
    }
}

static bool mirror_input(InputEvent* event, void* context) {
    App* app = context;
    MapButton btn;
    MapAction act;

    if(event->key == InputKeyBack && event->type == InputTypeLong) {
        if(app->ptt_held) {
            send_key(app, action_key(app->ptt_action), RP_ACT_RELEASE);
            app->ptt_held = false;
        }
        view_dispatcher_switch_to_view(app->dispatcher, ViewMenu);
        return true;
    }

    btn = button_of(event->key);
    act = app->map[btn];

    if(action_is_ptt(act)) {
        if(event->type == InputTypePress) {
            app->ptt_held = true;
            app->ptt_key = event->key;
            app->ptt_action = act;
            app->ptt_sent_ms = furi_get_tick();
            send_key(app, action_key(act), RP_ACT_PRESS);
        } else if(event->type == InputTypeRelease && app->ptt_held && event->key == app->ptt_key) {
            send_key(app, action_key(act), RP_ACT_RELEASE);
            app->ptt_held = false;
        }
        return true;
    }

    if(event->type == InputTypeShort) {
        uint8_t key = action_key(act);
        if(key != 0xFF) send_key(app, key, RP_ACT_TAP);
        else apply_local(app, act);
        return true;
    }
    if(event->type == InputTypeLong) {
        uint8_t key = action_key(act);
        if(key != 0xFF) send_key(app, key, RP_ACT_LONG);
        return true;
    }
    return true;
}

static void tick_cb(void* context) {
    App* app = context;
    if(app->ptt_held && (furi_get_tick() - app->ptt_sent_ms) >= 200u) {
        send_key(app, action_key(app->ptt_action), RP_ACT_PRESS);
        app->ptt_sent_ms = furi_get_tick();
    }
    if(app->display == GRAY_TEMPORAL) {
        app->frame_no++;
        with_view_model(
            app->mirror,
            MirrorModel * model,
            {
                model->frame_no = app->frame_no;
                model->dirty = true;
            },
            false);
    }
    render_half(app);
}

static bool nav_cb(void* context) {
    App* app = context;
    view_dispatcher_stop(app->dispatcher);
    return true;
}

static void rebuild_buttons(App* app);
static void rebuild_actions(App* app);

static void menu_cb(void* context, uint32_t index) {
    App* app = context;
    if(index == 0) {
        rebuild_buttons(app);
        view_dispatcher_switch_to_view(app->dispatcher, ViewButtons);
    } else if(index == 1) {
        char label[28];
        app->display = (uint8_t)((app->display + 1u) % GRAY_MODE_COUNT);
        with_view_model(
            app->mirror,
            MirrorModel * model,
            {
                model->display = app->display;
                model->dirty = true;
            },
            true);
        map_save(app);
        snprintf(label, sizeof(label), "Display: %s", k_display_label[app->display]);
        submenu_change_item_label(app->menu, 1, label);
        render_half(app);
    } else if(index == 2) {
        app->invert = !app->invert;
        with_view_model(
            app->mirror, MirrorModel * model, { model->invert = app->invert; model->dirty = true; }, true);
        map_save(app);
        submenu_change_item_label(app->menu, 2, app->invert ? "Invert: on" : "Invert: off");
        render_half(app);
    } else if(index == 3) {
        map_defaults(app);
        map_save(app);
        with_view_model(
            app->mirror,
            MirrorModel * model,
            {
                model->invert = false;
                model->display = GRAY_SHARP;
                model->dirty = true;
            },
            true);
        submenu_change_item_label(app->menu, 1, "Display: Sharp");
        submenu_change_item_label(app->menu, 2, "Invert: off");
        render_half(app);
    } else if(index == 4) {
        view_dispatcher_switch_to_view(app->dispatcher, ViewMirror);
    } else if(index == 5) {
        app->running = false;
        view_dispatcher_stop(app->dispatcher);
    }
}

static void button_cb(void* context, uint32_t index) {
    App* app = context;
    app->editing = (MapButton)index;
    rebuild_actions(app);
    view_dispatcher_switch_to_view(app->dispatcher, ViewActions);
}

static void action_cb(void* context, uint32_t index) {
    App* app = context;
    if(index < ActCount) {
        app->map[app->editing] = (MapAction)index;
        map_save(app);
    }
    rebuild_buttons(app);
    view_dispatcher_switch_to_view(app->dispatcher, ViewButtons);
}

static void rebuild_buttons(App* app) {
    submenu_reset(app->buttons);
    submenu_set_header(app->buttons, "Button map");
    for(MapButton b = 0; b < BtnCount; b++) {
        char label[28];
        snprintf(label, sizeof(label), "%s: %s", k_btn_name[b], k_act_label[app->map[b]]);
        submenu_add_item(app->buttons, label, b, button_cb, app);
    }
}

static void rebuild_actions(App* app) {
    submenu_reset(app->actions);
    submenu_set_header(app->actions, k_btn_name[app->editing]);
    for(MapAction a = 0; a < ActCount; a++) {
        submenu_add_item(app->actions, k_act_label[a], a, action_cb, app);
    }
}

static uint32_t menu_back(void* context) {
    UNUSED(context);
    return ViewMirror;
}

static uint32_t buttons_back(void* context) {
    UNUSED(context);
    return ViewMenu;
}

static uint32_t actions_back(void* context) {
    UNUSED(context);
    return ViewButtons;
}

int32_t openuv_remote_app(void* arg) {
    UNUSED(arg);
    App* app = malloc(sizeof(App));
    memset(app, 0, sizeof(App));
    app->running = true;
    app->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    rp_stream_init(&app->stream);
    rp_fb_init(&app->fb);

    app->gui = furi_record_open(RECORD_GUI);
    app->bt = furi_record_open(RECORD_BT);
    app->storage = furi_record_open(RECORD_STORAGE);
    map_load(app);

    app->dispatcher = view_dispatcher_alloc();
    view_dispatcher_attach_to_gui(app->dispatcher, app->gui, ViewDispatcherTypeFullscreen);
    view_dispatcher_set_event_callback_context(app->dispatcher, app);
    view_dispatcher_set_navigation_event_callback(app->dispatcher, nav_cb);
    view_dispatcher_set_tick_event_callback(app->dispatcher, tick_cb, 20);

    app->mirror = view_alloc();
    view_allocate_model(app->mirror, ViewModelTypeLocking, sizeof(MirrorModel));
    view_set_orientation(app->mirror, ViewOrientationHorizontal);
    view_set_context(app->mirror, app);
    view_set_draw_callback(app->mirror, mirror_draw);
    view_set_input_callback(app->mirror, mirror_input);
    with_view_model(
        app->mirror,
        MirrorModel * model,
        {
            memset(model, 0, sizeof(MirrorModel));
            model->invert = app->invert;
            model->display = app->display;
            snprintf(model->status, sizeof(model->status), "Waiting");
            for(unsigned i = 0; i < RP_PALETTE_N; i++) model->pal[i] = 0;
            model->pal[2] = 0xFFFF;
        },
        false);
    view_dispatcher_add_view(app->dispatcher, ViewMirror, app->mirror);

    app->menu = submenu_alloc();
    submenu_set_header(app->menu, "OpenUV Remote");
    submenu_add_item(app->menu, "Button map", 0, menu_cb, app);
    {
        char label[28];
        uint8_t mode = app->display < GRAY_MODE_COUNT ? app->display : GRAY_SHARP;
        snprintf(label, sizeof(label), "Display: %s", k_display_label[mode]);
        submenu_add_item(app->menu, label, 1, menu_cb, app);
    }
    submenu_add_item(app->menu, app->invert ? "Invert: on" : "Invert: off", 2, menu_cb, app);
    submenu_add_item(app->menu, "Restore defaults", 3, menu_cb, app);
    submenu_add_item(app->menu, "Back to screen", 4, menu_cb, app);
    submenu_add_item(app->menu, "Exit", 5, menu_cb, app);
    view_set_previous_callback(submenu_get_view(app->menu), menu_back);
    view_dispatcher_add_view(app->dispatcher, ViewMenu, submenu_get_view(app->menu));

    app->buttons = submenu_alloc();
    view_set_previous_callback(submenu_get_view(app->buttons), buttons_back);
    view_dispatcher_add_view(app->dispatcher, ViewButtons, submenu_get_view(app->buttons));

    app->actions = submenu_alloc();
    view_set_previous_callback(submenu_get_view(app->actions), actions_back);
    view_dispatcher_add_view(app->dispatcher, ViewActions, submenu_get_view(app->actions));

    bt_disconnect(app->bt);
    furi_delay_ms(150);
    RemoteBleCallbacks cbs = {
        .on_rx = on_ble_rx,
        .on_subscribe = on_ble_sub,
        .context = app,
    };
    app->profile = bt_profile_start(app->bt, remote_ble_profile, &cbs);
    if(!app->profile) set_status(app, "BLE start failed");

    view_dispatcher_switch_to_view(app->dispatcher, ViewMirror);
    view_dispatcher_run(app->dispatcher);

    if(app->ptt_held) send_key(app, action_key(app->ptt_action), RP_ACT_RELEASE);
    {
        uint8_t bye[8];
        send_msg(app, bye, rp_bye(bye, sizeof bye));
    }
    bt_disconnect(app->bt);
    furi_delay_ms(150);
    bt_profile_restore_default(app->bt);

    view_dispatcher_remove_view(app->dispatcher, ViewActions);
    view_dispatcher_remove_view(app->dispatcher, ViewButtons);
    view_dispatcher_remove_view(app->dispatcher, ViewMenu);
    view_dispatcher_remove_view(app->dispatcher, ViewMirror);
    submenu_free(app->actions);
    submenu_free(app->buttons);
    submenu_free(app->menu);
    view_free(app->mirror);
    view_dispatcher_free(app->dispatcher);
    furi_mutex_free(app->mutex);
    furi_record_close(RECORD_STORAGE);
    furi_record_close(RECORD_BT);
    furi_record_close(RECORD_GUI);
    free(app);
    return 0;
}
