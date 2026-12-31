# Third-party components

Project code and site structure build on Wojciech Lepczyński's existing MIT-licensed projects. The firmware uses ESP-IDF, ESP-Hosted, Espressif registry LCD, touch, LVGL port, video and ESP Audio Codec components, LVGL, cJSON, mbedTLS and FreeRTOS. Their source and license notices are supplied by the upstream SDK and component manager. This repository does not bundle the SDK, vendor binary firmware, model weights, or proprietary voices. The website uses the pinned Espressif esptool-js 0.7.1 bundle (Apache-2.0) on user request. The bundle is fetched from the official npm package during the website build. The LocalAI helper downloads the official upstream Compose file. The optional Hector companion uses Python, Pillow, FFmpeg and smbprotocol for read-only local media access and SMB playback. Review the upstream licenses for redistributed binaries and models.

- https://github.com/espressif/esp-idf
- https://github.com/espressif/esp-hosted
- https://github.com/espressif/esp-adf-libs/tree/master/esp_audio_codec
- https://components.espressif.com/
- https://github.com/lvgl/lvgl
- https://github.com/espressif/esptool-js
- https://github.com/mudler/LocalAI
- https://ffmpeg.org/
- https://python-pillow.github.io/
- https://github.com/jborean93/smbprotocol

## Espressif JPEG fallback decoder

- [esp_jpeg](https://components.espressif.com/components/espressif/esp_jpeg), Apache License 2.0, provides scaled software decoding when an on-card JPEG is too large or unsuitable for the ESP32-P4 hardware decoder.

## Weather data

Current conditions and forecast: [Open-Meteo](https://open-meteo.com/) (CC BY 4.0 data attribution; public free API is for non-commercial use under its [terms](https://open-meteo.com/en/terms)). Location lookup uses Open-Meteo geocoding, based on GeoNames. Weather icons are drawn by the firmware and require no downloaded images.

## Espressif audio codec

Direct microSD MP3 decoding uses `espressif/esp_audio_codec` 2.5.0. Its source headers and binary libraries use the Espressif Modified MIT License and may be used only with Espressif products. The component is downloaded by the ESP-IDF component manager and is not stored in this repository.
