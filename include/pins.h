// WT32-SC01 Plus / Panlee SC01 Plus — ESP32-S3-WROOM-1 pin map.
// All peripherals live on-board; these GPIOs are fixed by the PCB and
// only need redefinition if you swap to a board revision with a
// different layout.

#pragma once

// 3.5" ST7796 LCD — 8-bit parallel (i80) bus.
#define LCD_PIN_WR   47
#define LCD_PIN_RS    0   // D/C
#define LCD_PIN_RST   4
#define LCD_PIN_BL   45   // PWM backlight
#define LCD_PIN_D0    9
#define LCD_PIN_D1   46
#define LCD_PIN_D2    3
#define LCD_PIN_D3    8
#define LCD_PIN_D4   18
#define LCD_PIN_D5   17
#define LCD_PIN_D6   16
#define LCD_PIN_D7   15

// FT6336U capacitive touch — I2C @ 0x38.
#define TOUCH_PIN_SDA   6
#define TOUCH_PIN_SCL   5
#define TOUCH_PIN_INT   7
#define TOUCH_I2C_ADDR  0x38

// NS4168 I2S audio amp — speaker out.
#define I2S_PIN_BCLK   36
#define I2S_PIN_LRCLK  35
#define I2S_PIN_DOUT   37

// microSD — SDIO 1-bit / SPI fallback.
#define SD_PIN_CMD    11
#define SD_PIN_CLK    12
#define SD_PIN_D0     13
#define SD_PIN_D1     14
#define SD_PIN_D2      2
#define SD_PIN_D3     21
