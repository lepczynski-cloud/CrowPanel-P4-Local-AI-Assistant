# LocalAI Docker setup

This guide follows the [official LocalAI container workflow](https://localai.io/docs/start/install/containers/) and starts one LocalAI service for the CrowPanel P4, CrowPanel S3, the Elecrow camera assistant and other compatible clients. Docker is the recommended backend path for this repository.

The panel does not need Ollama, a Python virtual environment, faster-whisper or Piper installed directly on the host. LocalAI provides the API and loads the selected backends inside its container environment.

## 1. Requirements

Install:

- Docker Desktop on Windows or macOS, or Docker Engine on Linux;
- the Docker Compose plugin;
- a host that is reachable from the panel over the local network;
- enough RAM, VRAM and disk space for the selected models.

Confirm Docker Compose:

```bash
docker compose version
```

## 2. Start the official Compose stack

Create a directory for the LocalAI runtime, download the official file and start it:

```bash
mkdir localai
cd localai
curl -fsSL https://localai.io/install/docker-compose.yaml -o docker-compose.yaml
docker compose up -d
```

Open:

```text
http://localhost:8080
```

The official Compose setup stores models, backends, settings and application data in persistent volumes. Recreating the container does not normally delete those volumes.

Do not run `docker compose down -v` during a routine update. The `-v` option removes the named volumes and their data.

## 3. Choose CPU or GPU

The downloaded Compose file starts with the CPU image. To use acceleration, select the image for the host and enable the matching device configuration in the official file.

| Hardware | Official image tag |
|---|---|
| CPU only | `localai/localai:latest` |
| NVIDIA CUDA 12 | `localai/localai:latest-gpu-nvidia-cuda-12` |
| NVIDIA CUDA 13 | `localai/localai:latest-gpu-nvidia-cuda-13` |
| AMD ROCm | `localai/localai:latest-gpu-hipblas` |
| Intel GPU | `localai/localai:latest-gpu-intel` |
| Vulkan | `localai/localai:latest-gpu-vulkan` |

For NVIDIA, Docker must have access to the GPU. On Windows this normally means Docker Desktop with a supported WSL2 and NVIDIA setup. Confirm container GPU access before diagnosing the panel.

The moving `latest` tag is useful for initial testing. After the system works, pin a tested LocalAI version or image digest when reproducibility is important.

## 4. Check the service

Container state:

```bash
docker compose ps
```

Logs:

```bash
docker compose logs -f
```

API and installed-model check:

```bash
curl http://localhost:8080/v1/models
```

The panel depends on `/v1/models`, not on a LocalAI-specific readiness route. Some LocalAI builds also expose `/readyz` for process diagnostics, but it is not required by this project. When testing from another computer, replace `localhost` with the server private IP address.

## 5. Install models

Open **Models** in the LocalAI web interface and install only the capabilities you need.

Suggested starting IDs:

| Capability | Example | Required by panel |
|---|---|---|
| Chat | `gemma-4-e2b-it-qat-q4_0` | Yes |
| Speech-to-text | `whisper-1` | Only for microphone input |
| Text-to-speech | `pocket-tts` | Only for spoken replies |
| TTS voice | `alba` | Optional Pocket TTS example |
| Vision | `moondream2-20250414` | For camera vision |

These are examples, not mandatory choices. Select models suitable for the host. A small chat model is easier to start, while a larger model can improve answers but needs more memory and can increase latency.

After installation, copy the exact IDs returned by:

```bash
curl http://localhost:8080/v1/models
```

The panel health screen checks the configured IDs against this list, not actual inference. A listed model is not a guarantee of a successful generation. An HTTP response with a chat error is shown as Check, not Offline.

## 6. Test each API independently

### Chat

```bash
curl http://localhost:8080/v1/chat/completions \
  -H "Content-Type: application/json" \
  -d '{
    "model": "gemma-4-e2b-it-qat-q4_0",
    "messages": [
      {"role": "system", "content": "Always answer in clear, natural English. English is the default language. Be concise enough for an 1024x600 desk display unless the user explicitly asks for detail. Do not switch languages unless asked."},
      {"role": "user", "content": "Reply with OK"}
    ],
    "stream": false,
    "temperature": 0.6,
    "max_tokens": 768,
    "metadata": {"enable_thinking": "false"}
  }'
```

### Speech-to-text

```bash
curl http://localhost:8080/v1/audio/transcriptions \
  -F "model=whisper-1" \
  -F "language=en" \
  -F "response_format=json" \
  -F "file=@sample.wav"
```

### Text-to-speech

```bash
curl http://localhost:8080/v1/audio/speech \
  -H "Content-Type: application/json" \
  -d '{
    "model": "pocket-tts",
    "voice": "alba",
    "input": "Local Desk AI Pro is ready.",
    "response_format": "wav",
    "language": "en"
  }' \
  --output answer.wav
```

Test chat, STT and TTS separately before enabling all three on the panel. This makes model, audio and network problems easier to distinguish.

## 7. Vision test

Use a vision-capable model that accepts OpenAI-style image_url data URLs. For a test with an actual image:

```bash
python3 - <<'PYTHON'
import base64,json,urllib.request
with open('sample.jpg','rb') as f: image=base64.b64encode(f.read()).decode()
body={'model':'moondream2-20250414','messages':[{'role':'user','content':[{'type':'text','text':'Describe the objects in this image.'},{'type':'image_url','image_url':{'url':'data:image/jpeg;base64,'+image}}]}],'stream':False,'max_tokens':256}
req=urllib.request.Request('http://localhost:8080/v1/chat/completions',data=json.dumps(body).encode(),headers={'Content-Type':'application/json'})
with urllib.request.urlopen(req,timeout=90) as r: print(r.read().decode())
PYTHON
```

If using a LocalAI API key, add an Authorization Bearer header in each test. A listed model is not a guarantee of inference success.

## 8. Configure the P4 panel

Use Settings to enter the Wi-Fi network, server private IPv4 and port, token, chat/vision/STT/TTS model IDs, voice ID, volume, brightness and language. Save & Connect. Then test Health, Send, Talk and Vision. The optional spoken greeting uses TTS on connection. With TTS unavailable, text replies still work.

If a model returns an error, test its exact API route on the LocalAI host. Do not open the LocalAI port to the public internet.
