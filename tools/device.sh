#!/usr/bin/env bash
# The PaperMono on the USB cable: build and flash, keep the serial log, read
# the core dump after a crash.
#
#   tools/device.sh flash [PORT]     build the firmware (build-device/) and flash it
#   tools/device.sh log [PORT]       serial log on the screen and in build-device/logs/<time>.log
#   tools/device.sh run [PORT]       flash, then log
#   tools/device.sh coredump [PORT]  the core dump of the last crash (backtrace per task)
#
# PORT defaults to /dev/ttyACM0 (the ESP32-S3's own USB). Needs ESP-IDF
# (IDF_PATH, default ~/esp/esp-idf). Quit the log with Ctrl+].
set -euo pipefail

cd "$(dirname "$0")/.."
BUILD=build-device
cmd=${1:-}
PORT=${2:-/dev/ttyACM0}
case "$cmd" in
flash | log | run | coredump) ;;
*)
    sed -n '2,11p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
    ;;
esac

export IDF_PATH=${IDF_PATH:-$HOME/esp/esp-idf}
if [ ! -f "$IDF_PATH/export.sh" ]; then
    echo "ESP-IDF not found (IDF_PATH=$IDF_PATH)" >&2
    exit 1
fi
# shellcheck disable=SC1091
. "$IDF_PATH/export.sh" >/dev/null

log() {
    mkdir -p "$BUILD/logs"
    local file
    file="$BUILD/logs/$(date +%Y%m%d-%H%M%S).log"
    echo "log: $file"
    # idf.py monitor decodes backtraces with the ELF of this build.
    idf.py -B "$BUILD" -p "$PORT" monitor 2>&1 | tee "$file"
}

case "$cmd" in
flash)
    idf.py -B "$BUILD" -p "$PORT" build flash
    ;;
log)
    log
    ;;
run)
    idf.py -B "$BUILD" -p "$PORT" build flash
    log
    ;;
coredump)
    idf.py -B "$BUILD" -p "$PORT" coredump-info
    ;;
esac
