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
# Pin the official Espressif browser loader and publish it locally, not via a CDN.
# npm pack checks the registry tarball integrity and does not execute package scripts.
VENDOR_TMP="$(mktemp -d)"
trap 'rm -rf "$VENDOR_TMP"' EXIT
npm pack --ignore-scripts --registry=https://registry.npmjs.org --pack-destination "$VENDOR_TMP" esptool-js@0.7.1
python - "$VENDOR_TMP/esptool-js-0.7.1.tgz" <<'PY_VENDOR'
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
node --check web/assets/site.js
node --check web/firmware/esptool-js-0.7.1.mjs
printf 'Validated P4 firmware and installer. Publish web/.\n'
