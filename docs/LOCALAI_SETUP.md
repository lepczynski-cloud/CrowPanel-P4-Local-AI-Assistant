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

For reproducibility, pin a LocalAI version or image digest that supports your chosen models.

## 4. Install models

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

## 5. Configure the P4 panel

Use Settings to enter the Wi-Fi network, server private IPv4 and port, token, chat/vision/STT/TTS model IDs, voice ID, volume, brightness and language. Save & Connect. Health shows which configured models are listed. The startup greeting is text-only. With TTS unavailable, text replies still work.

Do not open the LocalAI port to the public internet.

## 6. Test the complete voice path

After saving the exact model IDs, open **Settings > Hardware tests** and run:

1. **Speaker tones** to verify the I2S output, amplifier and software volume without LocalAI.
2. **Mic + playback** to record two seconds from the PDM microphone and immediately play it back.
3. **Hector voice** to request one short TTS phrase from LocalAI and play the returned WAV.
4. **Camera preview** to capture an SC2336 frame with the current brightness, contrast, saturation and flip settings.
5. **Health** to verify that the configured model IDs are listed by `/v1/models`.

If Speaker tones works but Hector voice does not, the panel audio hardware is functioning. Check the TTS model ID, voice ID and LocalAI server logs. Hector validates that speech output is a RIFF/WAVE file before playback and reports the HTTP/model error on screen.

## 7. Assistant behavior

Hector sends a system instruction that identifies him as a local virtual assistant. The response pipeline removes `<think>` and analysis blocks, checks `reasoning_content`, retries once when a model returns reasoning without a final answer, and never speaks leaked planning text. Identity, greetings, thanks and device-control commands are handled locally, so they do not depend on the language model.

The default personality is calm, loyal, practical and concise, with occasional understated dry humor. It is deliberately non-flirtatious. Spoken replies require **Speak replies**, a working TTS model and initialized speaker hardware.

### Voice sound

Open **Settings > Voice sound**. Start at 90% Pitch / speed and 30% Warmth for a slightly lower, softer voice. Pitch and speed are linked by the local resampler, not independent voice synthesis parameters. Warmth is a local low-pass blend. Use Apply voice sound or Hector voice to save the profile. These settings affect TTS only. The actual timbre still depends on the selected LocalAI voice; if available in your Pocket TTS installation, try `javert` or `marius`. Save the voice ID before testing it.
