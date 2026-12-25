#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <math.h>

// Right trackpad as a trackball: the right stick follows the finger's SPEED, not its position,
// and keeps rolling after a flick until it slows down or the pad is touched again.
#define PAD_FULL_SPEED  220.0f  // pad units per ms for full stick. LOWER = faster aiming.
#define PAD_NOISE_SPEED  12.0f  // slower than this is treated as a resting finger
#define PAD_MIN_OUTPUT   0.22f  // smallest stick push, to get past the game's deadzone
#define PAD_SMOOTH_MS    16.0f  // higher = smoother but laggier
#define PAD_HOLD_US     50000   // no movement for this long = stop
#define PAD_GLIDE_MS    300.0f  // inertia: HIGHER = rolls longer after a flick, 0 = off
#define PAD_FLICK_SPEED 35.0f   // lifting slower than this does not start a glide

static inline void right_pad_to_stick(bool connected, bool touching, int32_t dx, int32_t dy, int64_t now_us,
                                      int16_t* rx, int16_t* ry)
{
    static float vx, vy;
    static int64_t last_us, tick_us;
    static bool was_touching, gliding;

    float tick_ms = (now_us - tick_us) / 1000.0f;
    tick_us = now_us;

    if (touching && !was_touching) {  // a new touch catches the ball
        vx = vy = 0;
        gliding = false;
        last_us = now_us;
    } else if (!touching && was_touching) {  // lifted: glide only if still moving fast
        gliding = PAD_GLIDE_MS > 0 && now_us - last_us <= PAD_HOLD_US &&
                  vx * vx + vy * vy >= PAD_FLICK_SPEED * PAD_FLICK_SPEED;
    }
    was_touching = touching;

    if (!connected) {
        vx = vy = 0;
        gliding = false;
    } else if (!touching) {
        if (gliding) {
            float keep = expf(-tick_ms / PAD_GLIDE_MS);
            vx *= keep;
            vy *= keep;
            gliding = vx * vx + vy * vy >= PAD_NOISE_SPEED * PAD_NOISE_SPEED;
        }
        if (!gliding)
            vx = vy = 0;
    } else if (dx || dy) {
        float ms = (now_us - last_us) / 1000.0f;
        if (ms < 5.0f) ms = 5.0f;
        if (ms > 45.0f) ms = 45.0f;
        float a = ms / (ms + PAD_SMOOTH_MS);
        vx += a * (dx / ms - vx);
        vy += a * (dy / ms - vy);
        last_us = now_us;
    } else if (now_us - last_us > PAD_HOLD_US) {
        vx = vy = 0;
    }

    float speed = sqrtf(vx * vx + vy * vy);
    if (speed < PAD_NOISE_SPEED) {
        *rx = *ry = 0;
        return;
    }
    float m = speed / PAD_FULL_SPEED;
    if (m > 1.0f) m = 1.0f;
    m = PAD_MIN_OUTPUT + (1.0f - PAD_MIN_OUTPUT) * m;
    *rx = (int16_t)(vx / speed * m * 32767.0f);
    *ry = (int16_t)(vy / speed * m * 32767.0f);
}
