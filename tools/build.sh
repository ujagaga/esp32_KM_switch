#!/usr/bin/env bash
#
# Build (and optionally flash) the firmware with ESP-IDF.
#
#   tools/build.sh            compile
#   tools/build.sh upload     compile and flash over USB
#
# Overrides via env:
#   IDF_PATH=~/esp/esp-idf    ESP-IDF checkout (export.sh is sourced if idf.py is not on PATH)
#   PORT=/dev/ttyACM0         serial port for upload
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ACTION=""
for arg in "$@"; do
  case "$arg" in
    upload) ACTION="upload" ;;
    *) echo "Unknown argument: $arg" >&2; exit 2 ;;
  esac
done
PORT="${PORT:-/dev/ttyACM0}"

if ! command -v idf.py >/dev/null 2>&1; then
  IDF_PATH="${IDF_PATH:-$HOME/esp/esp-idf}"
  [ -f "$IDF_PATH/export.sh" ] || {
    echo "ESP-IDF not found at $IDF_PATH. Install: https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/get-started/" >&2
    exit 1
  }
  . "$IDF_PATH/export.sh" >/dev/null
fi

cd "$REPO_DIR"
idf.py build

if [ "$ACTION" = "upload" ]; then
  idf.py -p "$PORT" flash
fi
