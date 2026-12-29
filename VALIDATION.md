# Validation

Hector 0.2.1 is a source-only development preview based on 0.2.0.

## Passed

- Host C weather parser tests using cJSON: exact station weather/forecast schema, invalid and stale values, exclusion of sensor data, geocoding, 3-hour sampling, null precipitation, night condition.
- Build-only SDK tool manifest test: skip OpenOCD and RISC-V GDB, preserve compiler and ROM ELF tools, preserve checksums, idempotent application and reject unexpected manifest.
- Existing command, wake phrase, and WAV tests.
- Actual localhost companion integration (HTTP, M3U, FFmpeg PCM, images and access restrictions).
- Synthetic P4 firmware export/manifest validation (not an actual device image).
- Bash, Python, JavaScript syntax, links, source-only ZIP integrity and illustrative preview.

## Not verified

Full ESP-IDF compilation, physical CrowPanel P4 V2.0, Cloudflare deployment, live Open-Meteo calls and station HTTP connection were not available in the isolated test environment. The update targets the OpenOCD installation error in the reported build; subsequent compiler/dependency errors may still need fixes. The existing hardware/audio/camera/SD assumptions remain unverified.

Weather parser fixtures are synthetic and reflect the supplied station source and documented Open-Meteo schema. Cached weather is RAM-only. The panel requires a synchronized clock for verified public HTTPS. The local station remains read-only.
