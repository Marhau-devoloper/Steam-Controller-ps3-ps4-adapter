#include <stdint.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "driver/gpio.h"

#include "tusb.h"
#include "bsp/board_api.h"

#include "usbd/board_config.h"
#include "usbd/drivermanager.h"
#include "usbd/drivers/gpdriver.h"
#include "bp32_rumble.h"
#include "usbd_task.h"
#include "user_settings/input_mode.h"
#include "Gamepad.h"
#include "right_pad.h"
#include "status_led.h"

extern "C" bool sc_right_pad_take(int32_t* dx, int32_t* dy);
extern "C" void sc_haptics_set(uint8_t strong, uint8_t weak);
struct uni_hid_device_s;
extern struct uni_hid_device_s* bp32_gamepad[];

// A press of the board's BOOT button (GPIO0) swaps between PS3 and PS4 mode.
// Acts on release, so the pin is high again when the board restarts.
static void check_boot_button(InputMode mode)
{
    static int64_t pressed_since;
    int64_t now = esp_timer_get_time();

    if (gpio_get_level(GPIO_NUM_0) == 0)
    {
        if (!pressed_since)
            pressed_since = now;
    }
    else if (pressed_since)
    {
        bool real_press = now - pressed_since >= 50000;
        pressed_since = 0;
        if (real_press)
            set_input_mode(mode == INPUT_MODE_PS4 ? INPUT_MODE_HID : INPUT_MODE_PS4);
    }
}

// PS3 mode only: if the console has not set the pad up, unplug and replug in software.
static void retry_usb_ps3()
{
    static int64_t waiting_since;
    int64_t now = esp_timer_get_time();

    if (tud_mounted() || !waiting_since)
    {
        waiting_since = now;
    }
    else if (now - waiting_since >= 4000000)
    {
        tud_disconnect();
        vTaskDelay(pdMS_TO_TICKS(300));
        tud_connect();
        waiting_since = esp_timer_get_time();
    }
}

void usbd_task(void* param)
{
    (void) param;

    InputMode mode = get_input_mode();
    DriverManager& driverManager = DriverManager::getInstance();
    driverManager.setup(mode); // tud_init gets called here

    gpio_set_direction(GPIO_NUM_0, GPIO_MODE_INPUT);
    gpio_set_pull_mode(GPIO_NUM_0, GPIO_PULLUP_ONLY);

    Gamepad local_gamepad;
    GamepadRumble local_rumble;
    GamepadButtons prev_buttons = gamepad(0)->buttons;

    unsigned long last_time_gamepad_changed = esp_timer_get_time() / 1000;
    unsigned long last_time_gamepad_checked = esp_timer_get_time() / 1000;

    while (1)
    {
        for (int i = 0; i < MAX_GAMEPADS; i++)
        {
            uint8_t outBuffer[64];
            GPDriver* driver = driverManager.getDriver();

            local_gamepad = *gamepad(i);

            if (i == 0)
            {
                int32_t dx, dy;
                bool connected = bp32_gamepad[0] != nullptr;
                bool touching = sc_right_pad_take(&dx, &dy) && connected;
                right_pad_to_stick(connected, touching, dx, dy, esp_timer_get_time(),
                                   &local_gamepad.joysticks.rx, &local_gamepad.joysticks.ry);
                status_led_update(tud_mounted() && !tud_suspended(), bp32_gamepad[0] != nullptr,
                                  mode == INPUT_MODE_PS4);
            }

            driver->process(i, &local_gamepad, outBuffer);
            driver->update_rumble(i, gamepad(i));

            if (i == 0)
            {
                bool usb_ok = tud_mounted() && !tud_suspended();
                sc_haptics_set(usb_ok ? gamepad(0)->rumble.l : 0, usb_ok ? gamepad(0)->rumble.r : 0);
            }

            local_rumble = gamepad(i)->rumble;
            process_rumble(i, local_rumble);

            vTaskDelay(1);
        }

        check_boot_button(mode);

        if (mode == INPUT_MODE_HID)
        {
            retry_usb_ps3();
            // Same pace as v0.5 (about 12 ms per report), which worked on the PS3.
            vTaskDelay(pdMS_TO_TICKS(10));
        }

        if (((esp_timer_get_time() / 1000) - last_time_gamepad_checked) >= 500) 
        {
            // check if digital buttons have changed
            if (memcmp(&gamepad(0)->buttons, &prev_buttons, sizeof(GamepadButtons)) != 0) 
            {
                prev_buttons = gamepad(0)->buttons;
                last_time_gamepad_changed = esp_timer_get_time() / 1000;
            }

            // haven't changed for 3 seconds
            else if (((esp_timer_get_time() / 1000) - last_time_gamepad_changed) >= 3000) 
            {
                if (!update_input_mode(prev_buttons))
                {
                    last_time_gamepad_changed = esp_timer_get_time() / 1000;
                }
            }

            last_time_gamepad_checked = esp_timer_get_time() / 1000;
        }

        vTaskDelay(1);
    }
}