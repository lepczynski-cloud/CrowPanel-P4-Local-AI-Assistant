# USB installation

Only use on CrowPanel Advanced 7-inch ESP32-P4 hardware V2.0. This is a development preview; physical hardware and build validation are still required.

Before first flash, connect UART0 (not the other USB connector), enter bootloader mode if needed, and back up original firmware with ESP-IDF's esptool:

```bash
python -m esptool --chip esp32p4 --port PORT read_flash 0x0 0x1000000 factory-backup.bin
```

Store the backup privately; it may contain your credentials. Do not overwrite the separate C6 wireless firmware. Check the vendor's original firmware and recovery procedure.

- **Factory:** desktop Chrome/Edge, HTTPS, confirm revision, select Factory and explicitly erase if prompted. Merged file at offset 0 contains the P4 bootloader at 0x2000, partition table at 0x8000, and app at 0x10000. This replaces prior P4 firmware and clears settings.
- **Update:** only after initial installation of this project with the same partition layout. App-only file at 0x10000, NVS not written. Never enable erase during update.
- **Manual:** use `idf.py -p PORT flash monitor` from the source project for initial development. For app-only update, `idf.py -p PORT app-flash` with the exact existing layout. For a clean start, back up then explicitly erase using `idf.py -p PORT erase-flash`, then flash.

The website exposes installer controls only when the generated metadata and manifests match the expected P4 target, hardware revision, version and offsets. Build-time verification compares hashes and actual binaries. Do not reuse S3 binaries, app offsets or C6 firmware.

## External website build

Use the existing Pages Git integration: production branch `main`, framework preset `None`, root `/`, build command `bash scripts/build_site.sh`, build output directory `web`. The compatibility entrypoint `scripts/build_pages.sh` calls the same script. Each successful build generates and verifies the P4 firmware and manifests before publishing. There are no GitHub workflows. The repository pins Python 3.12.12. Its disposable ESP-IDF checkout disables OpenOCD/GDB during the build-only installation (they are not needed to compile or export images). A separately installed local ESP-IDF is not modified. The complete external build remains unverified.
