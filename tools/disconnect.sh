#!/usr/bin/env bash
#
# Disconnect the "ESP32 KM Switch" from this computer so another host can connect.
# The device is untrusted (pairing kept) so BlueZ does not reconnect it automatically.
# tools/connect.sh trusts and reconnects it.
# (bluetoothctl block/unblock is not used: after unblock this adapter failed to reconnect
#  with le-connection-abort-by-local until it was power-cycled.)
#
#   tools/disconnect.sh
#
# Overrides via env:
#   NAME="ESP32 KM Switch"    advertised device name
set -euo pipefail

NAME="${NAME:-ESP32 KM Switch}"

ADDR="$(bluetoothctl devices | awk -v n="$NAME" '{a=$2; $1=$2=""; sub(/^  /,""); if ($0==n) print a}' | head -n1)"
[ -n "$ADDR" ] || { echo "\"$NAME\" is not known to this computer." >&2; exit 1; }

bluetoothctl untrust "$ADDR" >/dev/null
bluetoothctl disconnect "$ADDR" >/dev/null || true

bluetoothctl info "$ADDR" | grep -E "Name|Trusted|Connected"
