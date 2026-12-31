#!/usr/bin/env python3
"""Publish optional host, LocalAI and Docker metrics for Hector.

Run this script on the Docker host. It writes one small dashboard JSON file that
is mounted read-only into the companion. The companion itself does not receive
access to the Docker socket.
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import subprocess
import time
from pathlib import Path
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen

import psutil


def bounded_percent(value: float | int) -> int:
    return max(0, min(100, int(round(float(value)))))


def parse_percent(value: str) -> int | None:
    try:
        return bounded_percent(float(value.strip().rstrip("%")))
    except (TypeError, ValueError):
        return None


def docker_json(arguments: list[str], timeout: float = 4.0) -> dict | None:
    executable = shutil.which("docker")
    if not executable:
        return None
    try:
        raw = subprocess.check_output(
            [executable, *arguments], text=True, timeout=timeout, stderr=subprocess.DEVNULL
        ).strip()
        return json.loads(raw) if raw else None
    except (OSError, ValueError, json.JSONDecodeError, subprocess.SubprocessError):
        return None


def localai_status(url: str, token: str) -> dict:
    url = url.strip().rstrip("/")
    if not url:
        return {"online": False, "label": "Not configured", "latency_ms": None, "models": []}
    headers = {"Accept": "application/json"}
    if token:
        headers["Authorization"] = "Bearer " + token
    started = time.monotonic()
    try:
        request = Request(url + "/v1/models", headers=headers, method="GET")
        with urlopen(request, timeout=3.0) as response:
            if response.status != 200:
                raise HTTPError(request.full_url, response.status, "status", response.headers, None)
            raw = response.read(256 * 1024 + 1)
        if len(raw) > 256 * 1024:
            raise ValueError("response too large")
        payload = json.loads(raw.decode("utf-8"))
        models = [
            str(item.get("id", "")).strip()
            for item in payload.get("data", [])
            if isinstance(item, dict) and str(item.get("id", "")).strip()
        ]
        return {
            "online": True,
            "label": "Online",
            "latency_ms": max(0, int(round((time.monotonic() - started) * 1000))),
            "models": models,
        }
    except (OSError, ValueError, TypeError, json.JSONDecodeError, HTTPError, URLError):
        return {
            "online": False,
            "label": "Offline",
            "latency_ms": max(0, int(round((time.monotonic() - started) * 1000))),
            "models": [],
        }


def docker_status(container: str) -> dict:
    details = docker_json(["inspect", "--format", "{{json .}}", container])
    stats = docker_json(["stats", "--no-stream", "--format", "{{json .}}", container])
    state = details.get("State") if isinstance(details, dict) else None
    if not isinstance(state, dict):
        return {"available": False, "status": "Not found"}
    result = {
        "available": True,
        "status": str(state.get("Status", "unknown")).capitalize(),
        "restarts": int(details.get("RestartCount", 0) or 0),
        "started_at": str(state.get("StartedAt", "")),
        "health": str((state.get("Health") or {}).get("Status", "")),
    }
    if stats:
        result["cpu"] = parse_percent(str(stats.get("CPUPerc", "")))
        result["memory"] = str(stats.get("MemUsage", "")).strip()
        result["memory_percent"] = parse_percent(str(stats.get("MemPerc", "")))
    return result


def gpu_card() -> dict | None:
    executable = shutil.which("nvidia-smi")
    if not executable:
        return None
    try:
        line = subprocess.check_output(
            [
                executable,
                "--query-gpu=utilization.gpu,memory.used,memory.total,temperature.gpu",
                "--format=csv,noheader,nounits",
            ],
            text=True,
            timeout=3,
            stderr=subprocess.DEVNULL,
        ).splitlines()[0]
        usage, used, total, temperature = [int(part.strip()) for part in line.split(",")]
        return {
            "label": "GPU / VRAM",
            "value": f"{usage}% | {used}/{total} MB | {temperature} C",
            "percent": bounded_percent(usage),
        }
    except (OSError, ValueError, IndexError, subprocess.SubprocessError):
        return None


def collect_system(disk: str) -> dict:
    ram = psutil.virtual_memory()
    filesystem = shutil.disk_usage(disk)
    cpu = psutil.cpu_percent(interval=0.5)
    used = int(100 * filesystem.used / filesystem.total) if filesystem.total else 0
    cards = [
        {"label": "Host", "value": socket.gethostname()[:48]},
        {"label": "CPU", "value": f"{cpu:.0f} %", "percent": bounded_percent(cpu)},
        {
            "label": "RAM",
            "value": f"{ram.used / 2**30:.1f} / {ram.total / 2**30:.1f} GB",
            "percent": bounded_percent(ram.percent),
        },
        {"label": "Disk", "value": f"{filesystem.free / 2**30:.1f} GB free", "percent": bounded_percent(used)},
        {"label": "Uptime", "value": f"{int((time.time() - psutil.boot_time()) / 3600)} h"},
    ]
    gpu = gpu_card()
    if gpu:
        cards.append(gpu)
    return {"updated_at": int(time.time()), "cards": cards[:6], "source": "host-exporter"}


def collect_ai(localai_url: str, localai_token: str, container: str) -> dict:
    ai = localai_status(localai_url, localai_token)
    docker = docker_status(container)
    cards = [
        {"label": "LocalAI", "value": ai["label"]},
        {
            "label": "API latency",
            "value": f"{ai['latency_ms']} ms" if ai["latency_ms"] is not None else "Unknown",
            "percent": min(100, int(ai["latency_ms"] or 0) // 10),
        },
        {
            "label": "Model",
            "value": (ai["models"][0][:48] if ai["models"] else "No model reported"),
        },
    ]
    if docker["available"]:
        state = docker["status"]
        if docker.get("health"):
            state += " / " + docker["health"]
        if docker.get("restarts"):
            state += f" / R{docker['restarts']}"
        cards.append({"label": "AI container", "value": state[:48]})
        memory = docker.get("memory") or "Unknown"
        item = {"label": "Container RAM", "value": memory[:48]}
        if docker.get("memory_percent") is not None:
            item["percent"] = docker["memory_percent"]
        cards.append(item)
        cpu = docker.get("cpu")
        cards.append({"label": "Container CPU", "value": f"{cpu} %" if cpu is not None else "Unknown", **({"percent": cpu} if cpu is not None else {})})
    else:
        cards.append({"label": "AI container", "value": "Not found"})
    gpu = gpu_card()
    if gpu:
        if len(cards) >= 6:
            cards[-1] = gpu
        else:
            cards.append(gpu)
    return {"updated_at": int(time.time()), "cards": cards[:6], "source": "host-exporter"}


def write_atomic(path: Path, payload: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(json.dumps(payload, ensure_ascii=False, allow_nan=False), encoding="utf-8")
    os.replace(temporary, path)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, default=Path(__file__).parent / "config/dashboard.json")
    parser.add_argument("--profile", choices=("ai", "system"), default="ai")
    parser.add_argument("--disk", default=str(Path.home().anchor))
    parser.add_argument("--container", default=os.environ.get("LOCALAI_CONTAINER", "local-ai"))
    parser.add_argument("--localai-url", default=os.environ.get("LOCALAI_URL", "http://127.0.0.1:8080"))
    parser.add_argument("--localai-token", default=os.environ.get("LOCALAI_TOKEN", ""))
    parser.add_argument("--interval", type=int, default=15)
    parser.add_argument("--once", action="store_true")
    args = parser.parse_args()
    try:
        while True:
            payload = (
                collect_ai(args.localai_url, args.localai_token, args.container)
                if args.profile == "ai"
                else collect_system(args.disk)
            )
            write_atomic(args.output, payload)
            if args.once:
                return
            time.sleep(max(5, args.interval))
    except KeyboardInterrupt:
        return


if __name__ == "__main__":
    main()
