#!/usr/bin/env bash
# Local CI for Mosscode. Runs automatically before every push (.githooks/pre-push).
#
#   tools/ci.sh                    all steps
#   MC_CI_SKIP_ESP=1 tools/ci.sh   without the device build
#
# Build output goes to build-ci/; the log of a failed step is printed.
set -euo pipefail

cd "$(dirname "$0")/.."
ROOT=$PWD
OUT=$ROOT/build-ci
mkdir -p "$OUT"
START=$(date +%s)

run() {
    local name=$1
    shift
    local log="$OUT/$(printf %s "$name" | tr -c "a-zA-Z0-9\n" "_").log"
    printf '%-40s' "$name"
    if "$@" >"$log" 2>&1; then
        echo "ok"
    else
        echo "FAILED"
        echo "---- $log (last 60 lines) ----"
        tail -n 60 "$log"
        exit 1
    fi
}

host_build() { # dir, extra cmake args...
    local dir=$1
    shift
    cmake -S host -B "$dir" "$@" && cmake --build "$dir" -j && ctest --test-dir "$dir" --output-on-failure
}

esp_build() {
    export IDF_PATH=${IDF_PATH:-$HOME/esp/esp-idf}
    if [ ! -f "$IDF_PATH/export.sh" ]; then
        echo "ESP-IDF not found (IDF_PATH=$IDF_PATH). Set IDF_PATH or MC_CI_SKIP_ESP=1."
        return 1
    fi
    # shellcheck disable=SC1091
    . "$IDF_PATH/export.sh"
    idf.py -B "$OUT/esp" build
    python3 tools/check_layers.py --libs "$OUT/esp/esp-idf" --nm xtensa-esp32s3-elf-nm
}

if [ -n "$(git status --porcelain 2>/dev/null)" ]; then
    echo "note: working tree has uncommitted changes; CI checks the files on disk"
fi

run "layer check (sources)" python3 tools/check_layers.py
run "layer checker tests" python3 -m unittest tools/test_check_layers.py
run "host build and tests" host_build "$OUT/host"
run "host tests with ASan/UBSan" host_build "$OUT/asan" \
    -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined" \
    -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
run "host tests with TSan" host_build "$OUT/tsan" \
    -DCMAKE_C_FLAGS="-fsanitize=thread" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=thread"
if [ "${MC_CI_SKIP_ESP:-0}" = "1" ]; then
    echo "esp32s3 build                           skipped (MC_CI_SKIP_ESP=1)"
else
    run "esp32s3 build and symbol check" esp_build
fi

echo "CI passed in $(( $(date +%s) - START )) s"
