#!/usr/bin/env bash
set -Eeuo pipefail
cd "$(dirname "$0")/.."
trap 'echo "P4 build failed; website firmware will not be published." >&2' ERR
ROOT="$PWD"
rm -rf web/firmware build sdkconfig
export IDF_TOOLS_PATH="${IDF_TOOLS_PATH:-$ROOT/.idf/tools}"
if [[ -z "${IDF_PATH:-}" || ! -f "$IDF_PATH/export.sh" ]]; then
  export IDF_PATH="$ROOT/.idf/esp-idf"
  if [[ ! -d "$IDF_PATH/.git" ]]; then
    mkdir -p "$ROOT/.idf"
    git clone --depth 1 --branch v5.5.4 --recursive --shallow-submodules https://github.com/espressif/esp-idf.git "$IDF_PATH"
  fi
  "$IDF_PATH/install.sh" esp32p4
fi
# IDF export scripts can reference unset variables.
set +u
source "$IDF_PATH/export.sh"
set -u
idf.py -B build set-target esp32p4
idf.py -B build build
python tools/export_web.py build web/firmware
python tools/verify_release.py web/firmware
if command -v node >/dev/null 2>&1; then node --check web/assets/site.js; fi
printf 'Validated P4 firmware and installer. Publish web/.\n'
