#!/usr/bin/env bash
# Build firmware/log_receiver (ESP32-S3 SuperMini, host log over ESP-NOW):  tools/build_log_receiver.sh [upload]
exec "$(dirname "${BASH_SOURCE[0]}")/fw_build.sh" log_receiver "$@"
