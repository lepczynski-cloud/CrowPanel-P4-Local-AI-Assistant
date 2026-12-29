# Validation

```text
HECTOR | Local Desk AI Pro 0.2.0
Source release validation

BASE
- P4 0.1.0, supplied S3 0.6.5 and camera 0.8.7 inspected.
- Weather station source inspected for actual /api/status schema.

PASSED
- C11 command parser and configurable wake phrase matching tests.
- C11 WAV parser tests.
- Companion integration tests: authenticated HTTP, song catalog, M3U playlist, real FFmpeg PCM stream, RGB565 image conversion, dashboard, path confinement.
- Synthetic P4 firmware export and release verification tests.
- Bash, POSIX shell, JavaScript and Python syntax checks.
- Local HTML assets, duplicate IDs and Markdown file links.
- Source-only archive, no GitHub workflows, private .env or binary firmware.
- Illustrative 1024x600 PNG preview rendered and inspected.

NOT VERIFIED
- Full ESP-IDF compilation, vendor hardware drivers, actual V2.0 device, USB flash, Cloudflare build, Docker image build, real QNAP and weather station connections.
- Wake uses energy-gated LocalAI STT text matching, not WakeNet; optional and disabled by default.
- QNAP integration uses an authenticated read-only share mounted on the companion host, not native Qmusic API. M3U/M3U8 playlists, 32 items per loaded queue.
- SD PCM WAV only; 16 kHz mono playback preview, not hi-fi. Hardware SD/hosted coexistence needs testing.
- Timer visual only; Polish speech needs configured models and command vocabulary is limited.
- Settings stored in NVS; LAN HTTP not encrypted. Target V2.0 only.
```
