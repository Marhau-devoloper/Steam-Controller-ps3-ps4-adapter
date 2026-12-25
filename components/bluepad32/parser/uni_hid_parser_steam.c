// SPDX-License-Identifier: Apache-2.0
// Copyright 2023 Ricardo Quesada
// http://retro.moe/unijoysticle2

// Info from:
// https://github.com/rodrigorc/steamctrl/blob/master/src/steamctrl.c
// https://elixir.bootlin.com/linux/latest/source/drivers/hid/hid-steam.c
// https://github.com/haxpor/sdl2-samples/blob/master/android-project/app/src/main/java/org/libsdl/app/HIDDeviceBLESteamController.java
// https://github.com/g3gg0/LegoRemote

#include "parser/uni_hid_parser_steam.h"

#include "controller/uni_controller.h"
#include "hid_usage.h"
#include "uni_common.h"
#include "uni_hid_device.h"
#include "uni_log.h"

#include <btstack.h>
#include <nvs.h>

// clang-format off
#define STEAM_CONTROLLER_FLAG_BUTTONS       0x0010
#define STEAM_CONTROLLER_FLAG_TRIGGERS 		0x0020
#define STEAM_CONTROLLER_FLAG_BUTTONS_EXT   0x0040
#define STEAM_CONTROLLER_FLAG_THUMBSTICK  	0x0080
#define STEAM_CONTROLLER_FLAG_LEFT_PAD      0x0100
#define STEAM_CONTROLLER_FLAG_RIGHT_PAD     0x0200
// clang-format on

typedef enum {
    STATE_QUERY_SERVICE,
    STATE_QUERY_CHARACTERISTIC_REPORT,
    STATE_QUERY_CLEAR_MAPPINGS,
    STATE_QUERY_DISABLE_LIZARD,
    STATE_QUERY_FORCEFEEDBACK,
    STATE_QUERY_END,
} steam_query_state_t;

// TODO: Can this be refactored to use `hids_client_send_write_report()`

// "100F6C32-1735-4313-B402-38567131E5F3"
static uint8_t le_steam_service_uuid[16] = {0x10, 0x0f, 0x6c, 0x32, 0x17, 0x35, 0x43, 0x13,
                                            0xb4, 0x02, 0x38, 0x56, 0x71, 0x31, 0xe5, 0xf3};

// "100F6C34-1735-4313-B402-38567131E5F3"
static uint8_t le_steam_characteristic_report_uuid[16] = {0x10, 0x0f, 0x6c, 0x34, 0x17, 0x35, 0x43, 0x13,
                                                          0xb4, 0x02, 0x38, 0x56, 0x71, 0x31, 0xe5, 0xf3};

// Commands that can be sent in a feature report.
#define STEAM_CMD_SET_MAPPINGS 0x80
#define STEAM_CMD_CLEAR_MAPPINGS 0x81
#define STEAM_CMD_GET_MAPPINGS 0x82
#define STEAM_CMD_GET_ATTRIB 0x83
#define STEAM_CMD_GET_ATTRIB_LABEL 0x84
#define STEAM_CMD_DEFAULT_MAPPINGS 0x85
#define STEAM_CMD_FACTORY_RESET 0x86
#define STEAM_CMD_WRITE_REGISTER 0x87
#define STEAM_CMD_CLEAR_REGISTER 0x88
#define STEAM_CMD_READ_REGISTER 0x89
#define STEAM_CMD_GET_REGISTER_LABEL 0x8a
#define STEAM_CMD_GET_REGISTER_MAX 0x8b
#define STEAM_CMD_GET_REGISTER_DEFAULT 0x8c
#define STEAM_CMD_SET_MODE 0x8d
#define STEAM_CMD_DEFAULT_MOUSE 0x8e
#define STEAM_CMD_FORCEFEEDBAK 0x8f
#define STEAM_CMD_REQUEST_COMM_STATUS 0xb4
#define STEAM_CMD_GET_SERIAL 0xae
#define STEAM_CMD_HAPTIC_RUMBLE 0xeb

// Some useful register ids
#define STEAM_REG_LPAD_MODE 0x07
#define STEAM_REG_RPAD_MODE 0x08
#define STEAM_REG_RPAD_MARGIN 0x18
#define STEAM_REG_LED 0x2d
#define STEAM_REG_GYRO_MODE 0x30
#define STEAM_REG_LPAD_CLICK_PRESSURE 0x34
#define STEAM_REG_RPAD_CLICK_PRESSURE 0x35

static uint8_t cmd_clear_mappings[] = {
    0xc0, STEAM_CMD_CLEAR_MAPPINGS,  // Command
    0x01                             // Command Len
};

// clang-format off
static uint8_t cmd_disable_lizard[] = {
	0xc0, STEAM_CMD_WRITE_REGISTER,    // Command
	0x0f,                              // Command Len
	STEAM_REG_GYRO_MODE,   0x00, 0x00, // Disable gyro/accel
	STEAM_REG_LPAD_MODE,   0x07, 0x00, // Disable cursor
	STEAM_REG_RPAD_MODE,   0x07, 0x00, // Disable mouse
	STEAM_REG_RPAD_MARGIN, 0x00, 0x00, // No margin
	STEAM_REG_LED,         0x64, 0x00  // LED bright, max value
};
// clang-format on

static gatt_client_service_t le_steam_service;
static gatt_client_characteristic_t le_steam_characteristic_report;
static hci_con_handle_t connection_handle;
static uni_hid_device_t* device;
static steam_query_state_t query_state;

static void parse_buttons(struct uni_hid_device_s* d, const uint8_t* data);
static void parse_triggers(struct uni_hid_device_s* d, const uint8_t* data);
static void parse_thumbstick(struct uni_hid_device_s* d, const uint8_t* data);
static void parse_right_pad(struct uni_hid_device_s* d, const uint8_t* data);
static void haptics_start(void);
static void pad_forget(void);

// Vibration and the back button lock. Everything here runs on the BTstack thread,
// except sc_haptics_set() which only stores two bytes.
#define HAPTIC_TICK_MS 30
#define GRIPS_AND_BACK (0x008000 | 0x010000 | 0x001000)
#define COMBO_HOLD_TICKS (1000 / HAPTIC_TICK_MS)

static volatile uint8_t rumble_strong, rumble_weak;
static bool back_blocked;
static uint32_t raw_buttons;
static uint32_t buzz_pattern;  // one bit per tick
static btstack_timer_source_t haptic_timer;

void sc_haptics_set(uint8_t strong, uint8_t weak) {
    rumble_strong = strong;
    rumble_weak = weak;
}

static void back_lock_load(void) {
    nvs_handle_t nvs;
    uint8_t v = 0;
    if (nvs_open("steam", NVS_READONLY, &nvs) == ESP_OK) {
        nvs_get_u8(nvs, "backlock", &v);
        nvs_close(nvs);
    }
    back_blocked = v != 0;
}

static void back_lock_save(void) {
    nvs_handle_t nvs;
    if (nvs_open("steam", NVS_READWRITE, &nvs) == ESP_OK) {
        nvs_set_u8(nvs, "backlock", back_blocked);
        nvs_commit(nvs);
        nvs_close(nvs);
    }
}

static void haptic_write_done(uint8_t packet_type, uint16_t channel, uint8_t* packet, uint16_t size) {
    ARG_UNUSED(packet_type);
    ARG_UNUSED(channel);
    ARG_UNUSED(packet);
    ARG_UNUSED(size);
}

// One train of pulses on one side, a bit longer than two ticks.
static void haptic_pulse(uint8_t pad, uint16_t on_us, uint16_t off_us) {
    static uint8_t cmd[11];
    uint16_t count = 65000 / (on_us + off_us);

    cmd[0] = 0xc0;
    cmd[1] = STEAM_CMD_FORCEFEEDBAK;
    cmd[2] = 8;
    cmd[3] = pad;
    cmd[4] = on_us & 0xff;
    cmd[5] = on_us >> 8;
    cmd[6] = off_us & 0xff;
    cmd[7] = off_us >> 8;
    cmd[8] = count & 0xff;
    cmd[9] = count >> 8;
    cmd[10] = 6;  // gain in dB

    if (le_steam_characteristic_report.properties & ATT_PROPERTY_WRITE_WITHOUT_RESPONSE)
        gatt_client_write_value_of_characteristic_without_response(
            connection_handle, le_steam_characteristic_report.value_handle, sizeof(cmd), cmd);
    else
        gatt_client_write_value_of_characteristic(haptic_write_done, connection_handle,
                                                  le_steam_characteristic_report.value_handle, sizeof(cmd), cmd);
}

static void haptic_tick(btstack_timer_source_t* ts) {
    static int combo_ticks;
    static bool side;

    // Controller gone: stop. haptics_start() runs again on the next connection.
    if (gap_get_connection_type(connection_handle) == GAP_CONNECTION_INVALID)
        return;

    // Both back buttons + Back held for one second toggles the lock.
    if ((raw_buttons & GRIPS_AND_BACK) == GRIPS_AND_BACK) {
        if (combo_ticks <= COMBO_HOLD_TICKS && ++combo_ticks == COMBO_HOLD_TICKS) {
            back_blocked = !back_blocked;
            buzz_pattern = back_blocked ? 0x3fff : 0x1f | (0x1f << 10);  // 1 long or 2 short
            back_lock_save();
        }
    } else {
        combo_ticks = 0;
    }

    uint8_t strong = rumble_strong;
    uint8_t weak = rumble_weak;
    if (buzz_pattern) {
        strong = (buzz_pattern & 1) ? 255 : 0;
        weak = 0;
        buzz_pattern >>= 1;
    }

    // One command per tick, alternating sides: strong = left pad, weak = right pad.
    side = !side;
    if (strong && (side || !weak))
        haptic_pulse(side ? 1 : 0, 25 * strong, 12000 - 25 * strong);
    else if (weak)
        haptic_pulse(0, 1500, 3500);

    btstack_run_loop_set_timer(ts, HAPTIC_TICK_MS);
    btstack_run_loop_add_timer(ts);
}

static void haptics_start(void) {
    back_lock_load();
    raw_buttons = 0;
    buzz_pattern = 0;
    btstack_run_loop_remove_timer(&haptic_timer);
    btstack_run_loop_set_timer_handler(&haptic_timer, haptic_tick);
    btstack_run_loop_set_timer(&haptic_timer, HAPTIC_TICK_MS);
    btstack_run_loop_add_timer(&haptic_timer);
}

// TODO: Make it easier for "parsers" to write/read/get notified from characteristics
static void handle_gatt_client_event(uint8_t packet_type, uint16_t channel, uint8_t* packet, uint16_t size) {
    uint8_t att_status;

    ARG_UNUSED(channel);
    ARG_UNUSED(size);

    if (packet_type != HCI_EVENT_PACKET)
        return;

    uint8_t event = hci_event_packet_get_type(packet);
    switch (query_state) {
        case STATE_QUERY_SERVICE:
            switch (event) {
                case GATT_EVENT_SERVICE_QUERY_RESULT:
                    // store service (we expect only one)
                    gatt_event_service_query_result_get_service(packet, &le_steam_service);
                    break;
                case GATT_EVENT_QUERY_COMPLETE:
                    att_status = gatt_event_query_complete_get_att_status(packet);
                    if (att_status != ATT_ERROR_SUCCESS) {
                        loge("Steam: SERVICE_QUERY_RESULT - Error status %x.\n", att_status);
                        // Should disconnect (?)
                        // gap_disconnect(connection_handle);
                        break;
                    }
                    // service query complete, look for characteristic report
                    query_state = STATE_QUERY_CHARACTERISTIC_REPORT;
                    gatt_client_discover_characteristics_for_service_by_uuid128(handle_gatt_client_event,
                                                                                connection_handle, &le_steam_service,
                                                                                le_steam_characteristic_report_uuid);
                    break;
                default:
                    loge("Steam: Unknown event: %#x\n", event);
            }
            break;
        case STATE_QUERY_CHARACTERISTIC_REPORT:
            switch (event) {
                case GATT_EVENT_QUERY_COMPLETE:
                    att_status = gatt_event_query_complete_get_att_status(packet);
                    if (att_status != ATT_ERROR_SUCCESS) {
                        loge("Steam: SERVICE_QUERY_RESULT - Error status %x.\n", att_status);
                        // Should disconnect (?)
                        // gap_disconnect(connection_handle);
                        break;
                    }
                    gatt_client_write_value_of_characteristic(handle_gatt_client_event, connection_handle,
                                                              le_steam_characteristic_report.value_handle,
                                                              sizeof(cmd_clear_mappings), cmd_clear_mappings);
                    query_state = STATE_QUERY_CLEAR_MAPPINGS;
                    break;
                case GATT_EVENT_CHARACTERISTIC_QUERY_RESULT:
                    gatt_event_characteristic_query_result_get_characteristic(packet, &le_steam_characteristic_report);
                    break;
                default:
                    loge("Steam: Unknown event: %#x\n", event);
            }
            break;
        case STATE_QUERY_CLEAR_MAPPINGS:
            switch (event) {
                case GATT_EVENT_QUERY_COMPLETE:
                    att_status = gatt_event_query_complete_get_att_status(packet);
                    if (att_status != ATT_ERROR_SUCCESS) {
                        loge("Steam: SERVICE_QUERY_RESULT - Error status %x.\n", att_status);
                        // Should disconnect (?)
                        // gap_disconnect(connection_handle);
                        break;
                    }
                    gatt_client_write_value_of_characteristic(handle_gatt_client_event, connection_handle,
                                                              le_steam_characteristic_report.value_handle,
                                                              sizeof(cmd_disable_lizard), cmd_disable_lizard);
                    query_state = STATE_QUERY_DISABLE_LIZARD;
                    break;
                default:
                    loge("Steam: Unknown event: %#x\n", event);
            }
            break;
        case STATE_QUERY_DISABLE_LIZARD:
            switch (event) {
                case GATT_EVENT_QUERY_COMPLETE:
                    att_status = gatt_event_query_complete_get_att_status(packet);
                    if (att_status != ATT_ERROR_SUCCESS) {
                        loge("Steam: SERVICE_QUERY_RESULT - Error status %x.\n", att_status);
                        // Should disconnect (?)
                        // gap_disconnect(connection_handle);
                        break;
                    }
                    uni_hid_device_set_ready_complete(device);
                    query_state = STATE_QUERY_END;
                    haptics_start();
                    break;
                default:
                    loge("Steam: Unknown event: %#x\n", event);
            }
            break;
        case STATE_QUERY_END:
            // pass-through
        default:
            loge("Steam: Unknown query state: %#x\n", query_state);
            break;
    }
}

void uni_hid_parser_steam_setup(struct uni_hid_device_s* d) {
    device = d;
    connection_handle = d->conn.handle;
    pad_forget();
    query_state = STATE_QUERY_SERVICE;
    gatt_client_discover_primary_services_by_uuid128(handle_gatt_client_event, d->conn.handle, le_steam_service_uuid);

    // Set the type of controller class once.
    uni_controller_t* ctl = &d->controller;
    ctl->klass = UNI_CONTROLLER_CLASS_GAMEPAD;
}

void uni_hid_parser_steam_init_report(uni_hid_device_t* d) {
    ARG_UNUSED(d);
    // Don't reset old state. Each report contains a full-state.
    // memset(ctl, 0, sizeof(*ctl));
}

// Right pad movement, collected here and read by the USB task.
static volatile bool pad_touching;
static bool pad_have_last;
static int16_t pad_last_x, pad_last_y;
static int32_t pad_dx, pad_dy;

static void pad_reset(void) {
    pad_have_last = false;
}

// Drop whatever the previous connection left behind.
static void pad_forget(void) {
    pad_reset();
    pad_touching = false;
    pad_dx = pad_dy = 0;
}

bool sc_right_pad_take(int32_t* dx, int32_t* dy) {
    *dx = __atomic_exchange_n(&pad_dx, 0, __ATOMIC_RELAXED);
    *dy = __atomic_exchange_n(&pad_dy, 0, __ATOMIC_RELAXED);
    return pad_touching;
}

void uni_hid_parser_steam_parse_input_report(struct uni_hid_device_s* d, const uint8_t* report, uint16_t len) {
    int idx;

    // Reports are variable: a 4-byte header followed by the flagged sections.
    if (len < 4)
        return;

    // Report Id
    if (report[0] != 0x03)
        // Unsupported Report Id.
        return;

    if (report[1] != 0xc0)
        // Not sure what 0xc0 is
        return;

    // Only care about input reports.
    // Misc info comes in 0x05
    if ((report[2] & 0x0f) != 0x04) {
        // TODO: parse misc info
        return;
    }

    // printf_hexdump(report, len);

    uint16_t report_flags = (report[2] & 0xf0) + (report[3] << 8);

    // Sections are packed in flag order. Advance past each one, and never read past the end.
    idx = 4;
    if (report_flags & STEAM_CONTROLLER_FLAG_BUTTONS) {
        if (idx + 3 <= len)
            parse_buttons(d, &report[idx]);
        idx += 3;
    }

    if (report_flags & STEAM_CONTROLLER_FLAG_TRIGGERS) {
        if (idx + 2 <= len)
            parse_triggers(d, &report[idx]);
        idx += 2;
    }

    if (report_flags & STEAM_CONTROLLER_FLAG_BUTTONS_EXT) {
        idx += 3;
    }

    if (report_flags & STEAM_CONTROLLER_FLAG_THUMBSTICK) {
        if (idx + 4 <= len)
            parse_thumbstick(d, &report[idx]);
        idx += 4;
    }

    if (report_flags & STEAM_CONTROLLER_FLAG_LEFT_PAD) {
        idx += 4;
    }

    if (report_flags & STEAM_CONTROLLER_FLAG_RIGHT_PAD) {
        if (idx + 4 <= len)
            parse_right_pad(d, &report[idx]);
        idx += 4;
    }
}

static void parse_buttons(struct uni_hid_device_s* d, const uint8_t* data) {
    uni_controller_t* ctl = &d->controller;

    // Not all reports have the "buttons" section, but when they do, all buttons are present.
    // Clear them now.
    ctl->gamepad.dpad = 0;
    ctl->gamepad.buttons = 0;
    ctl->gamepad.misc_buttons = 0;

    uint32_t buttons = data[0] | (data[1] << 8) | (data[2] << 16);

    ctl->gamepad.buttons |= (buttons & 0x01) ? BUTTON_TRIGGER_R : 0;
    ctl->gamepad.buttons |= (buttons & 0x02) ? BUTTON_TRIGGER_L : 0;
    ctl->gamepad.buttons |= (buttons & 0x04) ? BUTTON_SHOULDER_R : 0;
    ctl->gamepad.buttons |= (buttons & 0x08) ? BUTTON_SHOULDER_L : 0;

    ctl->gamepad.buttons |= (buttons & 0x10) ? BUTTON_Y : 0;
    ctl->gamepad.buttons |= (buttons & 0x20) ? BUTTON_B : 0;
    ctl->gamepad.buttons |= (buttons & 0x40) ? BUTTON_X : 0;
    ctl->gamepad.buttons |= (buttons & 0x80) ? BUTTON_A : 0;

    ctl->gamepad.dpad |= (buttons & 0x0100) ? DPAD_UP : 0;
    ctl->gamepad.dpad |= (buttons & 0x0200) ? DPAD_RIGHT : 0;
    ctl->gamepad.dpad |= (buttons & 0x0400) ? DPAD_LEFT : 0;
    ctl->gamepad.dpad |= (buttons & 0x0800) ? DPAD_DOWN : 0;

    ctl->gamepad.misc_buttons |= (buttons & 0x1000) ? MISC_BUTTON_SELECT : 0;
    ctl->gamepad.misc_buttons |= (buttons & 0x2000) ? MISC_BUTTON_SYSTEM : 0;
    ctl->gamepad.misc_buttons |= (buttons & 0x4000) ? MISC_BUTTON_START : 0;

    // Emulates the behavior of Steam Controller under Steam games.
    raw_buttons = buttons;
    if ((buttons & GRIPS_AND_BACK) == GRIPS_AND_BACK) {
        // The lock combo itself is not sent to the console.
        ctl->gamepad.misc_buttons &= ~MISC_BUTTON_SELECT;
    } else if (!back_blocked) {
        ctl->gamepad.buttons |= (buttons & 0x008000) ? BUTTON_A : 0;  // Left-inner button.
        ctl->gamepad.buttons |= (buttons & 0x010000) ? BUTTON_X : 0;  // right-inner button.
    }

#if 0
	// Do nothing.
    ctl->gamepad.buttons |= (buttons & 0x080000) ? BUTTON_X : 0;  // Touch left pad
    ctl->gamepad.buttons |= (buttons & 0x100000) ? BUTTON_Y : 0;  // Touch right pad
#endif

    ctl->gamepad.buttons |= (buttons & 0x400000) ? BUTTON_THUMB_L : 0;
    ctl->gamepad.buttons |= (buttons & 0x040000) ? BUTTON_THUMB_R : 0;  // Right pad click = R3.

    // Right pad touch. When the finger lifts, forget its last position.
    pad_touching = (buttons & 0x100000) != 0;
    if (!pad_touching)
        pad_reset();
}

static void parse_thumbstick(struct uni_hid_device_s* d, const uint8_t* data) {
    uni_controller_t* ctl = &d->controller;

    int16_t x = (data[0] | data[1] << 8);
    int16_t y = (data[2] | data[3] << 8);
    y = -y;

    ctl->gamepad.axis_x = (x >> 6);
    ctl->gamepad.axis_y = (y >> 6);
}

static void parse_triggers(struct uni_hid_device_s* d, const uint8_t* data) {
    uni_controller_t* ctl = &d->controller;

    ctl->gamepad.brake = data[0] << 2;
    ctl->gamepad.throttle = data[1] << 2;
}

static void parse_right_pad(struct uni_hid_device_s* d, const uint8_t* data) {
    ARG_UNUSED(d);

    int16_t x = (data[0] | data[1] << 8);
    int16_t y = (data[2] | data[3] << 8);

    // The pad reports 0,0 once the finger is gone.
    if (!pad_touching || (x == 0 && y == 0)) {
        pad_reset();
        return;
    }

    // The first sample of a touch is only the starting point, so the aim never jumps.
    if (pad_have_last) {
        __atomic_fetch_add(&pad_dx, x - pad_last_x, __ATOMIC_RELAXED);
        __atomic_fetch_add(&pad_dy, y - pad_last_y, __ATOMIC_RELAXED);
    }
    pad_last_x = x;
    pad_last_y = y;
    pad_have_last = true;
}