# Changelog

## 0.4.10

- Fix the microSD storage compilation error by including FreeRTOS.h before task.h.
- Remove four obsolete audio codec configuration entries ignored by ESP-IDF component configuration.
- Retain the dashboard, music controls, JPEG gallery and all hardware and persistent settings unchanged.

## 0.4.9

- Harden build ordering for the external JPEG dependency, compile application sources separately when the generated targets are available, and print the first real compiler errors at the end of a failed stage.
- Avoid unsafe NAS folder truncation and unbounded floating-point formatting in weather labels; initialize the complete equalizer interface before attaching callbacks.
- Keep the 0.4.8 LocalAI dashboard, seek, equalizer, progressive JPEG support, hardware drivers, partition layout and saved settings.

## 0.4.8

- Read LocalAI resources, loaded models and version directly using the configured server address. The companion is optional for the dashboard; no additional service is required. Handle missing GPU and partial API data without fabricating metrics.
- Add 15-second backward/forward seek to the persistent dock, preserving playback/paused state, and a live three-band music equalizer with three presets and separate persistent profile.
- Recognize more natural English and Polish photo requests, strip SD source qualifiers, support numbered selections, add a direct Photos button and paginate the gallery. Preserve visual results during the resume-music confirmation.
- Replace the old gallery JPEG decode paths with the pinned Espressif libjpeg-turbo component for scaled baseline, progressive, grayscale and CMYK decoding. Reject corrupted and oversized images with bounded memory and clear errors. Retain the hardware encoder and live camera path.

## 0.4.7

- Add an automatic companion dashboard that reports LocalAI reachability, model count, API latency and companion container metrics when no `dashboard.json` is present. Extend the optional host exporter with LocalAI, Docker container and NVIDIA GPU cards.
- Replace the one-frame camera preview with a persistent bounded V4L2 stream using two USERPTR buffers. Refresh the local preview several times per second and stop it explicitly or after one minute.
- Make Talk, Yes, No and Clear interrupt TTS playback and queue the new interaction while the assistant is speaking.
- Make **Apply & test voice** save the edited TTS model, voice ID, language, volume and pitch/warmth, then immediately play the Hector voice preview.
- Improve microSD JPEG compatibility by combining the ESP32-P4 hardware decoder with the Espressif `esp_jpeg` scaled software fallback and keep gallery entries tappable.
- Preserve the validated V1.1 RGB888 display, ESP-Hosted, touch, audio, SC2336 wiring, partitions and update mechanism.

## 0.4.6

- Start music directly from the dock and natural voice requests, including explicit microSD and QNAP sources; resume existing queues and fall back only for default-source requests.
- Match Elecrow V1.1 SCCB initialization and SC2336 sensor mode, restore CSI USERPTR buffers after DQBUF, bound the receive wait and report the exact failing stage. Apply camera image controls locally.
- Filter typed and inline reasoning, use first-person conversation prompts and retry unusable responses without previous chat history.
- Add persistent TTS-only pitch/speed and warmth controls with a Settings shortcut and test button. Retain the existing settings_v5 layout.
- Preserve the display, boot sequence, partition table, Wi-Fi, touch and component versions.

## 0.4.5

- Open the settings keyboard only on a short tap; highlight the edited field and blink the cursor. Preserve settings navigation during hardware tests.
- Support PCM16/24/32 and float32 TTS WAV, with input validation and playback diagnostics; keep the startup greeting text-only.
- Detect silence locally before STT, improve final-answer filtering, and handle clock, weather and camera commands in firmware.
- Add on-demand camera review with Save or Retake, improve baseline JPEG decoding and RGB888 preview conversion, and support tapping gallery entries.
- Rescan mounted microSD media manually and periodically while idle. Remove duplicate music controls and highlight the current library track.
- Preserve the V1.1 display, ESP-Hosted, pin mapping, boot configuration, partitions and dependencies.

## 0.4.4

- Fix a likely post-splash restart when updating a device that already contains v1-v4 settings in NVS: migrate all large settings structures in PSRAM instead of placing several 1-1.5 KiB blobs and return values on the 8 KiB main-task stack.
- Increase the ESP-IDF main task stack to 16 KiB and verify the resolved value before a release can be published.
- Arm startup recovery before NVS migration and include software resets, so an early panic leaves a visible safe-mode screen instead of repeating the startup animation indefinitely.
- Render the home screen before initializing optional visual/media state. Register the MP3 decoder only when the first MP3 is actually played.
- Log main-task stack headroom after settings migration and after startup for UART diagnostics.
- Keep the V1.1 RGB888 display, ESP-Hosted, touch, audio, camera, QNAP, microSD and partition configuration unchanged.

## 0.4.3

- Remove an unused QNAP folder helper.
- Query microSD capacity through the ESP-IDF FatFs API; display unavailable capacity explicitly.
- Check local music paths and bound display titles without splitting UTF-8 characters. Use checked copies in the settings UI and type-safe MP3 logging.
- Report build stages and summarize command failures without publishing unverified firmware.

## 0.4.2

- Fix strict GCC `-Werror=format-truncation` failures in the Setup AP form by replacing oversized temporary-to-settings `snprintf` copies with checked, length-aware assignments.
- Reject malformed URL encoding, embedded NUL bytes and overlong form values instead of silently truncating Wi-Fi, LocalAI, weather, companion or QNAP settings.
- Preserve existing passwords and access tokens when their setup fields are intentionally left blank.
- Harden AP startup and HTTP handler registration, and remove misleading one-line control flow found by strict host compilation.
- Reject overlong microSD picture paths and labels cleanly instead of allowing implicit truncation.
- Keep the V1.1 RGB888 display, ESP-Hosted, audio, camera, QNAP, microSD and partition configuration unchanged.

## 0.4.1

- Fix the RGB888 build validation for LVGL 9.2.2 by checking its real Kconfig symbols (`CONFIG_LV_COLOR_DEPTH_24` and derived depth 24) instead of the unavailable `CONFIG_LV_COLOR_FORMAT_RGB888` symbol.
- Add direct microSD MP3 decoding with the official Espressif audio codec component pinned to 2.5.0 for pre-v3 ESP32-P4 silicon; keep PCM16 WAV playback and nested music folders.
- Add a shared FAT32 storage service, automatic `/music`, `/pictures`, `/photos` and `/playlists` folders, card capacity/free-space reporting and media counts.
- Add camera JPEG saving to `/photos`, JPEG browsing by file name and on-panel JPEG display from `/pictures` or `/photos`.
- Add explicit microSD status, picture-list and save-photo voice commands and Settings buttons.
- Pause music when Talk or vision is pressed, keep wake-phrase listening disabled during playback, and offer a Yes/No resume confirmation after silence or a completed interaction.
- Add UTF-8 long-file-name settings for FATFS and retain the proven V1.1 boot, display, Hosted Wi-Fi and RGB888 configuration.

## 0.4.0

- Restore the practical camera-assistant conversation flow with a dedicated Hector system prompt, local identity/greeting responses, bounded retry, reasoning-field detection and filtering of leaked `<think>`/analysis text before display or speech.
- Add immediate LocalAI TTS playback for assistant and local device-control replies, with chunked speech, WAV validation, clearer diagnostics and a calm, loyal, non-flirtatious voice profile.
- Add Settings hardware tests for the three-tone speaker path, PDM microphone plus local playback, SC2336 camera preview and the selected Hector TTS voice.
- Add persistent camera brightness, contrast, saturation, mirror and vertical-flip controls, including explicit local voice commands and on-demand vision capture.
- Add direct read-only QNAP SMB access through the optional Hector companion. The panel stores a dedicated NAS address, share, username, password and selected folders locally, then sends them only to the trusted LAN companion.
- Add QNAP folder discovery, multi-folder Quick Mix selection, network or microSD default source, M3U/M3U8 playlists, queue shuffle and a larger playback view with direct volume controls.
- Extend the Setup AP form with companion and QNAP configuration while keeping saved passwords out of generated HTML.
- Keep no-key Open-Meteo weather, anonymous local weather-station fallback, RGB888 display, V1.1 SDIO configuration and app-only updates unchanged.

## 0.3.2

- Switch the complete EK79007, DPI and LVGL display path from RGB565 to native RGB888 to remove the repeating fabric-like spatial-dither pattern seen on the V1.1 panel.
- Use two 40-line RGB888 LVGL draw buffers in PSRAM with the existing single scanout framebuffer and DMA2D copy path.
- Validate the resolved LVGL RGB888 Kconfig selection before publishing firmware.
- Remove all weather authentication fields from the touchscreen and HTTP setup portal; Open-Meteo and the local `/api/status` station endpoint are used without weather credentials.
- Add an optional WPA2 setup access point with a mobile-friendly configuration page at `http://192.168.4.1`. It starts automatically when no Wi-Fi is configured or a connection fails, and can be toggled from Settings.
- Add the HTTP server component and keep previous weather credentials only as cleared migration padding for existing NVS blobs.

## 0.3.1

- Fix the blank-screen startup failure caused by registering one unsupported 2 MiB LVGL TLSF pool.
- Register PSRAM as 32 independent 64 KiB pools, matching LVGL 9.2.2 allocator limits.
- Replace the invalid 256 KiB allocator probe with 24 simultaneous 24 KiB allocations across multiple pools.
- Adjust UI memory health checks for chunked pools while preserving the Elecrow-style single DPI framebuffer and partial double buffering.
- Keep the V1.1 MIPI DSI, EK79007, ESP-Hosted, touch, audio and installer configuration unchanged.

## 0.3.0

- Extend LVGL's builtin allocator with a dedicated 2 MiB PSRAM pool; check allocation and heap integrity during startup.
- Return to a V1.1 BSP-style single DPI framebuffer and two 60-line LVGL buffers with DMA2D copying; retain native RGB565 byte order.
- Build the home view separately from the splash; create settings, keyboard and color check on demand.
- Keep local motion at a 50 ms interval, remove large animated borders, gradients and whole-view slides.
- Log graphics memory at startup checkpoints, verify the first LVGL home render event and use a retained recovery marker for early UI panics.
- Preserve the validated V1.1 SDIO configuration, partition layout and app-only USB updates.

## 0.2.9

- Corrected the RGB565 byte order for the P4 DPI framebuffer; removed in-place byte swapping.
- Use two full PSRAM DPI framebuffers with LVGL direct rendering and synchronized frame exchange; no separate DMA2D partial-copy path.
- Refreshed the dark interface, gradient panels, animated voice orb, music level bars, weather illustrations and startup progress.
- Added a static RGB/white/black/gray display check in Settings. Preserved V1.1 boot, SDIO configuration, flash layout and local services.

## 0.2.8

- Fixed V1.1 EK79007 startup: use the panel reset/init sequence from Elecrow without the unsupported display on/off operation.
- Added a UART checkpoint after panel initialization and DMA/PSRAM heap diagnostics before LVGL allocation.
- Kept the verified low-memory ESP-Hosted configuration and existing flash layout unchanged.

## 0.2.7

- Addressed a pre-app_main ESP-Hosted SDIO mempool allocation crash on P4 silicon v1.3.
- Pinned ESP-Hosted 2.13.1; disabled preallocated transport pools and RX double buffering, preferred DMA-capable PSRAM, and reduced SDIO queues to eight.
- Corrected the Hosted 2.x Kconfig names and verified resolved V1.1 SDIO pins during the release build.
- Set the FreeRTOS tick to 1000 Hz and protected more internal memory for DMA and task stacks.
- Added heap diagnostics before display startup and before the assistant worker.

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
