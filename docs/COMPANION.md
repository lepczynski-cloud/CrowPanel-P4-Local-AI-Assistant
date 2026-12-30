# Local companion: QNAP music, pictures, clock and dashboard

The optional companion is independent of LocalAI. It is a small CPU-only Docker service using Python, Pillow, FFmpeg and `smbprotocol`. It does not need a GPU or an AI model. Hector talks to it only over a trusted private LAN on port 8090. The API is read-only and requires a separate companion token. HTTP is not encrypted, so never expose port 8090 to the Internet or an untrusted Wi-Fi network.

## 1. QNAP access

Create a dedicated QNAP user with read-only access to the intended music share and no administrator permissions. Configure these values in Hector Settings or the Setup AP:

- companion private IPv4 and access token;
- QNAP private IPv4;
- SMB share name, for example `Multimedia`;
- dedicated QNAP username and password;
- optional selected music folders.

The panel sends the SMB credentials only to the companion for the current local request. The companion keeps them in memory long enough to establish the SMB session. It does not write them to disk or logs. LocalAI and weather services never receive them. The credentials remain stored in the panel's NVS, which is not encrypted by this project.

A host-mounted music directory remains available as an optional fallback. It is useful when the companion already runs on a machine that mounts the QNAP share. Set `MUSIC_DIR` and `PICTURES_DIR` in `.env`; otherwise the default local folders are empty. Direct SMB access does not require the NAS to be mounted on the Docker host.

This accesses media files in the SMB share, not the private Qmusic/Music Station database, Favorites or account playlists. No verified public Qmusic playlist API is used.

## 2. Start the companion

Go to `backend/companion`, copy `.env.example` to `.env`, set the private bind address and generate a random token of at least 16 characters:

```bash
python -c "import secrets; print(secrets.token_hex(24))"
docker compose up --build -d
```

Example `.env`:

```text
HECTOR_BIND_IP=192.168.1.10
HECTOR_TOKEN=replace-with-a-long-random-token
MUSIC_DIR=./media/music
PICTURES_DIR=./media/pictures
```

Copy the same token into Hector Settings. Leave the companion address empty only when it runs on the same private IPv4 as LocalAI. Restrict TCP port 8090 in the host firewall to your trusted LAN.

## 3. Select folders and play music

In Settings, save the QNAP address, share and credentials, then choose **Discover / select QNAP folders**. Hector lists folders up to four levels deep. Selecting several folders creates a persistent **Quick Mix**. Leave the selection empty to scan the entire share.

The Quick Mix is not a named playlist editor. For named playlists, create standard UTF-8 `.m3u` or `.m3u8` files inside the QNAP share. Entries must be relative to the playlist file and must stay inside the share. Absolute paths, network URLs and path traversal are rejected. Example:

```text
Music/
  Jazz/01 - Track.mp3
  Jazz/02 - Track.flac
  evening.m3u8
```

`evening.m3u8`:

```text
#EXTM3U
Jazz/01 - Track.mp3
Jazz/02 - Track.flac
```

Network playback supports MP3, FLAC, WAV, OGG/Opus, M4A, AAC and WMA when FFmpeg can decode them. The companion converts audio on demand to signed 16-bit mono PCM at 16 kHz for the panel. This favors reliable embedded playback over hi-fi stereo. The queue holds up to 32 tracks. Shuffle keeps the selected first track and randomizes the remaining queue.

While music is playing, wake-phrase listening is suspended. Pressing Talk pauses playback. After silence or a completed non-music interaction, Hector shows a Yes/No confirmation asking whether playback should resume. The large player provides previous, play/pause, next, shuffle, volume down and volume up controls.

## 4. microSD

The microSD source is independent of the companion and LocalAI. Use FAT32, not NTFS, and power down before inserting or removing the card. Hector creates `/music`, `/pictures`, `/photos` and `/playlists`.

Place MP3 or PCM16 WAV files anywhere under `/music`; nested folders are included in browsing and voice search. WAV may be mono or stereo at 8 to 48 kHz. MP3 is decoded on the ESP32-P4 with the official Espressif audio codec 2.5.0 and both formats are resampled/mixed to the panel's 16 kHz mono output path. Up to 32 matching tracks are listed at once.

Place JPEG images under `/pictures`. Camera captures are saved as timestamped JPEG files under `/photos`. The panel reports total/free space and media counts, lists matching JPEG file names and can display a uniquely matching image. The embedded gallery currently supports JPEG only; thumbnail grids and on-card M3U/M3U8 parsing are not implemented. The `/playlists` folder is reserved for that future feature.

## 5. Pictures and dashboard

The picture command searches the optional local pictures directory mounted into the companion. Supported formats are JPEG, PNG, BMP and WebP. Pillow resizes and letterboxes the image to 588 x 294. Files stay on the LAN. QNAP picture browsing is not enabled in this release.

For a graphical dashboard, copy `config/dashboard.example.json` to `config/dashboard.json` and populate it with a trusted exporter:

```json
{
  "updated_at": 0,
  "cards": [
    {"label": "CPU", "value": "32 %", "percent": 32},
    {"label": "NAS", "value": "Online"}
  ]
}
```

The panel shows up to six cards. `updated_at` is Unix epoch seconds; old data is marked stale. The included `export_host_metrics.py` can write CPU, RAM, disk, uptime and optional NVIDIA GPU values on the host:

```bash
python -m venv .metrics-venv
# Activate the virtual environment appropriate to your OS.
python -m pip install psutil
python export_host_metrics.py --once
# Or keep it running and refresh every 15 seconds:
python export_host_metrics.py
```

The companion also exposes a local clock source. Hector periodically synchronizes time when the companion is configured. Weather remains independent and uses Open-Meteo or the anonymous local station endpoint described in [WEATHER.md](WEATHER.md).

## 6. Local HTTP contract

All endpoints require `Authorization: Bearer <token>`. NAS headers are accepted only for music, playlists and folder discovery. The service never executes commands.

- `GET /v1/health`
- `GET /v1/folders?offset=0`
- `GET /v1/catalog?kind=music|playlists|pictures&q=...&offset=0`
- `GET /v1/playlist?id=...`
- `GET /v1/pcm?id=...&start=0`
- `GET /v1/picture?id=...`
- `GET /v1/dashboard`
- `GET /v1/time`

Catalog entries use opaque IDs. Paths are validated and bounded, directory traversal is rejected, and the companion does not provide write, delete or upload endpoints.
