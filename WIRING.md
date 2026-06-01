# Wiring — Panlee / WT32-SC01 Plus

The SC01 Plus is a fully integrated dev board: LCD, touch panel,
backlight driver, audio amp, microSD slot, USB-C, RGB status LED, and
JST battery connector are all populated and routed on the PCB. **You
do not normally wire anything by hand to bring the firmware up.** Plug
USB-C in and flash.

This document is a reference for the GPIO assignments the firmware
expects, plus notes for the optional connectors when integrating into
the OpenClaw chassis.

## ESP32-S3 GPIO map

| Function                | GPIO | Notes                              |
|-------------------------|------|------------------------------------|
| LCD WR                  | 47   | i80 8-bit parallel write strobe    |
| LCD D/C (RS)            | 0    | strap pin — boot mode safe at idle |
| LCD RST                 | 4    |                                    |
| LCD BL (PWM)            | 45   | LovyanGFX `Light_PWM`              |
| LCD D0..D7              | 9, 46, 3, 8, 18, 17, 16, 15 | parallel data       |
| Touch SDA               | 6    | FT6336U @ I²C 0x38                 |
| Touch SCL               | 5    |                                    |
| Touch INT               | 7    |                                    |
| Audio I²S BCLK          | 36   | NS4168                             |
| Audio I²S LRCLK         | 35   |                                    |
| Audio I²S DOUT          | 37   |                                    |
| microSD CMD/CLK/D0..D3  | 11, 12, 13, 14, 2, 21 | 1-bit SDIO usable          |

All values are mirrored in [`include/pins.h`](./include/pins.h) — change
them there, not in this table.

## External connectors (optional)

The SC01 Plus exposes a small expansion header on the back of the
board. When integrated into the OpenClaw chassis the following are the
typical hookups:

- **Battery**: 3.7 V Li-ion via the JST-PH connector. The on-board
  charger handles top-up over USB-C.
- **Speaker**: 8 Ω driven by NS4168 via the on-board JST. No external
  amp needed.
- **OpenClaw 4-DOF servos**: drive from a separate 5 V rail, share
  ground with the SC01 Plus. Servo signal lines go to spare GPIOs on
  the expansion header — wire those up in `pins.h` once the chassis
  pin choices are finalised.

## Flashing

USB-C → host. The board enumerates as a CDC ACM serial device thanks
to `ARDUINO_USB_CDC_ON_BOOT=1` in `platformio.ini`. PlatformIO will
auto-detect the port; if it doesn't, pass `--upload-port /dev/cu.usbmodem*`.

If the bootloader gets stuck, hold **BOOT** and tap **RESET** to enter
ROM download mode, then `pio run -t upload` and release BOOT after
"Connecting...".
