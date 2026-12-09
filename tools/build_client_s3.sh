#!/usr/bin/env bash
# Build firmware/client_s3:  tools/build_client_s3.sh [upload]   (PORT=/dev/ttyACM0 by default)
exec "$(dirname "${BASH_SOURCE[0]}")/fw_build.sh" client_s3 "$@"
