#!/usr/bin/env bash
set -Eeuo pipefail
cd "$(dirname "$0")/.."
trap 'echo "P4 build failed; website firmware will not be published." >&2' ERR
ROOT="$PWD"
rm -rf web/firmware build sdkconfig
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
idf.py -B build set-target esp32p4
grep -qx 'CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y' sdkconfig
grep -qx 'CONFIG_ESP32P4_REV_MIN_FULL=0' sdkconfig
grep -qx 'CONFIG_ESP32P4_REV_MAX_FULL=199' sdkconfig
idf.py -B build build
python tools/export_web.py build web/firmware
python tools/verify_release.py web/firmware
if command -v node >/dev/null 2>&1; then node --check web/assets/site.js; fi
printf 'Validated P4 firmware and installer. Publish web/.\n'
