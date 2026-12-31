#!/usr/bin/env python3
"""Read-only local companion for Hector.

The service can index local mounted folders or connect to a QNAP/SMB share with
credentials supplied by the panel for the current request. Credentials and
paths are never written to logs or disk.
"""
from __future__ import annotations

import hashlib
import hmac
import ipaddress
import json
import os
import re
import subprocess
import threading
import time
import unicodedata
from dataclasses import dataclass
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path, PurePosixPath
from urllib.parse import parse_qs, urlsplit
from urllib.request import Request, urlopen
from urllib.error import HTTPError, URLError

from PIL import Image, ImageOps

try:
    import smbclient
except ImportError:  # local mounted folders still work without SMB support
    smbclient = None

TOKEN = os.environ.get("HECTOR_TOKEN", "")
ROOTS = {
    "music": Path(os.environ.get("MUSIC_ROOT", "/data/music")).resolve(),
    "pictures": Path(os.environ.get("PICTURES_ROOT", "/data/pictures")).resolve(),
}
DASHBOARD = Path(os.environ.get("DASHBOARD_FILE", "/config/dashboard.json"))
LOCALAI_URL = os.environ.get("LOCALAI_URL", "").strip().rstrip("/")
LOCALAI_TOKEN = os.environ.get("LOCALAI_TOKEN", "").strip()
STARTED_AT = time.monotonic()
DASHBOARD_LOCK = threading.Lock()
DASHBOARD_CACHE: tuple[float, dict] | None = None
CPU_SAMPLE: tuple[float, int] | None = None
MUSIC_EXT = {".mp3", ".flac", ".wav", ".ogg", ".opus", ".m4a", ".aac", ".wma"}
IMAGE_EXT = {".jpg", ".jpeg", ".png", ".webp", ".bmp"}
PLAYLIST_EXT = {".m3u", ".m3u8"}
MAX_ITEMS = 5000
PAGE = 32
WIDTH, HEIGHT = 588, 294
Image.MAX_IMAGE_PIXELS = 20_000_000
STREAMS = threading.BoundedSemaphore(2)
CACHE_TTL = 45
CACHE_LOCK = threading.Lock()
CACHE: dict[tuple[str, str], tuple[float, dict[str, "Entry"]]] = {}


def folded(text: str) -> str:
    text = text.casefold().replace("ł", "l")
    return "".join(c for c in unicodedata.normalize("NFKD", text) if not unicodedata.combining(c))


def clean_relative(value: str, allow_empty: bool = True) -> str:
    value = value.strip().replace("\\", "/")
    if not value:
        if allow_empty:
            return ""
        raise ValueError("empty relative path")
    if value.startswith("/") or re.match(r"^[A-Za-z]:", value) or "\x00" in value:
        raise ValueError("absolute path")
    parts = []
    for part in PurePosixPath(value).parts:
        if part in ("", "."):
            continue
        if part == ".." or any(ord(c) < 32 or ord(c) == 127 for c in part):
            raise ValueError("unsafe path")
        parts.append(part)
    if not parts and not allow_empty:
        raise ValueError("empty relative path")
    return "/".join(parts)


def contained(root: Path, path: Path) -> Path | None:
    try:
        resolved = path.resolve(strict=True)
        return resolved if resolved.is_file() and resolved.is_relative_to(root) else None
    except (OSError, RuntimeError):
        return None


@dataclass(frozen=True)
class NasConfig:
    host: str
    share: str
    user: str
    password: str
    folders: tuple[str, ...]

    @property
    def root(self) -> str:
        return rf"\\{self.host}\{self.share}"

    @property
    def public_key(self) -> str:
        # This digest is memory-only and never logged. Including the password
        # invalidates a failed/old SMB cache immediately after credentials change.
        raw = f"{self.host}|{self.share}|{self.user}|{self.password}|{';'.join(self.folders)}"
        return hashlib.sha256(raw.encode()).hexdigest()[:20]


def nas_from_headers(headers) -> NasConfig | None:
    host = headers.get("X-Hector-NAS-Host", "").strip()
    if not host:
        return None
    try:
        address = ipaddress.ip_address(host)
    except ValueError as exc:
        raise ValueError("invalid NAS address") from exc
    if not address.is_private:
        raise ValueError("NAS must use a private address")
    share = headers.get("X-Hector-NAS-Share", "").strip()
    if not share or share in (".", "..") or any(c in share for c in "/\\:"):
        raise ValueError("invalid share")
    if any(ord(c) < 32 or ord(c) == 127 for c in share):
        raise ValueError("invalid share")
    user = headers.get("X-Hector-NAS-User", "")
    password = headers.get("X-Hector-NAS-Password", "")
    raw_folders = headers.get("X-Hector-NAS-Folders", "")
    folders = tuple(dict.fromkeys(clean_relative(v) for v in raw_folders.split(";") if v.strip()))
    return NasConfig(host, share, user, password, folders)


def register_nas(config: NasConfig) -> None:
    if smbclient is None:
        raise RuntimeError("SMB support is not installed")
    smbclient.register_session(config.host, username=config.user or None, password=config.password or None)


@dataclass(frozen=True)
class Entry:
    ident: str
    title: str
    relative: str
    location: str | Path
    smb: bool


def make_id(source_key: str, relative: str) -> str:
    return hashlib.sha256(f"{source_key}:{relative}".encode()).hexdigest()[:24]


def local_inventory(kind: str) -> dict[str, Entry]:
    root = ROOTS["pictures" if kind == "pictures" else "music"]
    extensions = IMAGE_EXT if kind == "pictures" else PLAYLIST_EXT if kind == "playlists" else MUSIC_EXT
    found: dict[str, Entry] = {}
    if not root.is_dir():
        return found
    for folder, dirs, names in os.walk(root, followlinks=False):
        dirs[:] = sorted(d for d in dirs if not d.startswith("."))
        for name in sorted(names):
            if name.startswith(".") or Path(name).suffix.lower() not in extensions:
                continue
            path = contained(root, Path(folder) / name)
            if path is None:
                continue
            relative = path.relative_to(root).as_posix()
            ident = make_id("local-" + kind, relative)
            found[ident] = Entry(ident, path.stem[:90], relative, path, False)
            if len(found) >= MAX_ITEMS:
                return found
    return found


def smb_join(root: str, relative: str) -> str:
    if not relative:
        return root
    return root.rstrip("\\") + "\\" + relative.replace("/", "\\")


def smb_inventory(kind: str, config: NasConfig) -> dict[str, Entry]:
    register_nas(config)
    extensions = PLAYLIST_EXT if kind == "playlists" else MUSIC_EXT
    selected = config.folders or ("",)
    found: dict[str, Entry] = {}
    for base_relative in selected:
        base = smb_join(config.root, base_relative)
        try:
            walker = smbclient.walk(base)
            for folder, dirs, names in walker:
                dirs[:] = sorted(d for d in dirs if not d.startswith("."))
                for name in sorted(names):
                    if name.startswith(".") or Path(name).suffix.lower() not in extensions:
                        continue
                    full = folder.rstrip("\\") + "\\" + name
                    relative = full[len(config.root):].lstrip("\\").replace("\\", "/")
                    relative = clean_relative(relative, allow_empty=False)
                    ident = make_id(config.public_key + "-" + kind, relative)
                    found[ident] = Entry(ident, Path(name).stem[:90], relative, full, True)
                    if len(found) >= MAX_ITEMS:
                        return found
        except (OSError, ValueError):
            continue
    return found


def inventory(kind: str, nas: NasConfig | None) -> dict[str, Entry]:
    use_nas = nas is not None and kind in ("music", "playlists")
    source_key = (nas.public_key if use_nas else "local")
    cache_key = (kind, source_key)
    now = time.monotonic()
    with CACHE_LOCK:
        cached = CACHE.get(cache_key)
        if cached and now - cached[0] < CACHE_TTL:
            return cached[1]
    result = smb_inventory(kind, nas) if use_nas else local_inventory(kind)
    with CACHE_LOCK:
        CACHE[cache_key] = (now, result)
    return result


def entries(kind: str, nas: NasConfig | None, query: str = "", offset: int = 0) -> dict:
    items = inventory(kind, nas)
    terms = folded(query).split()
    result = [
        {"id": entry.ident, "title": entry.title, "path": entry.relative[:240]}
        for entry in items.values()
        if all(term in folded(entry.relative) for term in terms)
    ]
    result.sort(key=lambda item: item["path"].casefold())
    return {"items": result[offset:offset + PAGE], "total": len(result), "offset": offset}


def discover_folders(nas: NasConfig | None, offset: int = 0) -> dict:
    """List selectable music directories, including useful nested folders.

    Limit traversal depth and result count so a very large NAS share cannot hold
    the request thread indefinitely. The selected paths are returned verbatim as
    safe relative paths and are never written by the companion.
    """
    result: list[dict] = []
    seen: set[str] = set()

    def add(relative: str, source_key: str) -> None:
        if not relative or relative in seen or len(result) >= MAX_ITEMS:
            return
        depth = len(PurePosixPath(relative).parts)
        if depth > 4:
            return
        seen.add(relative)
        selected = bool(nas and relative in nas.folders)
        title = (("[x] " if selected else "[ ] ") if nas else "") + relative
        result.append({
            "id": make_id(source_key + "-folder", relative),
            "title": title[:90],
            "path": relative,
            "selected": selected,
        })

    if nas is None:
        root = ROOTS["music"]
        if root.is_dir():
            for folder, dirs, _names in os.walk(root, followlinks=False):
                dirs[:] = sorted(d for d in dirs if not d.startswith("."))
                relative_base = Path(folder).relative_to(root)
                if len(relative_base.parts) >= 4:
                    dirs[:] = []
                for name in dirs:
                    relative = (relative_base / name).as_posix()
                    add(relative, "local")
                    if len(result) >= MAX_ITEMS:
                        break
                if len(result) >= MAX_ITEMS:
                    break
    else:
        register_nas(nas)
        try:
            for folder, dirs, _names in smbclient.walk(nas.root):
                relative_base = folder[len(nas.root):].lstrip("\\").replace("\\", "/")
                relative_base = clean_relative(relative_base) if relative_base else ""
                if len(PurePosixPath(relative_base).parts) >= 4:
                    dirs[:] = []
                else:
                    dirs[:] = sorted(d for d in dirs if not d.startswith("."))
                for name in dirs:
                    relative = clean_relative(str(PurePosixPath(relative_base) / name), allow_empty=False)
                    add(relative, nas.public_key)
                    if len(result) >= MAX_ITEMS:
                        break
                if len(result) >= MAX_ITEMS:
                    break
        except OSError as exc:
            raise ValueError("cannot list share") from exc

    result.sort(key=lambda item: item["path"].casefold())
    return {"items": result[offset:offset + PAGE], "total": len(result), "offset": offset}


def read_entry(entry: Entry, limit: int) -> bytes:
    if entry.smb:
        with smbclient.open_file(entry.location, mode="rb") as handle:
            return handle.read(limit + 1)
    with open(entry.location, "rb") as handle:
        return handle.read(limit + 1)


def playlist(key: str, nas: NasConfig | None) -> list[dict]:
    pair = inventory("playlists", nas).get(key)
    if pair is None:
        return []
    raw = read_entry(pair, 256 * 1024)
    if len(raw) > 256 * 1024:
        return []
    music = inventory("music", nas)
    by_relative = {entry.relative.casefold(): entry for entry in music.values()}
    parent = PurePosixPath(pair.relative).parent
    result = []
    for line in raw.decode("utf-8-sig", errors="replace").splitlines():
        line = line.strip().replace("\\", "/")
        if not line or line.startswith("#") or "://" in line or line.startswith("/") or re.match(r"^[A-Za-z]:", line):
            continue
        try:
            relative = clean_relative(str(parent / line), allow_empty=False)
        except ValueError:
            continue
        track = by_relative.get(relative.casefold())
        if track:
            result.append({"id": track.ident, "title": track.title, "path": track.relative[:240]})
        if len(result) >= PAGE:
            break
    return result


def picture(entry: Entry) -> bytes:
    raw = read_entry(entry, 20 * 1024 * 1024)
    if len(raw) > 20 * 1024 * 1024:
        raise ValueError("picture too large")
    from io import BytesIO
    with Image.open(BytesIO(raw)) as image:
        image = ImageOps.exif_transpose(image).convert("RGB")
        image.thumbnail((WIDTH, HEIGHT), Image.Resampling.LANCZOS)
        canvas = Image.new("RGB", (WIDTH, HEIGHT), (8, 16, 30))
        canvas.paste(image, ((WIDTH - image.width) // 2, (HEIGHT - image.height) // 2))
        pixels = bytearray(WIDTH * HEIGHT * 2)
        pixel_source = (canvas.get_flattened_data()
                        if hasattr(canvas, "get_flattened_data")
                        else canvas.getdata())
        for i, (red, green, blue) in enumerate(pixel_source):
            value = ((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3)
            pixels[2 * i] = value & 255
            pixels[2 * i + 1] = value >> 8
        return bytes(pixels)


def _read_number(path: str) -> int | None:
    try:
        text = Path(path).read_text(encoding="ascii").strip()
        if not text or text == "max":
            return None
        value = int(text)
        return value if value >= 0 else None
    except (OSError, ValueError):
        return None


def _human_duration(seconds: float) -> str:
    total = max(0, int(seconds))
    days, rem = divmod(total, 86400)
    hours, rem = divmod(rem, 3600)
    minutes = rem // 60
    if days:
        return f"{days}d {hours}h"
    if hours:
        return f"{hours}h {minutes}m"
    return f"{minutes}m"


def _human_bytes(value: int) -> str:
    if value >= 1024 ** 3:
        return f"{value / 1024 ** 3:.1f} GB"
    return f"{value / 1024 ** 2:.0f} MB"


def _cgroup_memory() -> tuple[int | None, int | None]:
    current = _read_number("/sys/fs/cgroup/memory.current")
    maximum = _read_number("/sys/fs/cgroup/memory.max")
    if current is None:
        current = _read_number("/sys/fs/cgroup/memory/memory.usage_in_bytes")
        maximum = _read_number("/sys/fs/cgroup/memory/memory.limit_in_bytes")
    if maximum is not None and maximum > (1 << 60):
        maximum = None
    return current, maximum


def _cgroup_cpu_percent() -> int | None:
    global CPU_SAMPLE
    usage = None
    try:
        for line in Path("/sys/fs/cgroup/cpu.stat").read_text(encoding="ascii").splitlines():
            key, value = line.split(maxsplit=1)
            if key == "usage_usec":
                usage = int(value)
                break
    except (OSError, ValueError):
        pass
    if usage is None:
        value = _read_number("/sys/fs/cgroup/cpuacct/cpuacct.usage")
        usage = value // 1000 if value is not None else None
    now = time.monotonic()
    previous = CPU_SAMPLE
    CPU_SAMPLE = (now, usage) if usage is not None else None
    if usage is None or previous is None or now <= previous[0] or usage < previous[1]:
        return None
    elapsed_usec = (now - previous[0]) * 1_000_000
    return max(0, min(100, int(round((usage - previous[1]) * 100 / elapsed_usec))))


def _localai_snapshot() -> tuple[list[dict], bool]:
    if not LOCALAI_URL:
        return [{"label": "LocalAI", "value": "Not configured"}], False
    parsed = urlsplit(LOCALAI_URL)
    if parsed.scheme not in ("http", "https") or not parsed.netloc:
        return [{"label": "LocalAI", "value": "Invalid URL"}], False
    headers = {"Accept": "application/json"}
    if LOCALAI_TOKEN:
        headers["Authorization"] = "Bearer " + LOCALAI_TOKEN
    started = time.monotonic()
    try:
        request = Request(LOCALAI_URL + "/v1/models", headers=headers, method="GET")
        with urlopen(request, timeout=3.0) as response:
            if response.status != 200:
                raise HTTPError(request.full_url, response.status, "status", response.headers, None)
            raw = response.read(256 * 1024 + 1)
        if len(raw) > 256 * 1024:
            raise ValueError("model response too large")
        payload = json.loads(raw.decode("utf-8"))
        models = [str(item.get("id", "")).strip() for item in payload.get("data", []) if isinstance(item, dict)]
        models = [model for model in models if model]
        latency = max(0, int(round((time.monotonic() - started) * 1000)))
        cards = [
            {"label": "LocalAI", "value": "Online"},
            {"label": "API latency", "value": f"{latency} ms", "percent": min(100, latency // 10)},
            {"label": "Models", "value": f"{len(models)} available"},
        ]
        if models:
            cards.append({"label": "First model", "value": models[0][:48]})
        return cards, True
    except (OSError, ValueError, TypeError, json.JSONDecodeError, HTTPError, URLError):
        latency = max(0, int(round((time.monotonic() - started) * 1000)))
        return [
            {"label": "LocalAI", "value": "Offline"},
            {"label": "Last check", "value": f"{latency} ms"},
        ], False


def automatic_dashboard() -> dict:
    cards, online = _localai_snapshot()
    current, maximum = _cgroup_memory()
    if current is not None:
        item = {"label": "Companion RAM", "value": _human_bytes(current)}
        if maximum:
            item["value"] = f"{_human_bytes(current)} / {_human_bytes(maximum)}"
            item["percent"] = max(0, min(100, int(current * 100 / maximum)))
        cards.append(item)
    cpu = _cgroup_cpu_percent()
    if cpu is not None:
        cards.append({"label": "Companion CPU", "value": f"{cpu} %", "percent": cpu})
    cards.append({"label": "Companion uptime", "value": _human_duration(time.monotonic() - STARTED_AT)})
    # The panel displays at most six cards. Prefer LocalAI status over optional
    # companion process details when both are available.
    return {"cards": cards[:6], "updated_at": int(time.time()), "source": "automatic", "localai_online": online}


def dashboard() -> dict:
    global DASHBOARD_CACHE
    now = time.monotonic()
    with DASHBOARD_LOCK:
        if DASHBOARD_CACHE and now - DASHBOARD_CACHE[0] < 3:
            return DASHBOARD_CACHE[1]
        result = None
        if DASHBOARD.is_file():
            try:
                if DASHBOARD.stat().st_size > 32768:
                    raise ValueError("dashboard too large")
                data = json.loads(DASHBOARD.read_text(encoding="utf-8"))
                cards = []
                for card in data.get("cards", [])[:6]:
                    if not isinstance(card, dict):
                        continue
                    label = str(card.get("label", "")).strip()[:40]
                    value = str(card.get("value", "")).strip()[:48]
                    if not label or not value:
                        continue
                    item = {"label": label, "value": value}
                    percent = card.get("percent")
                    if isinstance(percent, (int, float)) and 0 <= percent <= 100:
                        item["percent"] = int(percent)
                    cards.append(item)
                if cards:
                    stamp = data.get("updated_at")
                    result = {"cards": cards, "updated_at": stamp if isinstance(stamp, (int, float)) and 0 < stamp < 4102444800 else None, "source": "file"}
            except (OSError, ValueError, TypeError, json.JSONDecodeError):
                result = None
        if result is None:
            result = automatic_dashboard()
        DASHBOARD_CACHE = (now, result)
        return result


def pump_smb(entry: Entry, process: subprocess.Popen) -> None:
    try:
        with smbclient.open_file(entry.location, mode="rb") as source:
            while True:
                chunk = source.read(64 * 1024)
                if not chunk:
                    break
                process.stdin.write(chunk)
    except (OSError, BrokenPipeError):
        pass
    finally:
        try:
            process.stdin.close()
        except (OSError, BrokenPipeError):
            pass


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        # Do not log paths, search terms or credentials.
        pass

    def reply(self, body, content_type="application/json", code=200):
        if not isinstance(body, (bytes, bytearray)):
            body = json.dumps(body, ensure_ascii=False, allow_nan=False).encode()
        self.send_response(code)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self.connection.settimeout(12)
        expected = ("Bearer " + TOKEN).encode()
        if not TOKEN or not hmac.compare_digest(self.headers.get("Authorization", "").encode(), expected):
            self.reply({"error": "Unauthorized"}, code=401)
            return
        parsed = urlsplit(self.path)
        query = parse_qs(parsed.query)
        arg = lambda key, default="": query.get(key, [default])[0]
        try:
            nas = nas_from_headers(self.headers)
            if parsed.path == "/v1/health":
                self.reply({"ok": True, "smb": smbclient is not None, "nas_configured": nas is not None, "dashboard_source": dashboard().get("source", "unknown")})
                return
            if parsed.path == "/v1/time":
                self.reply({"epoch": int(time.time())})
                return
            if parsed.path == "/v1/dashboard":
                self.reply(dashboard())
                return
            if parsed.path == "/v1/folders":
                self.reply(discover_folders(nas, max(0, min(MAX_ITEMS, int(arg("offset", "0"))))))
                return
            if parsed.path == "/v1/catalog":
                kind = arg("kind", "music")
                if kind not in ("music", "playlists", "pictures"):
                    raise ValueError("kind")
                self.reply(entries(kind, nas if kind != "pictures" else None, arg("q")[:160], max(0, min(MAX_ITEMS, int(arg("offset", "0"))))))
                return
            if parsed.path == "/v1/playlist":
                self.reply({"items": playlist(arg("id"), nas)})
                return
            if parsed.path == "/v1/picture":
                entry = inventory("pictures", None).get(arg("id"))
                if not entry:
                    self.reply({"error": "not found"}, code=404)
                    return
                self.reply(picture(entry), "application/octet-stream")
                return
            if parsed.path == "/v1/pcm":
                entry = inventory("music", nas).get(arg("id"))
                if not entry:
                    self.reply({"error": "not found"}, code=404)
                    return
                start = max(0, min(86400, int(arg("start", "0"))))
                if not STREAMS.acquire(blocking=False):
                    self.reply({"error": "stream busy"}, code=503)
                    return
                try:
                    self.stream(entry, start)
                finally:
                    STREAMS.release()
                return
            self.reply({"error": "not found"}, code=404)
        except (BrokenPipeError, ConnectionResetError, TimeoutError):
            pass
        except (OSError, ValueError, TypeError, AttributeError, RuntimeError, Image.DecompressionBombError):
            self.reply({"error": "Invalid request or source unavailable"}, code=400)

    def stream(self, entry: Entry, start: int):
        command = ["ffmpeg", "-nostdin", "-v", "error", "-protocol_whitelist", "file,pipe"]
        pump = None
        if entry.smb:
            command += ["-i", "pipe:0", "-ss", str(start)]
            process = subprocess.Popen(command + ["-map", "0:a:0", "-vn", "-sn", "-dn", "-ac", "1", "-ar", "16000", "-f", "s16le", "pipe:1"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            pump = threading.Thread(target=pump_smb, args=(entry, process), daemon=True)
            pump.start()
        else:
            command += ["-ss", str(start), "-i", str(entry.location)]
            process = subprocess.Popen(command + ["-map", "0:a:0", "-vn", "-sn", "-dn", "-ac", "1", "-ar", "16000", "-f", "s16le", "pipe:1"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        try:
            chunk = process.stdout.read(4096)
            if not chunk:
                self.reply({"error": "Unable to decode audio"}, code=422)
                return
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Transfer-Encoding", "chunked")
            self.send_header("Connection", "close")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.close_connection = True
            while chunk:
                self.wfile.write(f"{len(chunk):X}\r\n".encode() + chunk + b"\r\n")
                chunk = process.stdout.read(4096)
            if process.wait(timeout=5) == 0:
                self.wfile.write(b"0\r\n\r\n")
        except (BrokenPipeError, ConnectionResetError, TimeoutError, subprocess.TimeoutExpired):
            pass
        finally:
            if process.stdout:
                process.stdout.close()
            if process.poll() is None:
                process.terminate()
            try:
                process.wait(timeout=2)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
            if pump:
                pump.join(timeout=1)


def main():
    if len(TOKEN) < 16:
        raise SystemExit("Set HECTOR_TOKEN to at least 16 characters.")
    server = ThreadingHTTPServer(("0.0.0.0", 8090), Handler)
    server.daemon_threads = True
    print("Hector companion listening on port 8090", flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
