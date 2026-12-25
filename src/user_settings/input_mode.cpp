#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_system.h"

#include "user_settings/input_mode.h"
#include "user_settings/nvs_helpers.h"

#define NVS_INPUT_MODE_KEY "input_mode"

static InputMode current_input_mode;

bool update_input_mode(GamepadButtons buttons)
{
    // Only the two console modes. The other firmware modes are no use on a PS3/PS4
    // and could be picked by accident during a game.
    if (buttons.start && buttons.left)
        return set_input_mode(INPUT_MODE_HID);  // PS3
    if (buttons.start && buttons.y)
        return set_input_mode(INPUT_MODE_PS4);
    return false;
}

bool set_input_mode(InputMode new_mode)
{
    if (new_mode != current_input_mode)
    {
        if (write_uint8_to_nvs((uint8_t)new_mode, NVS_INPUT_MODE_KEY))
        {
            vTaskDelay(pdMS_TO_TICKS(1000));
            esp_restart();
            return true;
        }
        else
        {
            return false;
        }
    }

    return false;
}

enum InputMode get_input_mode()
{
    #if (CDC_DEGUB > 0)
        return INPUT_MODE_USBSERIAL;
    #endif

    uint8_t stored_value;

    nvs_flash_init();

    // The saved mode only carries across the restart that a mode switch does.
    // After power was removed (or a crash) the board always starts in PS3 mode.
    current_input_mode = INPUT_MODE_HID;
    if (esp_reset_reason() == ESP_RST_SW &&
        retrieve_uint8_from_nvs(&stored_value, NVS_INPUT_MODE_KEY) &&
        stored_value == INPUT_MODE_PS4)
    {
        current_input_mode = INPUT_MODE_PS4;
    }

    return current_input_mode;
}
