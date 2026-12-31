#!/usr/bin/env bash
set -Eeuo pipefail
cd "$(dirname "$0")/.."
trap 'echo "P4 build failed; website firmware will not be published." >&2' ERR
ROOT="$PWD"
BUILD_TMP="$(mktemp -d)"
trap 'rm -rf "$BUILD_TMP"' EXIT
# Preserve the original exit status and summarize failures after noisy builds.
run_stage() {
  local stage="$1" logfile rc
  shift
  logfile="$BUILD_TMP/$stage.log"
  printf '\n=== %s ===\n' "$stage"
  if "$@" 2>&1 | tee "$logfile"; then
    printf '=== %s: OK ===\n' "$stage"
  else
    rc=$?
    printf '\n=== %s: FAILED (exit %s) ===\n' "$stage" "$rc" >&2
    # Strip terminal color codes before extracting diagnostics. Print the real
    # errors LAST so a parallel bootloader build cannot bury them again.
    local clean="$BUILD_TMP/$stage.clean.log" diagnostics="$BUILD_TMP/$stage.errors.log"
    LC_ALL=C sed -E $'s/\033\\[[0-?]*[ -/]*[@-~]//g' "$logfile" > "$clean"
    printf '\n--- Final 20 lines of %s ---\n' "$stage" >&2
    tail -n 20 "$clean" | cut -c1-600 >&2
    LC_ALL=C grep -inE '(^|[[:space:]])(fatal error:|error:|FAILED:|undefined reference|multiple definition|cannot find|ninja:|Killed|Traceback|AssertionError|CMake Error|npm ERR!|collect2:|ld:)' "$clean" > "$diagnostics" || true
    printf '\n=== FIRST BUILD ERRORS (%s, exit %s) ===\n' "$stage" "$rc" >&2
    if [[ -s "$diagnostics" ]]; then
      head -n 24 "$diagnostics" | cut -c1-600 >&2
    else
      printf 'No compiler diagnostic matched; see the preceding stage output.\n' >&2
    fi
    printf '=== END BUILD ERRORS ===\n' >&2
    return "$rc"
  fi
}
rm -rf web/firmware build sdkconfig
printf 'Hector release: %s\n' "$(cat VERSION)"
export IDF_TOOLS_PATH="${IDF_TOOLS_PATH:-$ROOT/.idf/tools}"
LOCAL_IDF="$ROOT/.idf/esp-idf"
if [[ -z "${IDF_PATH:-}" || ! -f "$IDF_PATH/export.sh" || "$IDF_PATH" == "$LOCAL_IDF" ]]; then
  export IDF_PATH="$LOCAL_IDF"
  if [[ ! -d "$IDF_PATH/.git" ]]; then
    mkdir -p "$ROOT/.idf"
    git clone --depth 1 --branch v5.5.4 --recursive --shallow-submodules https://github.com/espressif/esp-idf.git "$IDF_PATH"
  fi
  # The private SDK is used only to build firmware, never to debug USB hardware.
  python3 tools/build_only_idf.py "$IDF_PATH/tools/tools.json"
  "$IDF_PATH/install.sh" esp32p4
  # The Linux manifest makes these optional because many hosts preinstall them.
  missing=()
  command -v cmake >/dev/null 2>&1 || missing+=(cmake)
  command -v ninja >/dev/null 2>&1 || missing+=(ninja)
  if (( ${#missing[@]} )); then python3 "$IDF_PATH/tools/idf_tools.py" install "${missing[@]}"; fi
fi
# IDF export scripts can reference unset variables.
set +u
source "$IDF_PATH/export.sh"
set -u
run_stage configure idf.py -B build set-target esp32p4
# Check the resolved values; Kconfig silently ignores obsolete or hidden options.
# Never publish a V1.1 image with the generic C6 wiring or large startup pools.
require_config() {
  if ! grep -Fxq -- "$1" sdkconfig; then
    printf 'Required P4 configuration missing: %s\n' "$1" >&2
    exit 1
  fi
}
for option in \
  'CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y' \
  'CONFIG_ESP32P4_REV_MIN_FULL=0' \
  'CONFIG_ESP32P4_REV_MAX_FULL=199' \
  'CONFIG_ESP_HOSTED_ENABLED=y' \
  'CONFIG_ESP_HOSTED_CP_TARGET_ESP32C6=y' \
  'CONFIG_ESP_HOSTED_SDIO_HOST_INTERFACE=y' \
  'CONFIG_ESP_HOSTED_SDIO_SLOT=1' \
  'CONFIG_ESP_HOSTED_SDIO_BUS_WIDTH=4' \
  'CONFIG_ESP_HOSTED_SDIO_CLOCK_FREQ_KHZ=40000' \
  'CONFIG_ESP_HOSTED_SDIO_RESET_ACTIVE_HIGH=y' \
  'CONFIG_ESP_HOSTED_SDIO_GPIO_RESET_SLAVE=32' \
  'CONFIG_ESP_HOSTED_SDIO_PIN_CLK=18' \
  'CONFIG_ESP_HOSTED_SDIO_PIN_CMD=19' \
  'CONFIG_ESP_HOSTED_SDIO_PIN_D0=17' \
  'CONFIG_ESP_HOSTED_SDIO_PIN_D1=16' \
  'CONFIG_ESP_HOSTED_SDIO_PIN_D2=15' \
  'CONFIG_ESP_HOSTED_SDIO_PIN_D3=14' \
  '# CONFIG_ESP_HOSTED_USE_MEMPOOL is not set' \
  'CONFIG_ESP_HOSTED_MEMPOOL_PREFER_SPIRAM=y' \
  'CONFIG_ESP_HOSTED_SDIO_TX_Q_SIZE=8' \
  'CONFIG_ESP_HOSTED_SDIO_RX_Q_SIZE=8' \
  '# CONFIG_ESP_HOSTED_SDIO_RX_DOUBLE_BUFFERING is not set' \
  '# CONFIG_ESP_HOSTED_TRANSPORT_RESTART_ON_FAILURE is not set' \
  'CONFIG_FREERTOS_HZ=1000' \
  'CONFIG_ESP_MAIN_TASK_STACK_SIZE=16384' \
  'CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=512' \
  'CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL=98304' \
  'CONFIG_LV_USE_BUILTIN_MALLOC=y' \
  'CONFIG_LV_MEM_SIZE_KILOBYTES=64' \
  'CONFIG_LV_COLOR_DEPTH_24=y' \
  'CONFIG_AUDIO_DECODER_MP3_SUPPORT=y' \
  'CONFIG_CAMERA_SC2336_AUTO_DETECT_MIPI_INTERFACE_SENSOR=y' \
  'CONFIG_CAMERA_SC2336_MIPI_RAW8_1024X600_30FPS=y' \
  'CONFIG_LV_DRAW_SW_DRAW_UNIT_CNT=1' \
  'CONFIG_LV_USE_LOG=y' \
  'CONFIG_LV_LOG_PRINTF=y'; do
  require_config "$option"
done
printf 'Validated V1.1 SDIO pin map and low-memory Hosted configuration.\n'
# ESP-IDF's generated Ninja graph exposes these targets. Compile the external
# JPEG project and the application component before starting the final link/
# bootloader build, so each failure has its own diagnostic stage. Keep the
# same compiler flags and final IDF verification; no warning is disabled.
ninja -C build -t targets all > "$BUILD_TMP/targets.log"
if grep -q '^jpegturbo_proj:' "$BUILD_TMP/targets.log"; then
  run_stage jpeg_dependency cmake --build build --target jpegturbo_proj --parallel 2
fi
if grep -q '^__idf_main:' "$BUILD_TMP/targets.log"; then
  run_stage app_sources cmake --build build --target __idf_main --parallel 3
fi
run_stage compile idf.py -B build build
run_stage export python tools/export_web.py build web/firmware
run_stage verify python tools/verify_release.py web/firmware
# Pin the official Espressif browser loader and publish it locally, not via a CDN.
# npm pack checks the registry tarball integrity and does not execute package scripts.
VENDOR_TMP="$BUILD_TMP/vendor"
mkdir -p "$VENDOR_TMP"
run_stage download_installer npm pack --ignore-scripts --registry=https://registry.npmjs.org --pack-destination "$VENDOR_TMP" esptool-js@0.7.1
run_stage unpack_installer python - "$VENDOR_TMP/esptool-js-0.7.1.tgz" <<'PY_VENDOR'
import json, pathlib, sys, tarfile
out=pathlib.Path('web/firmware')
with tarfile.open(sys.argv[1], 'r:gz') as archive:
    info=json.load(archive.extractfile('package/package.json'))
    assert info['name']=='esptool-js' and info['version']=='0.7.1'
    bundle=archive.extractfile('package/bundle.js').read()
    assert len(bundle)>10000
    (out/'esptool-js-0.7.1.mjs').write_bytes(bundle)
    license_name=next((n for n in archive.getnames() if n in ('package/LICENSE','package/LICENSE.md','package/LICENSE.txt')),None)
    if license_name:
        (out/'esptool-js-LICENSE.txt').write_bytes(archive.extractfile(license_name).read())
PY_VENDOR
run_stage check_site_js node --check web/assets/site.js
run_stage check_installer_js node --check web/firmware/esptool-js-0.7.1.mjs
printf 'Validated P4 firmware and installer. Publish web/.\n'
