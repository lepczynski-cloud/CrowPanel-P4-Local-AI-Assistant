# Changelog

## 0.2.1 (development preview)

- Fix build-only SDK installation: skip hardware-only OpenOCD and RISC-V GDB in the private ESP-IDF checkout; pin Python 3.12.12. The compiler, ROM ELF tools and installer verification are retained.
- Direct Open-Meteo weather and city/postal-code geocoding over verified HTTPS; optional read-only E-Paper Weather Station preferred when valid, otherwise online fallback.
- Dedicated graphical weather view, current conditions and eight forecast samples at 3-hour intervals; station sensor readings deliberately excluded.
- Default location Poznan, PL (same as the weather-station project), editable directly from Weather > Location. Weather loads on connect and refreshes every 15 minutes while displayed.
- Wi-Fi-only weather mode, NTP time for HTTPS, v1/v2 settings migration and an explicit stale/unavailable state.
- Host parser and build-policy tests; complete ESP-IDF build and physical hardware remain unverified.

## 0.2.0 (development preview)

- Voice-first Hector UI with permanent music dock, graphical cards, clock and image rendering.
- Configurable optional STT-based wake phrase, disabled during music and active interactions.
- Deterministic EN/PL device commands, Yes/No music confirmation, voice-driven search and playback.
- Separate companion container for file-based network media, playlists, pictures and local clock/dashboard; optional host metrics publisher.
- FAT32 microSD WAV playback, station read-only integration, local timer.
- Settings migration, retained app-only browser update workflow and no GitHub Actions.
- Host-side unit and HTTP tests; full target build and hardware remain unverified.

## 0.1.0

- Initial ESP-IDF P4 V2.0 hardware preview, LocalAI chat/voice/vision and static installer.
