# Changelog

## 0.2.5
- Replace browser flashing dialog with a pinned Espressif loader, explicit per-address write and MD5 verification progress, and manual restart.
- Check silicon revision, security state, flash capacity and existing partition table before writing; full erase is optional.
- Export separate recovery binaries and a recovery ZIP; validate firmware headers, partition layout and file checksums.
- Log startup stages and stop on a display initialization failure instead of intentionally restarting in a loop.


## 0.2.4 (development preview)

- Retarget the project to the DHE04107D PCB V1.1 and pre-3.0 ESP32-P4 silicon.
- Use I2S0 PDM mono capture and I2S1 NS4168 output; software volume and serialized audio access.
- Enable 3.3 V LDO4 and use a conservative SD card clock.
- Verify silicon revision headers and label the browser installer for V1.1 only. First installation requires the matching factory image.

## 0.2.3 (development preview)

- Validate private IPv4 addresses without relying on socket declarations or lwIP compatibility macros.
- Set the project website to https://local-desk-ai-p4.lepczynski.it/.

## 0.2.2 (development preview)

- Align EK79007 display initialization with the pinned driver API.
- Clarify C control flow in display, audio, HTTP, media, weather and UI code.
- Expand the related-project gallery on the website and README; simplify documentation.

## 0.2.1

- Direct Open-Meteo weather with editable location and optional station fallback.
- Graphical conditions and eight forecast samples; no local sensor readings.
- Wi-Fi-only weather, verified HTTPS, clock synchronization and settings migration.

## 0.2.0

- Hector voice assistant, configurable wake phrase and music dock.
- Local camera vision, playlists, microSD WAV, weather, timer, pictures and dashboard.
- Optional companion service for network media and host metrics.

## 0.1.0

- Initial ESP32-P4 V2.0 development preview.
