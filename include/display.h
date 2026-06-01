// Runtime display controls (brightness), owned by main.cpp which holds the
// LGFX panel. Persisted to NVS so the on-screen Settings page can adjust it.
#pragma once

#include <cstdint>

uint8_t display_brightness();          // current backlight, 0..255
void    display_set_brightness(int v); // clamp to [BRIGHTNESS_MIN,255], apply + persist
