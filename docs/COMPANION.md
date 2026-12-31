# Local companion: dashboard, QNAP music, pictures and clock

The companion is an optional CPU-only Docker service independent of LocalAI. It provides features that are inconvenient or too heavy for the ESP32-P4 itself: QNAP/SMB browsing, network audio conversion, local pictures, a clock source and dashboard data. Hector reaches it over a trusted private LAN on TCP port 8090. The API is read-only and requires a separate companion token. Do not expose port 8090 to the Internet or an untrusted Wi-Fi network.

## 1. Start or update the companion

Go to `backend/companion`, copy `.env.example` to `.env`, keep your existing token and set the private address of the host:

```bash
python -c "import secrets; print(secrets.token_hex(24))"
docker compose up --build -d
```

Example `.env`:

```text
HECTOR_BIND_IP=192.168.1.10
HECTOR_TOKEN=replace-with-a-long-random-token
LOCALAI_URL=http://host.docker.internal:8080
LOCALAI_TOKEN=
MUSIC_DIR=./media/music
PICTURES_DIR=./media/pictures
```

Copy the same companion token into Hector Settings. Leave the companion address empty only when companion and LocalAI use the same private IPv4. Restrict port 8090 in the host firewall to your trusted LAN.

On Linux and QNAP, `host.docker.internal` is mapped to the Docker host by `compose.yaml`. When LocalAI runs on another computer, set `LOCALAI_URL` to that computer's private address, for example `http://192.168.1.20:8080`. Set `LOCALAI_TOKEN` only when `/v1/models` requires it.

After updating the repository, rebuild the container. Restarting an old image is not enough:

```bash
docker compose up --build -d
```

## 2. Dashboard without a JSON file

The panel now reads LocalAI resource information directly by default, without Companion. This section describes the optional companion dashboard fallback. Since version 0.4.7, the companion no longer requires `dashboard.json` for a basic dashboard. When no valid file is mounted, companion automatically reports up to six cards:

- LocalAI online or offline;
- `/v1/models` response latency;
- number of reported models and the first model ID;
- companion container RAM, CPU and uptime when those values are available.

The automatic dashboard is enough for `Show dashboard`, `Show LocalAI status` and `Show AI server`.

A manually generated `config/dashboard.json` still takes precedence. This is useful for exact host and LocalAI container metrics. Run the exporter on the Docker host, not inside companion:

```bash
python -m venv .metrics-venv
# Activate the virtual environment appropriate to your operating system.
python -m pip install psutil
python export_host_metrics.py --profile ai --container local-ai --once
```

To refresh continuously:

```bash
python export_host_metrics.py --profile ai --container local-ai --interval 15
```

The AI profile checks `/v1/models`, `docker inspect`, `docker stats` and optional `nvidia-smi`. Change `--container` to the actual LocalAI container name. The system profile publishes host CPU, RAM, disk, uptime and optional NVIDIA GPU data:

```bash
python export_host_metrics.py --profile system
```

Do not mount `/var/run/docker.sock` into companion. The exporter performs Docker inspection on the host and writes only the small JSON result into the read-only `config` mount.

## 3. QNAP access

Create a dedicated QNAP user with read-only access to the intended music share and no administrator permissions. Configure in Hector Settings:

- companion private IPv4 and access token;
- QNAP private IPv4;
- SMB share name, for example `Multimedia`;
- dedicated QNAP username and password;
- optional selected music folders.

The panel sends SMB credentials only to companion for the current local request. Companion does not write them to disk or logs. LocalAI and weather services never receive them. The credentials remain stored in the panel's NVS, which this project does not encrypt.

A host-mounted music directory remains available as a fallback. Set `MUSIC_DIR` and `PICTURES_DIR` in `.env`; otherwise those local folders are empty. Direct SMB access does not require the QNAP share to be mounted on the Docker host.

This accesses media files in the SMB share, not the private Qmusic/Music Station database, Favorites or account playlists. No private Qmusic playlist API is used.

## 4. Select folders and play music

Save the QNAP address, share and credentials, then choose **Discover / select QNAP folders**. Hector lists folders up to four levels deep. Selecting several folders creates a persistent Quick Mix. Leave the selection empty to scan the entire share.

For named playlists, create standard UTF-8 `.m3u` or `.m3u8` files inside the share. Entries must be relative to the playlist file and stay inside the share. Absolute paths, network URLs and path traversal are rejected.

Network playback supports MP3, FLAC, WAV, OGG/Opus, M4A, AAC and WMA when FFmpeg can decode them. Companion converts audio on demand to signed 16-bit mono PCM at 16 kHz for the panel.

## 5. microSD

The microSD source is independent of companion and LocalAI. Use FAT32, power down before inserting or removing the card, and use:

```text
/music
/pictures
/photos
/playlists
```

Place MP3 or PCM16 WAV files under `/music`. Place JPEG images under `/pictures`; camera captures are saved under `/photos`. Hector can rescan the card, show file names and display a selected image. Baseline JPEG is preferred. The firmware first tries the ESP32-P4 hardware decoder and then a scaled software decoder.

## 6. Pictures and clock

The companion picture command searches the optional local pictures directory mounted into the container. JPEG, PNG, BMP and WebP are resized and letterboxed to 588 x 294. Files stay on the LAN.

Companion also exposes a local clock source. Hector periodically synchronizes time when companion is configured. Weather remains independent and uses Open-Meteo or the anonymous local station endpoint described in [WEATHER.md](WEATHER.md).

## 7. Local HTTP contract

Every endpoint requires `Authorization: Bearer <token>`. NAS headers are accepted only for music, playlists and folder discovery. The service never executes commands.

- `GET /v1/health`
- `GET /v1/folders?offset=0`
- `GET /v1/catalog?kind=music|playlists|pictures&q=...&offset=0`
- `GET /v1/playlist?id=...`
- `GET /v1/pcm?id=...&start=0`
- `GET /v1/picture?id=...`
- `GET /v1/dashboard`
- `GET /v1/time`

Catalog entries use opaque IDs. Paths are validated and bounded, directory traversal is rejected, and companion has no write, delete or upload endpoint.
