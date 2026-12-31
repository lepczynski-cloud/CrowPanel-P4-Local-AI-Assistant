# Hardware and USB installation

This development preview targets **Elecrow ESP32 P4-Advance HMI Display 7.0 V1.1, SKU DHE04107D (1024 x 600)** and pre-3.0 ESP32-P4 silicon. Check the marking on the PCB, not only the screen size or product name. Other PCB revisions are not supported by this release. The board and silicon revision are separate identifiers.

| Peripheral | V1.1 target configuration |
|---|---|
| Display | EK79007, MIPI DSI 2 lanes, 1024 x 600, RGB888, LDO3 / 2.5 V, backlight GPIO31 |
| Touch | GT911, I2C SDA45/SCL46, RESET40/INT42 |
| Wi-Fi | ESP32-C6 over hosted SDIO, CMD19 CLK18 D0/1/2/3 = 17/16/15/14, reset32 |
| Camera | MIPI CSI, SC2336 family; SCCB SDA12/SCL13, 100 kHz, LDO4 / 3.3 V |
| Microphone | PDM I2S0, CLK24, DIN26, mono PCM16 at 16 kHz |
| Speakers | NS4168 I2S1, BCLK22/LRCLK21/DOUT23, amplifier enable GPIO30 active low, software volume |
| microSD | SDMMC slot 0, CLK43/CMD44/D0=39, 1-bit, 10 MHz |
| Flash | 16 MB; bootloader 0x2000, table 0x8000, NVS 0x9000, factory app 0x10000 |

The V1.1 display now uses native RGB888, one 1024 x 600 DPI framebuffer, two 1024 x 40 LVGL draw buffers in PSRAM, and DMA2D copies. The previous RGB565 path produced a repeating fabric-like spatial-dither pattern on the physical panel even though the colors were otherwise correct. LVGL has a dedicated additional 2 MiB PSRAM allocation pool. Settings and its keyboard are created on demand. Open Settings > Display check to inspect solid red, green, blue, white, black and gray areas. If a panic or watchdog reset occurs during initial home startup and the retained marker survives the reset, the next boot shows a recovery screen instead of attempting the full UI again. Capture UART0 at 115200 baud; a manual reset retries startup.

The V1.1 C6 module uses the revised SDIO data pin order. Keep the matching original C6 firmware; the P4 installer does not update it. ESP-Hosted protocol compatibility, camera sensor tuning and the actual display/audio performance still need verification on a physical V1.1 board. The camera selects the Elecrow V1.1 reference SC2336 RAW8 1024 x 600 / 30 fps sensor mode. Hector configures SCCB separately and captures RGB565 frames through the ISP. The audio path duplicates mono playback to both I2S slots, rather than promising independent stereo channels.

References:
- [Official repository and revision table](https://github.com/Elecrow-RD/CrowPanel-Advanced-7inch-ESP32-P4-HMI-AI-Display-1024x600-IPS-Touch-Screen)
- [V1.x audio](https://www.elecrow.com/wiki/P4_IDF_11_Playback_After_Recording.html)
- [V1.x microSD](https://www.elecrow.com/wiki/P4_IDF_08_SD_Card_Reading.html)
- [V1.x AI board reference](https://www.elecrow.com/wiki/P4_7_9_101_AI.html)
- [ESP-IDF chip revision configuration](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32p4/api-reference/kconfig-reference.html)

## Hardware diagnostics

Open **Settings > Hardware tests** after a successful boot:

- **Speaker tones** plays three locally generated tones and does not require Wi-Fi or LocalAI.
- **Mic + playback** records two seconds from the PDM microphone, reports the measured level and plays the recording through the speakers.
- **Camera preview** captures one SC2336 frame and applies the saved brightness, contrast, saturation, mirror and vertical-flip controls.
- **Hector voice** checks the complete LocalAI TTS path and speaker playback.

Run them in that order. This separates a physical audio fault from a model or network configuration problem. Camera capture remains on demand and is not exposed as a continuous stream.

## microSD and audio

Use a single primary **FAT32** partition, not NTFS. The card is not formatted automatically. For the broadest compatibility use 16 KiB or 32 KiB allocation units and insert or remove the card only while the panel is powered off. Cards larger than 32 GB can still work when manually formatted as FAT32, although some desktop operating-system format dialogs do not offer FAT32 for larger media.

On mount Hector creates `/music`, `/pictures`, `/photos` and `/playlists`. Direct audio supports MP3 and PCM16 WAV under `/music`, including nested folders. Baseline and progressive JPEG files under `/pictures` can be listed and displayed within the preview memory limits; camera captures are written to `/photos`. Settings reports card presence, capacity, free space and media counts. The `/playlists` directory is reserved; named M3U/M3U8 playlists are currently supplied by the network/QNAP library.

The amplifier remains muted while recording; recording and playback are serialized. Wake-phrase capture is disabled while music is playing. Pressing Talk pauses playback, and Hector can offer to resume it through the Yes/No confirmation after the interaction. See [companion documentation](COMPANION.md) for network audio formats.

## USB installation

Connect the UART0 data USB port, provide adequate power, then enter bootloader mode (hold BOOT, press and release RESET, release BOOT). Keep the matching vendor recovery image and back up your original 16 MB P4 flash before installing. The backup may contain private credentials; store it locally.

- **Factory installation:** desktop Chrome or Edge, confirm PCB V1.1 and SKU, choose Factory. The installer writes bootloader, partition table and app at their individual addresses. Full-chip erase is optional; leave it off for an already erased panel. Wait for the explicit MD5 verification result, then press RESET without BOOT. A merged image at 0x0 and individual recovery files are also available for download. This is required for the first V1.1 Hector installation, even if an earlier Hector version was installed.
- **Update:** use only after a successful V1.1 Hector factory installation with the identical partition layout. The existing partition table is checked before the application is written at 0x10000; NVS is not overwritten. Do not select erase.
- The C6 wireless firmware is separate; do not overwrite it. Use the matching Elecrow recovery instructions for V1.1 if needed.

Use the installer controls only when valid firmware is available. See the [project README](../README.md) for backend and device configuration.

## Camera troubleshooting

Use the SC2336 MIPI CSI module intended for the V1.1 board. Turn off and unplug the panel before touching the 24-pin flex cable. Check the connector latch, exposed contact orientation against the board documentation, and full insertion; lens direction alone is not proof of correct electrical orientation. Do not reverse a powered camera cable.

Open Settings > Camera preview. The UART log reports SCCB address 0x30 detection, camera initialization, device opening, format, buffers and frame retrieval separately. An SCCB NACK with no video device points to sensor power, contacts or sensor compatibility. An acknowledged sensor with a DQBUF failure points to the CSI frame path. The app restores USERPTR addresses and lengths before requeueing frames; the pinned esp_video receive call is bounded to 1500 ms per frame during Hector capture. A failed initialization may require a power cycle before retrying. Brightness, contrast, saturation and flips are applied to captured images locally.

Reference: [Elecrow V1.1 camera example](https://github.com/Elecrow-RD/CrowPanel-Advanced-7inch-ESP32-P4-HMI-AI-Display-1024x600-IPS-Touch-Screen/tree/master/example/V1.1/idf-code/Lesson13-Camera_Real-Time).
