#!/usr/bin/env bash
#
# Pair (if needed), trust and connect the "ESP32 KM Switch" BLE keyboard/mouse.
# Trusting it makes BlueZ reconnect automatically whenever the device advertises.
#
#   tools/connect.sh
#
# Overrides via env:
#   NAME="ESP32 KM Switch"    advertised device name
#   SCAN_SECONDS=15           how long to scan if the device is not known yet
set -euo pipefail

NAME="${NAME:-ESP32 KM Switch}"
SCAN_SECONDS="${SCAN_SECONDS:-15}"

find_addr() {
  bluetoothctl devices | awk -v n="$NAME" '{a=$2; $1=$2=""; sub(/^  /,""); if ($0==n) print a}' | head -n1
}

bluetoothctl power on >/dev/null || { echo "Cannot power on the Bluetooth adapter (bluetoothctl power on failed)." >&2; exit 1; }

ADDR="$(find_addr)"
if [ -z "$ADDR" ]; then
  echo "Scanning ${SCAN_SECONDS}s for \"$NAME\"..."
  bluetoothctl --timeout "$SCAN_SECONDS" scan le >/dev/null || true
  ADDR="$(find_addr)"
fi
[ -n "$ADDR" ] || { echo "\"$NAME\" not found. Is it powered and advertising?" >&2; exit 1; }
echo "Device: $ADDR"

info() { bluetoothctl info "$ADDR"; }

if ! info | grep -q "Paired: yes"; then
  echo "Pairing..."
  bluetoothctl --agent NoInputNoOutput pair "$ADDR"
fi
if ! info | grep -q "Trusted: yes"; then
  bluetoothctl trust "$ADDR" >/dev/null
fi
if ! info | grep -q "Connected: yes"; then
  echo "Connecting..."
  bluetoothctl connect "$ADDR"
  # The first link after reconnecting drops once and BlueZ re-establishes it; wait for that.
  sleep 3
  for _ in $(seq 10); do
    info | grep -q "Connected: yes" && break
    sleep 1
  done
fi

info | grep -E "Name|Paired|Trusted|Connected"
