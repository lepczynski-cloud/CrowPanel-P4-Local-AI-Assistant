# Local companion: music, pictures, clock and dashboard

The optional companion is independent of LocalAI. It uses Python, Pillow and FFmpeg in a separate CPU-only Docker container. It does not need a GPU, an AI model, the public Internet at runtime, or a Qmusic account on the ESP32 itself. It exposes a read-only API to trusted LAN clients. The panel accesses private IPv4 only, on port 8090. The Docker bind address must be the actual private interface. HTTP is not encrypted: use a trusted network and a dedicated token, never forward port 8090 externally.

## 1. Configure QNAP music and pictures

Create a NAS user with read-only permissions to the intended music share and no administrator permissions. Mount the share on the computer running the companion using its OS's SMB client and that user's username and password. Do not store credentials in this repository. For Linux, a CIFS mount with a root-owned credential file outside the repository is recommended. On Windows or macOS connect the SMB share with your OS and use a local folder that Docker Desktop can bind-mount. Some Docker Desktop/WSL setups cannot expose Windows mapped network drives to Linux containers; in that case use a supported host mount, a local synchronized folder, or run the companion on a Linux host with the NAS mounted. Verify that the container's non-root user (65534) can read the files. Do not make a NAS share public as a workaround.

This accesses the same media files, not Qmusic's private database or Favorites. The official Qmusic app signs into Music Station; no verified public playlist API was found. To use playlists, put UTF-8 `.m3u` or `.m3u8` files within the music root, containing paths relative to each playlist's directory. The companion excludes network URLs, absolute paths and paths outside the music root. Example layout:

```text
music/
  Album/01 - Track.mp3
  Album/02 - Track.flac
  evening.m3u
pictures/
  Mountains.jpg
```

`evening.m3u`:

```text
#EXTM3U
Album/01 - Track.mp3
Album/02 - Track.flac
```

## 2. Start the optional container

Go to `backend/companion`. Copy `.env.example` to `.env` and set your LAN IP, a random token of at least 16 characters, and the two absolute local/mounted directory paths. Generate a token with `python -c "import secrets; print(secrets.token_hex(24))"`. Use absolute paths and quote values containing spaces. Create a readable `config` directory. Run:

```bash
docker compose up --build -d
```

Copy the token into Hector Settings, set the companion IPv4 (leave blank if it is the LocalAI host), save, and choose Library > Songs or Playlists. Check Health for LocalAI separately. Restrict access to port 8090 in the host firewall. The companion is read-only, with both media mounts read-only. Secrets, generated dashboard files and `.env` are ignored by Git.

For debugging from the host, request `/v1/time` or `/v1/catalog?kind=music` with `Authorization: Bearer <your token>`. Do not paste the token into logs or issue reports.

## 3. Music behavior

Network playback supports MP3, FLAC, WAV, OGG/Opus, M4A, AAC and WMA as accepted by FFmpeg. The gateway streams signed 16-bit little-endian mono PCM at 16000 Hz and converts on demand. The audio path intentionally prioritizes reliable compatibility with the same microphone clock over hi-fi audio or stereo. Pause/resume restarts from the last whole second, not sample-accurately. The queue holds up to 32 entries; playlists longer than 32 items play the first 32. Catalog pages support up to 5000 recognized files and 32 entries per page. Tracks advance automatically within the queue. Track display uses the filename stem, not ID3 tags. While playing music the wake phrase is suspended, and clicking Talk pauses the music. Select Play or say Resume music to continue. The amplitude display is based on actual PCM level with decorative variation, not a frequency spectrum or BPM estimator.

microSD is separate and does not need the companion: FAT32, WAV PCM16 at 8-48 kHz, mono/stereo. Place music under `/music`. Files are resampled/mixed to the same 16 kHz output. Up to 32 matching WAV files are listed; card is not formatted by firmware. Power down before removing the card. MP3 on microSD, SD playlists and artwork are not implemented in this version.

## 4. Pictures and dashboard

The picture command finds the first matching filename or relative path. Supported formats: JPEG, PNG, BMP, WebP. Pillow resizes and letterboxes to 588 x 294 RGB565, then the panel renders the result with LVGL Canvas. Files never leave the LAN. A gallery list is planned; no arbitrary URLs or directory browsing are exposed.

For a generic dashboard, copy `config/dashboard.example.json` to `config/dashboard.json` and populate it with your own trusted exporter. Format:

```json
{
  "updated_at": 0,
  "cards": [
    {"label": "CPU", "value": "32 %", "percent": 32},
    {"label": "NAS", "value": "Online"}
  ]
}
```

`updated_at` is Unix epoch seconds; omit it for static values. The panel displays up to six cards; optional `percent` drives the graphic bar. Example values are illustrative. To populate actual host metrics, install psutil in a local virtual environment and launch the included host exporter on the actual server (not inside the companion container):

```bash
python -m venv .metrics-venv
# Activate the virtual environment appropriate to your OS first.
python -m pip install psutil
python export_host_metrics.py --once
# Or run in a terminal to refresh every 15 seconds:
python export_host_metrics.py
```

The exporter writes CPU, RAM, disk, host uptime and optional NVIDIA GPU/VRAM data. The panel fetches a fresh snapshot when selecting Dashboard or requesting it by voice. Older timestamped data is marked stale; the dashboard is not an embedded browser or Grafana screenshot.

The companion also exposes a local clock source. Hector synchronizes after connecting and periodically while idle. It uses the configured POSIX timezone (default Central European time). A clock without a valid time source displays `--:--` rather than guessing; physical RTC use is planned.

## 5. Weather station

Hector reads `http://STATION_IP/api/status`, using the actual JSON contract from the author's weather station repository (`weather`, `local`, `remote`, `valid`, `temperatureC`, `humidityPercent`, `ageSeconds`). The checked station version provides this read-only endpoint without authentication. Leave optional credentials empty unless your deployment requires them; a token is sent as Bearer, otherwise optional username/password as Basic. No admin tokens or configuration writes are required. The panel displays the weather provider temperature, local DHT reading, humidity and up to three or more remote readings depending on availability, within six cards. Old remote measurements are marked; a missing/invalid reading is not shown as zero.

## Local HTTP contract

All companion endpoints require the bearer token. No endpoint executes commands or accepts a client-supplied path. `GET /v1/catalog?kind=music|playlists|pictures&q=...&offset=0` returns opaque IDs, titles and bounded catalog pages; `GET /v1/playlist?id=...` returns tracks; `GET /v1/pcm?id=...&start=0` streams raw PCM; `GET /v1/picture?id=...` returns exact-size RGB565; `GET /v1/dashboard` returns cards; `GET /v1/time` returns epoch. Direct music authorization is handled by the host mount. For private Qmusic playlists a tested, documented adapter is a future task.
