// Feature report contents follow GP2040-CE's PS4 driver (MIT, OpenStickCommunity).
#include <string.h>
#include "esp_timer.h"

#include "usbd/drivers/ps4/PS4Driver.h"
#include "usbd/drivers/ps4/PS4Descriptors.h"
#include "usbd/drivers/shared/driverhelper.h"
#include "usbd/drivers/shared/scaling.h"

static const uint8_t device_descriptor[] = {
    18, 1, 0x00, 0x02, 0, 0, 0, 64,
    // GP2040-CE's default PS4 identity (Razer Panthera). A PS4 did not respond to Sony's DS4 ID.
    0x32, 0x15,  // VID 1532
    0x01, 0x04,  // PID 0401
    0x00, 0x01, 1, 2, 0, 1
};

static const uint8_t configuration_descriptor[] = {
    9, 2, 41, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 2, 0x03, 0, 0, 0,
    9, 0x21, 0x11, 0x01, 0, 1, 0x22,
    sizeof(ps4_report_descriptor) & 0xFF, sizeof(ps4_report_descriptor) >> 8,
    7, 5, 0x81, 0x03, 64, 0, 1,
    7, 5, 0x03, 0x03, 64, 0, 1
};

static const uint8_t string_language[] = { 0x09, 0x04 };
static const uint8_t *string_descriptors[] = {
    string_language,
    (const uint8_t *)"OGX adapter",
    (const uint8_t *)"Wireless Controller"
};

static const uint8_t calibration_02[36] = {
    0xfe, 0xff, 0x0e, 0x00, 0x04, 0x00, 0xd4, 0x22, 0x2a, 0xdd, 0xbb, 0x22, 0x5e, 0xdd, 0x81, 0x22,
    0x84, 0xdd, 0x1c, 0x02, 0x1c, 0x02, 0x85, 0x1f, 0xb0, 0xe0, 0xc6, 0x20, 0xb5, 0xe0, 0xb1, 0x20,
    0x83, 0xdf, 0x0c, 0x00
};

// Controller definition: gamepad with motion, light bar, rumble and touchpad.
static const uint8_t definition_03[47] = {
    0x21, 0x27, 0x04, 0xef, 0x00, 0x2c, 0x56, 0x08, 0x00, 0x3d, 0x00, 0xe8, 0x03, 0x04, 0x00,
    0xff, 0x7f, 0x0d, 0x0d, 0x00, 0x00, 0x00, 0x00, 0x0d, 0x84, 0x03
};

static const uint8_t mac_12[15] = { 0x02, 0x53, 0x43, 0x50, 0x41, 0x44, 0x08, 0x25, 0x00 };

static const uint8_t version_a3[48] = {
    0x4a, 0x75, 0x6e, 0x20, 0x20, 0x39, 0x20, 0x32, 0x30, 0x31, 0x37, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x31, 0x32, 0x3a, 0x33, 0x36, 0x3a, 0x34, 0x31, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x01, 0x08, 0xb4, 0x01, 0x00, 0x00, 0x00, 0x07, 0xa0, 0x10, 0x20, 0x00, 0xa0, 0x02, 0x00
};

void PS4Driver::initialize()
{
    memset(report, 0, sizeof(report));
    report[0] = 0x01;
    report[1] = report[2] = report[3] = report[4] = 0x80;  // sticks centred
    report[5] = 0x08;                                      // d-pad released
    report[22] = 0x20;                                     // accelerometer Y = 1 g (lying flat)
    report[30] = 0x1B;                                     // cable connected, battery full
    report[35] = report[39] = 0x80;                        // no finger on the touchpad
    counter = 0;
    last_send_us = 0;
    rumble_strong = rumble_weak = 0;

    class_driver = {
    #if CFG_TUSB_DEBUG >= 2
        .name = "PS4",
    #endif
        .init = hidd_init,
        .reset = hidd_reset,
        .open = hidd_open,
        .control_xfer_cb = hidd_control_xfer_cb,
        .xfer_cb = hidd_xfer_cb,
        .sof = NULL
    };
}

void PS4Driver::process(int idx, Gamepad * gamepad, uint8_t * outBuffer)
{
    const GamepadButtons& b = gamepad->buttons;

    if (tud_suspended())
        tud_remote_wakeup();

    int64_t now = esp_timer_get_time();
    if (now - last_send_us < 4000 || !tud_hid_ready())
        return;

    uint8_t dpad = 8;
    if (b.up)         dpad = b.right ? 1 : (b.left ? 7 : 0);
    else if (b.down)  dpad = b.right ? 3 : (b.left ? 5 : 4);
    else if (b.left)  dpad = 6;
    else if (b.right) dpad = 2;

    // Back + Start together is the touchpad click.
    bool touch_click = b.back && b.start;

    report[1] = scale_int16_to_uint8(gamepad->joysticks.lx, false);
    report[2] = scale_int16_to_uint8(gamepad->joysticks.ly, true);
    report[3] = scale_int16_to_uint8(gamepad->joysticks.rx, false);
    report[4] = scale_int16_to_uint8(gamepad->joysticks.ry, true);
    report[5] = dpad | (b.x ? 0x10 : 0) | (b.a ? 0x20 : 0) | (b.b ? 0x40 : 0) | (b.y ? 0x80 : 0);
    report[6] = (b.lb ? 0x01 : 0) | (b.rb ? 0x02 : 0) |
                (gamepad->triggers.l ? 0x04 : 0) | (gamepad->triggers.r ? 0x08 : 0) |
                (b.back && !touch_click ? 0x10 : 0) | (b.start && !touch_click ? 0x20 : 0) |
                (b.l3 ? 0x40 : 0) | (b.r3 ? 0x80 : 0);
    report[7] = (b.sys ? 0x01 : 0) | (touch_click ? 0x02 : 0) | (counter << 2);
    report[8] = gamepad->triggers.l;
    report[9] = gamepad->triggers.r;

    uint16_t stamp = (uint16_t)(now * 3 / 16);  // units of 5.33 us
    report[10] = stamp & 0xFF;
    report[11] = stamp >> 8;

    if (tud_hid_report(0, report, sizeof(report)))
    {
        counter = (counter + 1) & 0x3F;
        last_send_us = now;
    }
}

uint16_t PS4Driver::get_report(uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen)
{
    // TinyUSB has already written the report ID; we supply the bytes after it.
    const uint8_t* data = nullptr;
    uint16_t len = 0;

    if (report_type != HID_REPORT_TYPE_FEATURE)
    {
        data = report + 1;
        len = sizeof(report) - 1;
    }
    else
    {
        switch (report_id)
        {
            case 0x02: data = calibration_02; len = sizeof(calibration_02); break;
            case 0x03: data = definition_03;  len = sizeof(definition_03);  break;
            case 0x12: data = mac_12;         len = sizeof(mac_12);         break;
            case 0xA3: data = version_a3;     len = sizeof(version_a3);     break;
            default:
                // Authentication requests are answered with zeros.
                len = reqlen < 63 ? reqlen : 63;
                memset(buffer, 0, len);
                return len;
        }
    }

    if (len > reqlen) len = reqlen;
    memcpy(buffer, data, len);
    return len;
}

void PS4Driver::set_report(uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize)
{
    if (report_type == HID_REPORT_TYPE_FEATURE)
        return;

    // Output report 5 (rumble and light bar). From the OUT endpoint it still starts with the ID.
    if (report_id == 0 && bufsize > 0 && buffer[0] == 0x05)
    {
        buffer++;
        bufsize--;
    }
    else if (report_id != 0x05)
        return;

    if (bufsize >= 5 && (buffer[0] & 0x01))
    {
        rumble_weak = buffer[3];
        rumble_strong = buffer[4];
    }
}

void PS4Driver::update_rumble(int idx, Gamepad * gamepad)
{
    gamepad->rumble.l = rumble_strong;
    gamepad->rumble.r = rumble_weak;
}

bool PS4Driver::vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    return false;
}

const uint16_t * PS4Driver::get_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    if (index >= sizeof(string_descriptors) / sizeof(string_descriptors[0]))
        return nullptr;
    return getStringDescriptor((const char *)string_descriptors[index], index);
}

const uint8_t * PS4Driver::get_descriptor_device_cb() { return device_descriptor; }
const uint8_t * PS4Driver::get_hid_descriptor_report_cb(uint8_t itf) { return ps4_report_descriptor; }
const uint8_t * PS4Driver::get_descriptor_configuration_cb(uint8_t index) { return configuration_descriptor; }
const uint8_t * PS4Driver::get_descriptor_device_qualifier_cb() { return nullptr; }
