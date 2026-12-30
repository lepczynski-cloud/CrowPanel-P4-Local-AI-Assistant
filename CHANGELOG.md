# Changelog

## 0.2.6

- Reworked the V1.1 display boot sequence so the panel and backlight start before touch, audio, microSD or network initialization.
- Enabled a visible recovery backlight immediately after PWM setup, before MIPI and LVGL startup.
- Decoupled backlight activation from GT911 touch initialization. A touch failure no longer leaves the screen dark.
- Matched the Elecrow EK79007 configuration: two MIPI DSI lanes at 900 Mbps, 51 MHz DPI clock, RGB565 and the verified 1024 x 600 timings.
- Replaced the startup full-frame PSRAM dependency with a small 64-byte-aligned internal DMA draw buffer.
- Let the LVGL service task perform the first flush after releasing its mutex instead of forcing a synchronous refresh.
- Left GPIO29 untouched and used only the verified GPIO31 backlight PWM path.
- Added GT911 fallback for both supported addresses, 0x5D and 0x14. Touch, audio and microSD failures are non-fatal.
- Added numbered UART startup stages and a bright startup screen for black-screen diagnosis.
- Added NVS recovery while preserving a visible interface and safe defaults.

## 0.2.5

- Added explicit ESP32-P4 browser recovery with separate bootloader, partition table and application images.
- Added image checks, MD5 verification and manual restart after flashing.
- Targeted only DHE04107D PCB V1.1 with pre-3.0 ESP32-P4 silicon.
