#!/usr/bin/env bash
# Build firmware/client_c3_ble:  tools/build_client_c3_ble.sh [upload]   (PORT=/dev/ttyACM0 by default)
exec "$(dirname "${BASH_SOURCE[0]}")/fw_build.sh" client_c3_ble "$@"
