# Hardware and bring-up

This preview explicitly targets the **CrowPanel Advanced 7-inch ESP32-P4 hardware V2.0, chip V3.2**. The official product repository also lists V1.0, V1.1, V1.2 and V1.3. The older audio implementation uses a PDM microphone and NS4168 rather than V2.0 ES7210/ES8311. Do not flash this build to V1.x. A different driver/configuration and compatible silicon target are required.

| Peripheral | V2.0 target configuration |
|---|---|
| Display | EK79007, MIPI DSI 2 lanes, 1024×600, RGB565, LDO 3 / 2.5 V, backlight GPIO31 |
| Touch | GT911, I2C0 SDA45/SCL46, RESET40/INT42 |
| Wi-Fi | ESP32-C6 over hosted SDIO, CMD19 CLK18 D0/1/2/3 = 17/16/15/14, reset32 |
| Camera | MIPI CSI, SC2336 family; SCCB I2C1 SDA12/SCL13, 100 kHz |
| Audio | ES7210 ADC + ES8311 DAC, shared I2S0 MCLK24/BCLK22/LRCLK21/DOUT23/DIN25; I2C0; active-low amplifier GPIO30 |
| Flash | 16 MB; P4 bootloader at 0x2000, table 0x8000, NVS 0x9000, factory app 0x10000 |

Use the vendor examples to validate each peripheral before testing integration. The project uses registry drivers rather than copying the S3 pin configuration. The vendor V2.0 camera lesson uses a custom SC2336 tuning JSON; this preview uses the registry component's default tuning, so verify image quality and sensor initialization and add the vendor tuning if needed. The factory C6 firmware must be compatible with the selected ESP-Hosted version. Do not overwrite the C6 as part of the P4 flash. Use Elecrow's matching recovery image only if needed.

First bring-up checklist:

1. Confirm printed PCB V2.0 and back up the original 16 MB flash. Verify UART0 and adequate separate power as instructed by Elecrow.
2. Compile with ESP-IDF 5.5.4, inspect resolved SDK configuration and verify flash artifacts. Retain `dependencies.lock` after the first successful build for repeatability.
3. Verify boot, display and touch. If touch is reversed, check GT911 flags; do not guess pins.
4. Check Wi-Fi association and LocalAI model list. If the hosted transport fails, compare C6 firmware/protocol and SDIO configuration with the vendor's V2.0 Wi-Fi lesson.
5. Check recording quality and playback with a known WAV, volume low initially. Check codec addresses, gain and active-low amplifier.
6. Verify camera with the vendor example, then test Vision. No continuous image stream is intended.
7. Power-cycle, verify NVS persistence, install app-only update, verify settings again.

References:
- [Official repository and revision table](https://github.com/Elecrow-RD/CrowPanel-Advanced-7inch-ESP32-P4-HMI-AI-Display-1024x600-IPS-Touch-Screen)
- [V2.0 IDF course](https://www.elecrow.com/wiki/7inch_P4_V2_IDF_17_Lesson_Course_Guide.html)
- [V2.0 audio](https://www.elecrow.com/wiki/P4_V2_IDF_11_Playback_After_Recording.html)
- [V2.0 camera](https://www.elecrow.com/wiki/P4_V2_IDF_13_Camera_Real_Time.html)
- [V2.0 Wi-Fi](https://www.elecrow.com/wiki/P4_V2_IDF_17_WiFi_Functions.html)
- [P4 JPEG API](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32p4/api-reference/peripherals/jpeg.html)

## 0.2.0 additions

The SD mount uses SDMMC slot 0 with CLK43/CMD44/D0=39, 1-bit mode, no automatic formatting, as described in Elecrow's V2.0 lesson. Hosted C6 remains on slot 1. Check both work together before trusting the integrated application. The audio bus is kept at 16 kHz with mono-to-two-channel PCM output; this does not assert independent stereo speakers. The firmware does not drive the new RTC yet. Use a FAT32 card and insert before power-on. See [companion documentation](COMPANION.md) for limitations.
