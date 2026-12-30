# Hector | Local Desk AI Pro

A private, voice-first desktop assistant for the **Elecrow ESP32 P4-Advance HMI Display 7.0 V1.1 (SKU DHE04107D, 1024 x 600)**. Hector combines LocalAI conversation and on-demand camera vision with local music, weather, pictures, time and a graphical dashboard. It is an independent project by [Wojciech Lepczyński](https://lepczynski.it/).

**Project website and browser installer:** [local-desk-ai-p4.lepczynski.it](https://local-desk-ai-p4.lepczynski.it/)

![Illustrative preview of the Hector interface](web/assets/panel-preview.svg)

**Version 0.3.2 is a development preview for PCB V1.1 (DHE04107D, pre-3.0 P4 silicon) only.** Browser flashing, boot, touch and the main interface have been exercised on an ESP32-P4 silicon v1.3 device. This release changes the complete display path to RGB888 to remove the repeating fabric-like pattern seen with RGB565; that change, audio, camera and microSD still require physical validation. Check [hardware and USB installation notes](docs/HARDWARE.md) before flashing.

## What Hector does

- Speak with Hector using the Talk button. Replies use the built-in speakers; the default personality is calm and professional, with occasional dry humor.
- Optional configurable wake phrase (`Hey Hector`). Disabled by default. When enabled, the device records short chunks, applies an energy gate and sends speech-like chunks to your own LocalAI STT. This is experimental phrase matching, not an always-reliable hardware keyword model. No wake capture during music, TTS, settings or active requests. Tap Talk to pause music and start a conversation.
- On-demand camera capture and local vision model; voice commands such as “What do you see?” also request a frame.
- Native RGB888 scanout, a single DPI framebuffer with two partial LVGL buffers in PSRAM and DMA2D copying. RGB888 is used to avoid the visible spatial-dither pattern produced by the previous RGB565 path on flat colors. The interface includes an animated assistant orb, animated weather artwork and a built-in Settings > Display check screen.
- A persistent music dock with elapsed time, play/pause, next/previous, list of songs, M3U/M3U8 playlists, microSD and an amplitude-based decorative visualizer. The right pane expands the library without removing the assistant. Network music is converted to 16 kHz mono PCM; audio quality is intentionally limited in this preview. Playback on the panel does not require the AI model.
- Graphical current weather and a 24-hour forecast with eight 3-hour samples. Use [Open-Meteo](https://open-meteo.com/) directly, or optionally prefer the author's [ESP32 E-Paper Weather Station](https://github.com/lepczynski-cloud/esp32-e-paper-weather-station). No sensor values in the weather view. Time, timer, pictures and local server dashboard.
- Voice control of brightness, volume and wake mode. Explicit commands are parsed in firmware; there is no shell access or arbitrary model-driven execution. Music selected by voice needs a Yes/No confirmation. Touch selections play directly.
- Optional microSD (FAT32, `/music` directory, PCM16 WAV 8-48 kHz mono/stereo). The card is mounted at boot or when selecting microSD after a failed mount. Do not remove while mounted; restart after changing cards. Network playlist support is independent of SD.

## Getting started

1. Check the V1.1 PCB marking and SKU DHE04107D, and back up the original firmware. First install the V1.1 factory image, not the app-only update. Connect the UART0 data USB and provide adequate power. Enter BOOT mode, install and wait for flash verification; then press RESET manually. Full-chip erase is optional. See [USB installation and recovery](docs/HARDWARE.md#usb-installation).
2. Install or reuse your [LocalAI Docker backend](docs/LOCALAI_SETUP.md). Select chat, speech recognition, TTS and vision models. The settings use the same model IDs as the S3 and camera projects, with `alba` as an example voice. For Polish speech choose compatible models and voices.
3. Configure the network either on the touchscreen or through setup AP mode. With no saved Wi-Fi, or after a failed connection, Hector starts `Hector-Setup-XXXX`. Connect using password `hector1234`, open `http://192.168.4.1`, enter Wi-Fi and location, then save. You can also toggle the setup AP from Settings. For AI, enter the LocalAI private IPv4 address, port and model IDs. Save & Connect, then check Health. Wake mode is opt-in.
4. To use network music, pictures, host metrics and a synchronized clock, run the optional [Hector companion](docs/COMPANION.md) on your LAN. Configure the token and IP on the panel. QNAP can be mounted read-only using a dedicated NAS account. This is file-level playback, not a native Qmusic/Music Station login or access to Qmusic private playlists. Export/create M3U playlists in the shared folder.
5. Weather works with Wi-Fi alone and never asks for a weather token, login or password. Tap **Weather > Location**, enter a city or postal code and optional two-letter country code (default `Poznan`, `PL`). To prefer your station, enter only its private IPv4. Hector reads the anonymous, read-only `/api/status` endpoint and falls back to Open-Meteo when the station is unavailable, stale or incomplete. Clear the station address to always use Internet weather. [Weather setup](docs/WEATHER.md).

## Example commands

| Say | Result |
|---|---|
| Hey Hector | When enabled and idle, starts a five-second recording after recognizing the phrase |
| What do you see? | Capture one image for the vision model |
| Set volume to 40 percent | Save volume; apply it to the speaker |
| Set brightness to 65 percent | Save brightness; apply to the backlight |
| Play music | Ask which title or artist; then confirm a matching result |
| Play playlist evening | Look for a matching M3U playlist and request confirmation |
| Play SD jazz | Find a matching WAV on microSD |
| Yes / No | Confirm or cancel the pending music selection |
| Resume music / Next song | Resume or move within the current queue |
| Show weather | Show current weather and an eight-point forecast |
| Show picture mountains | Find a picture in the configured folder and display it |
| Show dashboard | Show up to six local server metrics |
| What time is it? | Display and announce synchronized local time |
| Set a timer for 5 minutes | Set a local monotonic timer (visual expiry) |

Use the Talk button while music is playing; it pauses first and does not automatically resume. The first matching song/playlist is proposed, not selected invisibly. For an exact selection choose an item in the library. English is the default, with a Polish speech mode and a limited Polish command vocabulary.

## Architecture

```text
                      Hector (ESP32-P4)
                touch | mic | speaker | camera
                   /          |           \
   LocalAI (Docker)       companion       weather station
   STT, LLM, TTS, vision  TCP 8090        HTTP /api/status
                                         or Open-Meteo HTTPS
                         music, pictures, time, dashboard
                            |       |
                         NAS share  local folders
                microSD WAV works without LocalAI or Wi-Fi
```

The setup access point is intended only for initial local configuration; disable it after use. Local services are limited to trusted private IPv4 networks. HTTP on the LAN is not encrypted. Internet weather uses HTTPS with certificate validation and sends only the selected location to Open-Meteo; time can be synchronized via public NTP. No AI inference or audio is sent to the weather provider. Never forward the panel services to the Internet. Device settings are stored in NVS and are not encrypted by this project. A normal app-only update keeps the partition layout and settings; the firmware migrates previous v1/v2/v3 settings blobs into the credential-free v4 layout. The companion token should be unique, generated locally and never committed.

## Firmware

The firmware targets ESP-IDF 5.5.4 and the pre-3.0 ESP32-P4 silicon family on PCB V1.1 (DHE04107D). Use the browser installer for factory installation or a compatible app-only update. See [hardware and USB installation](docs/HARDWARE.md). Source code is provided under the [MIT license](LICENSE).

## Related projects

<table>
  <tr>
    <td width="50%"><a href="https://local-desk-ai.lepczynski.it/"><img src="web/assets/projects/local-desk-ai.webp" alt="Original CrowPanel S3 assistant on a desk" width="480"></a><br>
      <strong>Local Desk AI (ESP32-S3)</strong><br>The original 7-inch touchscreen assistant with a shared local AI backend.<br><a href="https://local-desk-ai.lepczynski.it/">Project site</a> · <a href="https://github.com/lepczynski-cloud/crowpanel_AI_assistant">Source</a></td>
    <td width="50%"><a href="https://local-vision.lepczynski.it/"><img src="web/assets/projects/local-ai-camera.webp" alt="Actual Elecrow AI Camera Assistant device" width="480"></a><br>
      <strong>Local AI Camera Assistant</strong><br>A compact local AI companion that can see, listen and speak.<br><a href="https://local-vision.lepczynski.it/">Project site</a> · <a href="https://github.com/lepczynski-cloud/Elecrow-Local-AI-Camera-Assistant">Source</a></td>
  </tr>
  <tr>
    <td width="50%"><a href="https://crowpanel-rotary-buddy.lepczynski.it/"><img src="web/assets/projects/rotary-buddy.webp" alt="Actual CrowPanel Rotary Buddy device on a desk" width="480"></a><br>
      <strong>CrowPanel Rotary Buddy</strong><br>A rotary media controller and animated desktop companion.<br><a href="https://crowpanel-rotary-buddy.lepczynski.it/">Project site</a> · <a href="https://github.com/lepczynski-cloud/CrowPanel-Rotary-Buddy">Source</a></td>
    <td width="50%"><a href="https://pocket-arcade.lepczynski.it/"><img src="web/assets/projects/pocket-arcade.webp" alt="Illustrative preview of the six Pocket Arcade games" width="480"></a><br>
      <strong>CrowPanel Pocket Arcade</strong><br>Six touchscreen games, running without Wi-Fi or a backend.<br><em>Illustrative preview</em><br><a href="https://pocket-arcade.lepczynski.it/">Project site</a> · <a href="https://github.com/lepczynski-cloud/crowpanel-pocket-arcade">Source</a></td>
  </tr>
  <tr>
    <td width="50%"><a href="https://admintoolkit.lepczynski.it/"><img src="web/assets/projects/admin-toolkit.webp" alt="Actual Online Admin Toolkit application screenshot" width="480"></a><br>
      <strong>Online Admin Toolkit</strong><br>CIDR, chmod, cron, time zones and everyday administration tools.<br><a href="https://admintoolkit.lepczynski.it/">Project site</a> · <a href="https://github.com/lepczynski-cloud/admin-toolkit">Source</a></td>
    <td width="50%"><a href="https://asciicamera.lepczynski.it/"><img src="web/assets/projects/ascii-camera-studio.webp" alt="Actual ASCII Camera Studio application screenshot" width="480"></a><br>
      <strong>ASCII Camera Studio</strong><br>Convert camera input, photos and videos to ASCII art locally.<br><a href="https://asciicamera.lepczynski.it/">Project site</a> · <a href="https://github.com/lepczynski-cloud/ascii-camera-studio">Source</a></td>
  </tr>
</table>

- [ESP32 E-Paper Weather Station](https://github.com/lepczynski-cloud/esp32-e-paper-weather-station)
- [ESP32 PC Control Deck](https://github.com/lepczynski-cloud/ESP32-PC-Control-Deck)
- [ESP32 Admin Pocket Toolkit](https://esp32-admin-toolkit.lepczynski.it/)

[Blog](https://lepczynski.it/) · [YouTube](https://www.youtube.com/@WojciechLepczynski) · [More projects](https://github.com/lepczynski-cloud/)
