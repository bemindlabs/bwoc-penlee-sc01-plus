// LovyanGFX board class for WT32-SC01 Plus / Panlee SC01 Plus.
// ESP32-S3 + ST7796 (8-bit parallel) + FT6336U (I2C touch) + PWM backlight.

#pragma once

#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include "pins.h"

class LGFX_SC01Plus : public lgfx::LGFX_Device {
  lgfx::Panel_ST7796   _panel;
  lgfx::Bus_Parallel8  _bus;
  lgfx::Light_PWM      _light;
  lgfx::Touch_FT5x06   _touch;   // FT6336U is FT5x06-compatible.

 public:
  LGFX_SC01Plus() {
    {
      auto cfg = _bus.config();
      cfg.freq_write = 20000000;
      cfg.pin_wr  = LCD_PIN_WR;
      cfg.pin_rd  = -1;
      cfg.pin_rs  = LCD_PIN_RS;
      cfg.pin_d0  = LCD_PIN_D0;
      cfg.pin_d1  = LCD_PIN_D1;
      cfg.pin_d2  = LCD_PIN_D2;
      cfg.pin_d3  = LCD_PIN_D3;
      cfg.pin_d4  = LCD_PIN_D4;
      cfg.pin_d5  = LCD_PIN_D5;
      cfg.pin_d6  = LCD_PIN_D6;
      cfg.pin_d7  = LCD_PIN_D7;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs           = -1;
      cfg.pin_rst          = LCD_PIN_RST;
      cfg.pin_busy         = -1;
      cfg.memory_width     = 320;
      cfg.memory_height    = 480;
      cfg.panel_width      = 320;
      cfg.panel_height     = 480;
      cfg.offset_x         = 0;
      cfg.offset_y         = 0;
      cfg.offset_rotation  = 0;
      cfg.dummy_read_pixel = 8;
      cfg.dummy_read_bits  = 1;
      cfg.readable         = false;
      cfg.invert           = true;
      cfg.rgb_order        = false;
      cfg.dlen_16bit       = false;
      cfg.bus_shared       = false;
      _panel.config(cfg);
    }
    {
      auto cfg = _light.config();
      cfg.pin_bl      = LCD_PIN_BL;
      cfg.invert      = false;
      cfg.freq        = 44100;
      cfg.pwm_channel = 7;
      _light.config(cfg);
      _panel.setLight(&_light);
    }
    {
      auto cfg = _touch.config();
      cfg.x_min           = 0;
      cfg.x_max           = 319;
      cfg.y_min           = 0;
      cfg.y_max           = 479;
      cfg.pin_int         = TOUCH_PIN_INT;
      cfg.bus_shared      = true;
      cfg.offset_rotation = 0;
      cfg.i2c_port        = 1;
      cfg.i2c_addr        = TOUCH_I2C_ADDR;
      cfg.pin_sda         = TOUCH_PIN_SDA;
      cfg.pin_scl         = TOUCH_PIN_SCL;
      cfg.freq            = 400000;
      _touch.config(cfg);
      _panel.setTouch(&_touch);
    }
    setPanel(&_panel);
  }
};
