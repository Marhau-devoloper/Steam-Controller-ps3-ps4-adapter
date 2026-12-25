#ifndef INPUT_MODE_H_
#define INPUT_MODE_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "Gamepad.h"
#include "usbd/inputmodes.h"

enum InputMode get_input_mode();
bool update_input_mode(GamepadButtons buttons);
// Saves the mode and restarts the board if it differs from the current one.
bool set_input_mode(enum InputMode new_mode);

#ifdef __cplusplus
}
#endif

#endif // INPUT_MODE_H_