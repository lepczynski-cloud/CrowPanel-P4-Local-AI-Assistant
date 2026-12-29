# Third-party components

Project code and site structure build on Wojciech Lepczyński's existing MIT-licensed projects. The firmware uses ESP-IDF, ESP-Hosted, Espressif registry LCD, touch, LVGL port, codec and video components, LVGL, cJSON, mbedTLS and FreeRTOS. Their source and license notices are supplied by the upstream SDK and component manager. This repository does not bundle the SDK, vendor binary firmware, model weights, or proprietary voices. The website loads ESP Web Tools only on user request. The LocalAI helper downloads the official upstream Compose file. Review the upstream licenses for redistributed binaries and models.

- https://github.com/espressif/esp-idf
- https://github.com/espressif/esp-hosted
- https://components.espressif.com/
- https://github.com/lvgl/lvgl
- https://github.com/esphome/esp-web-tools
- https://github.com/mudler/LocalAI
