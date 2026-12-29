# Development roadmap and research

The current preview targets one known hardware revision and keeps actions constrained to local operations. The architecture is inspired by the following publicly documented projects; no third-party implementation was copied verbatim.

- [XiaoZhi ESP32](https://github.com/78/xiaozhi-esp32): wake word, audio service, camera and constrained device-side tools. Hector uses its own LocalAI API and firmware command dispatcher instead of the cloud-default protocol. A dedicated AFE with VAD and echo cancellation is a useful next step.
- [ESP-SR](https://github.com/espressif/esp-sr): WakeNet and AFE for the P4. A genuinely on-device “Hey Hector” detector needs a supported/trained model. Text-configurable wake in 0.2 uses energy gating plus LAN STT as an experimental alternative. It does not claim WakeNet performance.
- [LVGL demos](https://github.com/lvgl/lvgl/tree/master/demos/music): music-list layout, touch controls and visualization. Use LVGL native widgets and preallocated image buffers rather than running a browser on the MCU. Future: album artwork, fullscreen music mode, progress/duration metadata and smooth spectrum.
- [Elecrow V2.0 SDMMC lesson](https://www.elecrow.com/wiki/P4_V2_IDF_08_SD_Card_Reading.html) and [WAV playback](https://www.elecrow.com/wiki/P4_V2_IDF_12_SD_Music_Playback.html): 1-bit SD bus and local PCM playback.
- [ESP-Hosted SD + Wi-Fi example](https://components.espressif.com/components/espressif/esp_hosted/versions/2.12.3/examples/host_sdcard_with_hosted): P4 slot 0 for SD, slot 1 for hosted C6. Must verify actual coexistence on Elecrow V2.0.
- [QNAP Qmusic tutorial](https://www.qnap.com/en/how-to/tutorial/article/how-do-i-play-my-music-through-qmusic): browsing songs, albums, artists, playlists and mini-player. File-level integration is implemented via a read-only NAS mount; native Qmusic private playlists are not.
- [Author's E-Paper Weather Station](https://github.com/lepczynski-cloud/esp32-e-paper-weather-station): source inspected for actual `/api/status` schema.

## Next after hardware bring-up

1. Verify P4 display/touch, audio/codec, C6 connectivity, camera sensor and microSD together. Exercise concurrent streaming and music interruption, NVS upgrade and recovery.
2. Improve wake detection with an on-device trained phrase model or a streaming local detector; voice activity detection, shorter endpointing and user-interruptible TTS.
3. Native media decoding at higher sample rates, playlists >32 tracks, metadata/album art, SD MP3 and shuffle/repeat. Native authenticated Music Station integration only when its API can be verified against a real NAS.
4. Local notes, multiple timers with audio notifications, calendar from a user-configured read-only source, QR/OCR, camera snapshot gallery, idle clock and ambient display. Add actual RTC integration and scheduled display dimming.
5. Additional scoped read-only dashboard providers, optionally lightweight local DevOps metrics and service health cards. A general action API or smart home control is not included in 0.2.0.
