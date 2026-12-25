#include "status_led.h"
#include "driver/rmt_tx.h"
#include "esp_timer.h"

#define LED_GPIO       21   // WS2812 on the Waveshare ESP32-S3-Zero
#define LED_BRIGHTNESS 24   // 0-255

static rmt_channel_handle_t chan;
static rmt_encoder_handle_t enc;

static void led_init(void)
{
    rmt_tx_channel_config_t c = {
        .gpio_num = LED_GPIO,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
        .mem_block_symbols = 64,
        .trans_queue_depth = 4,
    };
    rmt_bytes_encoder_config_t e = {
        .bit0 = { .level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9 },
        .bit1 = { .level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3 },
        .flags.msb_first = 1,
    };
    ESP_ERROR_CHECK(rmt_new_tx_channel(&c, &chan));
    ESP_ERROR_CHECK(rmt_new_bytes_encoder(&e, &enc));
    ESP_ERROR_CHECK(rmt_enable(chan));
}

void status_led_update(bool usb_ok, bool pad_ok, bool blue)
{
    static int shown = -1;
    static uint8_t rgb[3];  // static: still in use while the RMT sends it
    int64_t ms = esp_timer_get_time() / 1000;
    int on;

    if (!usb_ok)      on = (ms / 100) & 1;
    else if (!pad_ok) on = (ms / 600) & 1;
    else              on = 1;

    if (on == shown) return;
    if (!chan) led_init();

    // Blue is the third byte in both RGB and GRB LEDs.
    rgb[2] = on ? LED_BRIGHTNESS : 0;
    rgb[0] = rgb[1] = blue ? 0 : rgb[2];
    rmt_transmit_config_t t = { 0 };
    if (rmt_transmit(chan, enc, rgb, sizeof(rgb), &t) == ESP_OK)
        shown = on;
}
