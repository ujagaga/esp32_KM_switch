#!/usr/bin/env bash
# Build firmware/host_usb:  tools/build_host_usb.sh [upload]   (PORT=/dev/ttyACM0 by default)
exec "$(dirname "${BASH_SOURCE[0]}")/fw_build.sh" host_usb "$@"
