#!/usr/bin/env bash
# Local CI for Mosscode. Runs automatically before every push (.githooks/pre-push).
#
#   tools/ci.sh                    all steps
#   MC_CI_SKIP_ESP=1 tools/ci.sh   without the device build
#
# Build output goes to build-ci/; the log of a failed step is printed.
# The simulator demo runs once with ASan/UBSan and once with TSan, side by
# side, each on its own simulated radio (MC_SIM_RADIO_PORT), next to the
# device build.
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

# Steps in the background: started with run_bg, reported by wait_bg.
BG_NAMES=()
BG_LOGS=()

run_bg() {
    local name=$1
    shift
    local log="$OUT/$(printf %s "$name" | tr -c "a-zA-Z0-9\n" "_").log"
    rm -f "$log.rc"
    ( set +e; "$@" >"$log" 2>&1; echo $? >"$log.rc" ) &
    BG_NAMES+=("$name")
    BG_LOGS+=("$log")
}

wait_bg() {
    wait
    local failed=0
    for i in "${!BG_NAMES[@]}"; do
        local log=${BG_LOGS[$i]}
        printf '%-40s' "${BG_NAMES[$i]}"
        if [ "$(cat "$log.rc" 2>/dev/null)" = "0" ]; then
            echo "ok"
        else
            echo "FAILED"
            echo "---- $log (last 60 lines) ----"
            tail -n 60 "$log"
            failed=1
        fi
    done
    BG_NAMES=()
    BG_LOGS=()
    [ "$failed" = 0 ] || exit 1
}

host_build() { # dir, extra cmake args...: build and unit tests (the demo runs separately)
    local dir=$1
    shift
    cmake -S host -B "$dir" "$@" && cmake --build "$dir" -j && ctest --test-dir "$dir" --output-on-failure -E sim_demo
}

sim_demo() { # build dir, radio port
    MC_SIM_RADIO_PORT=$2 ctest --test-dir "$1" --output-on-failure -R sim_demo
}

esp_build() {
    export IDF_PATH=${IDF_PATH:-$HOME/esp/esp-idf}
    if [ ! -f "$IDF_PATH/export.sh" ]; then
        echo "ESP-IDF not found (IDF_PATH=$IDF_PATH). Set IDF_PATH or MC_CI_SKIP_ESP=1."
        return 1
    fi
    # shellcheck disable=SC1091
    . "$IDF_PATH/export.sh"
    # Chained: inside "if" or "set +e" bash ignores errexit in functions, so
    # only the status of the last command would count.
    idf.py -B "$OUT/esp" build &&
        python3 tools/check_layers.py --libs "$OUT/esp/esp-idf" --nm xtensa-esp32s3-elf-nm
}

if [ -n "$(git status --porcelain 2>/dev/null)" ]; then
    echo "note: working tree has uncommitted changes; CI checks the files on disk"
fi

run "layer check (sources)" python3 tools/check_layers.py
run "layer checker tests" python3 -m unittest tools/test_check_layers.py
run "text table generator tests" python3 -m unittest tools/lang/test_gen_strings.py
run "test language pack matches the tables" python3 tools/lang/check_pack.py test/store/lang-pl/assets/strings.txt
run "text tables up to date" python3 tools/lang/gen_strings.py --check \
    $(find components apps main test/lang -name strings.tsv -not -path "*/third_party/*" | sort)
run "host build and tests" host_build "$OUT/host"
run "host build and tests with ASan/UBSan" host_build "$OUT/asan" \
    -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined" \
    -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
run "host build and tests with TSan" host_build "$OUT/tsan" \
    -DCMAKE_C_FLAGS="-fsanitize=thread" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=thread"
run_bg "simulator demo with ASan/UBSan" sim_demo "$OUT/asan" 47801
run_bg "simulator demo with TSan" sim_demo "$OUT/tsan" 47802
if [ "${MC_CI_SKIP_ESP:-0}" = "1" ]; then
    echo "esp32s3 build                           skipped (MC_CI_SKIP_ESP=1)"
else
    run_bg "esp32s3 build and symbol check" esp_build
fi
wait_bg

echo "CI passed in $(( $(date +%s) - START )) s"
