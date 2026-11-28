#!/usr/bin/env bash
# Build and/or flash an ESP32 board against a local ESP-IDF 6.x:
#   esp32_idf6_build.sh <board> [--flash | --flash-only] [--port P] [waf targets...]   (default target: copter)
# IDF_PATH defaults to ../../SDKs/esp-idf next to this checkout's parent folder; the port defaults to $ESP32_PORT.
set -eo pipefail

usage="usage: $0 <board> [--flash | --flash-only] [--port P] [waf targets...]"
board="${1:?$usage}"
shift
build=1
flash=0
port="${ESP32_PORT:-}"
targets=()
while [ $# -gt 0 ]; do
    case "$1" in
        --flash) flash=1 ;;
        --flash-only) flash=1; build=0 ;;
        --port) port="${2:?$usage}"; shift ;;
        *) targets+=("$1") ;;
    esac
    shift
done
[ ${#targets[@]} -gt 0 ] || targets=(copter)
if [ "$flash" = 1 ] && [ -z "$port" ]; then
    echo "$usage (no --port and ESP32_PORT unset)" >&2
    exit 2
fi

root="$(cd "$(dirname "$0")/../.." && pwd)"
export IDF_PATH="${IDF_PATH:-$(cd "$root/../../SDKs/esp-idf" && pwd)}"
# shellcheck disable=SC1091
. "$IDF_PATH/export.sh" > /dev/null

if [ "$build" = 1 ]; then
    cd "$root"
    # waf keeps one current board per checkout, so builds from parallel sessions must queue
    lock="$root/build/.esp32_build.lock"
    mkdir -p "$root/build"
    until mkdir "$lock" 2>/dev/null; do
        owner_pid="$(cat "$lock/pid" 2>/dev/null)"
        if [ -n "$owner_pid" ] && ! kill -0 "$owner_pid" 2>/dev/null; then
            echo "removing stale build lock (pid $owner_pid gone)"
            rm -rf "$lock"
            continue
        fi
        echo "waiting for build lock ($(cat "$lock/owner" 2>/dev/null))"
        sleep 10
    done
    echo "$board pid $$" > "$lock/owner"
    echo "$$" > "$lock/pid"
    trap 'rm -rf "$lock"' EXIT
    ./waf configure --board "$board"
    ./waf "${targets[@]}"
    echo "BUILD OK: $board ${targets[*]}"
fi

if [ "$flash" = 1 ]; then
    cd "$root/build/$board/esp-idf_build"
    # the chip comes from the build's own sdkconfig (esp32, esp32s3, ...)
    chip="$(sed -n 's/^CONFIG_IDF_TARGET="\(.*\)"$/\1/p' sdkconfig)"
    esptool --chip "$chip" -p "$port" -b 460800 write-flash @flash_args
    echo "FLASH OK: $board"
fi
