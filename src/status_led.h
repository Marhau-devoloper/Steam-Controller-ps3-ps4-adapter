#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include <stdbool.h>
// Call often. Solid = console and controller connected, slow blink = waiting for
// the controller, fast blink = no USB connection to the console.
// Blue in PS4 mode, white otherwise.
void status_led_update(bool usb_ok, bool pad_ok, bool blue);
#ifdef __cplusplus
}
#endif
