# Hector | Local Desk AI Pro

A private, voice-first desktop assistant for the **Elecrow ESP32 P4-Advance HMI Display 7.0 V1.1**, SKU **DHE04107D**, 1024 x 600. Hector combines LocalAI conversation, on-demand camera vision, spoken replies, local music, weather, pictures, time and graphical server information.

**Project website and browser installer:** [local-desk-ai-p4.lepczynski.it](https://local-desk-ai-p4.lepczynski.it/)

![Illustrative preview of the Hector interface](web/assets/panel-preview.svg)

> **Hardware warning:** version 0.4.10 targets PCB V1.1 and pre-3.0 ESP32-P4 silicon only. Do not install it on the newer V2.0 board. Read [hardware and USB installation notes](docs/HARDWARE.md) before the first flash.

## Highlights

- **Safer updates from older releases:** saved settings are migrated in PSRAM instead of on the main task stack, and optional media/decoder services start only after the home screen is rendered. A retained startup marker prevents an early panic from becoming an endless splash/restart loop.
- **Natural local assistant:** Hector identifies himself as a local virtual assistant and returns only the final answer. Internal model reasoning, `<think>` blocks and common planning text are filtered before display or speech.
- **Jarvis-like personality:** calm, loyal, practical and concise, with occasional dry humor. Hector is not flirtatious and does not use sexual jokes.
- **Spoken replies:** LocalAI TTS is played through the panel speakers. Long answers are split into natural chunks. Press Talk, Yes, No or Clear while Hector is speaking to stop playback and accept the new request. The firmware supports `/v1/audio/speech` and a guarded `/tts` route fallback. TTS WAV playback supports PCM16, PCM24, PCM32 and IEEE float32 at 8–48 kHz, mono or stereo.
- **Voice and touch:** use the Talk button or enable the configurable wake phrase, default `Hey Hector`. Wake listening is disabled during music playback and in Settings. Pressing Talk during music pauses the track; after the interaction Hector offers a Yes/No resume confirmation.
- **Camera vision and local preview:** ask “What do you see?” to send one captured frame to the local vision model, or open a persistent local camera preview that refreshes several times per second and stops automatically after one minute.
- **Device control:** voice commands can change speaker volume, display brightness, camera brightness, contrast, saturation, mirror and vertical flip.
- **Hardware diagnostics:** Settings includes Speaker tones, Mic + playback, Camera preview and Hector voice tests, plus microSD status, camera-photo saving and picture browsing.
- **Music:** choose QNAP/network music or microSD, play MP3 and PCM16 WAV files from nested `/music` folders, browse songs and QNAP M3U/M3U8 playlists, select several NAS folders as a Quick Mix, shuffle playback, seek backward or forward by 15 seconds, and open the music-only Sound menu for bass, midrange and treble controls.
- **Weather without credentials:** current weather and a 24-hour forecast use Open-Meteo without API keys, logins or tokens. An optional local station can be read anonymously from `/api/status`.
- **Setup access point:** when Wi-Fi is missing or fails, Hector can start `Hector-Setup-XXXX` for configuration from a phone or laptop.
- **Modern local UI:** RGB888 output, animated assistant orb, animated weather artwork, music visualizer, direct LocalAI resource dashboard cards (no companion needed) and an integrated display test.

## Hardware tests

Open **Settings > Hardware tests**:

| Test | What it checks |
|---|---|
| Speaker tones | I2S output, NS4168 amplifier path and software volume |
| Mic + playback | PDM microphone recording followed by local playback |
| Camera preview | Persistent SC2336 local preview, current camera controls and repeated frame rendering |
| Hector voice | LocalAI TTS model, selected voice and speaker playback |

Use **Voice sound** in Settings to adjust pitch/speed (80-110%) and warmth (0-100%). Lower pitch also slows speech; warmth softens high frequencies. Select **Apply & test voice** to save the edited TTS model, voice ID, language, volume and pitch/warmth profile, then hear it immediately. **Hector voice** remains available as a separate test button. Music and microphone tests are unaffected. For Pocket TTS, try the `javert` or `marius` voice ID if supported by your installed model.

Run the tests in that order. Tests open a result or preview dialog within Settings. Close the dialog to return to the same settings view. Tap a text field briefly to open the keyboard; scrolling does not open it. If Speaker tones works but Hector voice does not, check the TTS model ID, voice ID and LocalAI logs. If Mic + playback is very quiet, check the microphone cable and PDM path before testing speech recognition.

## Assistant behavior

Hector uses the same practical interaction pattern as the camera assistant project, adapted to a professional desk-assistant personality:

- short answers by default;
- spoken replies when **Speak replies** is enabled; the startup greeting is text-only;
- local silence detection before sending audio to STT;
- one bounded retry if a model returns reasoning but no final answer;
- local responses for identity, greetings, thanks and device controls;
- no arbitrary execution of model-generated commands;
- direct voice-selected music playback and Yes/No confirmation when resuming interrupted music;
- no false claim that a setting or action succeeded when firmware did not confirm it.

Example commands:

| Say | Result |
|---|---|
| Who are you? | “I’m Hector, your local virtual assistant...” |
| Set volume to 40 percent | Save and apply speaker volume |
| Volume up / quieter | Adjust volume by 10 percent |
| Set brightness to 65 percent | Save and apply display brightness |
| Set camera contrast to 60 percent | Save and apply a camera control |
| Mirror the camera | Enable horizontal camera flip |
| What do you see? | Capture one image for the vision model |
| Open camera / show me what I look like | Start a fluid local camera preview for up to one minute |
| Take a photo | Review a capture, then choose Save or Retake |
| Play music | Resume the current queue or start the default library, falling back to microSD if needed |
| Play music from microSD | Start the SD music library without first opening Library |
| Play music from QNAP | Start the configured network music library |
| Play playlist evening | Find a matching M3U/M3U8 playlist |
| Play SD jazz | Find a matching MP3 or WAV file in `/music` and its subfolders |
| Shuffle on | Randomize the current or next queue |
| Show microSD status | Display card presence, capacity, free space and media counts |
| Save a photo | Capture one camera JPEG into `/photos` |
| Show pictures / Show me photos from my SD card | Open the paged JPEG gallery from `/pictures` and `/photos` |
| Show picture number 2 | Open the numbered item on the current gallery page |
| Show picture sunset | Display the uniquely matching JPEG from microSD, or fall back to the companion |
| Show dashboard / Show me the AI server status | Read metrics directly from the configured LocalAI server |
| Show weather | Display weather for the configured location |
| Show weather in London | Request weather for another location without changing saved settings |
| Show clock / what time is it? | Display and announce synchronized local time |
| Set a timer for 5 minutes | Start a local visual timer |

## Companion, dashboard, QNAP and music

### LocalAI dashboard (no additional container)

Select **Dashboard**, or say `Show me the AI server status`. Hector uses the already configured LocalAI host, port and API token to read `/api/resources`, `/system` and `/version`. No additional installation, container, exporter or dashboard JSON file is necessary. Tap Dashboard again to refresh. The six cards prioritize CPU, server RAM, GPU/offload information, configured chat model, live token throughput and server disk free space. Available cards depend on the response; missing values are not invented. The title includes the LocalAI version and number of loaded models when provided.

The metrics reflect the environment visible to LocalAI. Under Docker Desktop, CPU, RAM and disk figures may describe the Linux VM/container environment rather than the Windows host. GPU is shown only when detected by the API; `CPU only` indicates the configured loaded chat model reports zero GPU layers. Live throughput is a sample from the API, not a benchmark. A token with sufficient permissions is required if those endpoints are protected.

### Optional companion and QNAP

The optional [Hector companion](docs/COMPANION.md) remains available for network music, NAS folders, network images, clock and custom dashboard fallback. It is not needed for direct LocalAI monitoring or microSD media. A host-side exporter is optional for exact Docker/host metrics if using the companion dashboard.

Configure these values on the panel or through Setup AP:

- companion private IPv4 and access token;
- QNAP private IPv4;
- SMB shared-folder name;
- dedicated QNAP username and password;
- one or more music folders.

After saving, choose **Discover / select QNAP folders**. Selected folders are stored as a semicolon-separated Quick Mix. Leave the folder list blank to scan the entire share. Enable **Shuffle by default** for random playback across selected folders.

Named playlists are standard `.m3u` or `.m3u8` files stored inside the music share. Playlist entries must use relative paths. Hector does not use the private Qmusic or Music Station API.

The companion accesses the SMB share read-only. Credentials are stored locally in the panel NVS and sent only to the companion over the trusted LAN. The current LAN transport is HTTP, so do not expose it to untrusted networks or the Internet.

### microSD

Use **FAT32**, not NTFS. The firmware does not format cards automatically. A single primary FAT32 partition with 16 KiB or 32 KiB allocation units is the safest choice. Insert or remove the card only while the panel is powered off.

On first successful mount Hector creates:

```text
/music       MP3 and PCM16 WAV files; subfolders are supported
/pictures    JPEG images copied by the user
/photos      JPEG captures saved by the camera
/playlists   reserved for future on-card playlist editing
```

Direct playback supports MP3 and PCM16 WAV. WAV may be mono or stereo at 8 to 48 kHz; the firmware converts it to the panel's 16 kHz mono output path. Up to 32 matching tracks are shown at once. Folder names are included in search, so a command such as `Play SD jazz` can select files placed in `/music/Jazz`. The main Play button starts the default source when no queue exists. An explicit SD request never falls back to the network.

Settings shows whether the card is mounted, total and free space, and the number of music and JPEG files. Use **Refresh card** to rescan a mounted card. Hector also periodically rescans while idle. The photo review dialog allows saving a timestamped capture to `/photos` or retaking it. The **Photos** button in the music dock or **Browse pictures** in Settings opens a numbered gallery, six files per page, with previous/next arrows. Tap an entry or say `Show picture NAME` or `Show picture number 2`. The pinned Espressif libjpeg-turbo component decodes baseline, progressive, grayscale and CMYK JPEGs into a scaled RGB565 preview, with a 12 MiB file limit, 40 megapixel header limit and a 12 MiB progressive coefficient budget. Extremely large progressive files should be resized or saved as baseline JPEG. The gallery is a file list, not a thumbnail grid. Music Library highlights the current track.

Use **-15s** and **+15s** in the bottom dock to seek in the selected track. During playback the player resumes automatically at the new position; paused music stays paused. Direct WAV seeking uses its data offset, MP3 seeking decodes and skips frames from the beginning (long files may take longer), and network seeking uses the companion PCM start offset. Select **Sound** for live bass, mid and treble shaping (-6 to +6 dB), with Flat, Warm and Clear presets. Save stores the music profile in a separate NVS key, and Cancel restores the previous values. The settings do not change voice, microphone or speaker-tone diagnostics. Sound output still uses the panel's existing 16 kHz mono playback path.

Network formats such as FLAC, AAC, M4A, OGG, OPUS and WMA remain available through the companion and FFmpeg. Named M3U/M3U8 playlists are currently read from the network/QNAP library, not from the microSD `/playlists` folder.

## Weather

Weather configuration contains only:

- city or postal code;
- optional two-letter country code;
- optional private IPv4 of the local weather station.

No weather token, login, password or API key is used. If a local station is configured, Hector tries `http://STATION_IP/api/status` first and falls back to Open-Meteo when local data is unavailable, stale or incomplete. See [weather setup](docs/WEATHER.md).

## Setup AP

When no valid Wi-Fi configuration exists, or when connection fails, Hector can start:

```text
SSID: Hector-Setup-XXXX
Password: hector1234
Address: http://192.168.4.1
```

The local form configures Wi-Fi, LocalAI, weather, the companion and QNAP music. Password fields are never prefilled into the HTML form. A blank password field keeps the previously saved value.

## LocalAI

Hector expects OpenAI-compatible LocalAI endpoints:

```text
/v1/models
/v1/chat/completions
/v1/audio/transcriptions
/v1/audio/speech
```

Typical model IDs used by the existing local projects are:

```text
Chat: gemma-4-e2b-it-qat-q4_0
Vision: moondream2-20250414
STT: whisper-1
TTS: pocket-tts
Voice: alba
```

Use the exact IDs returned by your own `/v1/models`. Pocket TTS is intended for English; select a compatible Polish TTS model if Polish replies are enabled. See [LocalAI setup](docs/LOCALAI_SETUP.md).

## Architecture

```text
                       Hector ESP32-P4
              touch | microphone | speakers | camera
                    /          |             \
       LocalAI on Docker   Hector companion   weather
       STT / chat / TTS    TCP 8090            station or
       / vision             |                  Open-Meteo
                            +-- QNAP SMB music
                            +-- M3U/M3U8 playlists
                            +-- network pictures / optional dashboard / time

       microSD MP3/WAV and JPEG gallery work without LocalAI or the companion
```

## Safety and privacy

- AI inference, speech and vision remain on the configured local LocalAI server.
- Camera capture and vision are on demand. The optional live preview stays entirely on the panel, is not sent to LocalAI or the network, and stops explicitly or after one minute.
- Wake listening is opt-in and disabled during music and Settings. Pressing Talk pauses music and a silent or completed interaction can offer a Yes/No resume prompt.
- Local service addresses must use private IPv4 ranges.
- Setup AP should be disabled after configuration.
- Settings are stored in NVS and are not encrypted by this project.
- Use a dedicated read-only QNAP account and never forward the companion port to the Internet.

## Firmware and source

The firmware targets ESP-IDF 5.5.4 and the pre-3.0 ESP32-P4 silicon family on PCB V1.1. Use the browser installer for factory installation or a compatible app-only update. Source code is released under the [MIT license](LICENSE).

## Related projects

<table>
  <tr>
    <td width="50%"><a href="https://local-desk-ai.lepczynski.it/"><img src="web/assets/projects/local-desk-ai.webp" alt="Original CrowPanel S3 assistant" width="480"></a><br><strong>Local Desk AI (ESP32-S3)</strong><br>The original 7-inch touchscreen assistant.<br><a href="https://local-desk-ai.lepczynski.it/">Project site</a> · <a href="https://github.com/lepczynski-cloud/crowpanel_AI_assistant">Source</a></td>
    <td width="50%"><a href="https://local-vision.lepczynski.it/"><img src="web/assets/projects/local-ai-camera.webp" alt="Elecrow Local AI Camera Assistant" width="480"></a><br><strong>Local AI Camera Assistant</strong><br>A compact local assistant that can see, listen and speak.<br><a href="https://local-vision.lepczynski.it/">Project site</a> · <a href="https://github.com/lepczynski-cloud/Elecrow-Local-AI-Camera-Assistant">Source</a></td>
  </tr>
  <tr>
    <td width="50%"><a href="https://crowpanel-rotary-buddy.lepczynski.it/"><img src="web/assets/projects/rotary-buddy.webp" alt="CrowPanel Rotary Buddy" width="480"></a><br><strong>CrowPanel Rotary Buddy</strong><br>A rotary media controller and animated desktop companion.<br><a href="https://crowpanel-rotary-buddy.lepczynski.it/">Project site</a> · <a href="https://github.com/lepczynski-cloud/CrowPanel-Rotary-Buddy">Source</a></td>
    <td width="50%"><a href="https://pocket-arcade.lepczynski.it/"><img src="web/assets/projects/pocket-arcade.webp" alt="CrowPanel Pocket Arcade preview" width="480"></a><br><strong>CrowPanel Pocket Arcade</strong><br>Six offline touchscreen games.<br><a href="https://pocket-arcade.lepczynski.it/">Project site</a> · <a href="https://github.com/lepczynski-cloud/crowpanel-pocket-arcade">Source</a></td>
  </tr>
</table>
