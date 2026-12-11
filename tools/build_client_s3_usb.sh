#!/usr/bin/env bash
# Build firmware/client_s3_usb:  tools/build_client_s3_usb.sh [upload]   (PORT=/dev/ttyACM0 by default)
exec "$(dirname "${BASH_SOURCE[0]}")/fw_build.sh" client_s3_usb "$@"
