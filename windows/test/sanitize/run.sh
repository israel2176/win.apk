#!/usr/bin/env bash
# run.sh -- the unit tests that make no Windows call, built for Linux under AddressSanitizer and
# UndefinedBehaviorSanitizer, and a libFuzzer run over the app file parser:
#
#   windows/test/sanitize/run.sh <out dir> [<fuzz seconds, default 60>]
#
# The Windows build runs the same tests (windows/CMakeLists.txt), with no sanitizer. What these tests
# cover is the code that decides with
# no Windows call so that a test can drive it (the launcher's state machines, the text input model,
# UI Automation's tree, the stamp and link parsers...), most of it reading bytes or text that came
# from outside. A test joins TESTS when it and what it links build here as they are; one that needs
# windows.h stays with the Windows build.
#
# Then apk_icon_fuzz.cpp: libFuzzer over winapk::shell::find_icon for a fixed time from a fixed seed.
# A finding is left in <out dir> (crash-*, leak-*, timeout-*, oom-*): run the fuzzer on that file to
# see it again.
#
# Needs clang with its sanitizer runtimes (Ubuntu: clang, libclang-rt-18-dev) and zlib's headers.
# Fails when a test does not build, fails, or a sanitizer or the fuzzer reports.
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
WIN="$(cd -- "$HERE/../.." && pwd)"
OUT="${1:?usage: run.sh <out dir> [<fuzz seconds>]}"
SECONDS_TO_FUZZ="${2:-60}"
mkdir -p "$OUT"
OUT="$(cd -- "$OUT" && pwd)"
CXX="${CXX:-clang++}"
FLAGS=(-std=c++17 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined
       -I "$WIN/include" -I "$WIN/host" -I "$WIN/src" -I "$WIN/launcher" -I "$WIN/shell")
# A report ends the test: UBSan's would otherwise be a line in a log that passed.
export UBSAN_OPTIONS="${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}"

# "<test>[ <more sources, relative to windows/>...][ -l<library>]"
TESTS=(
    "android_paths_test"
    "aot_stamp_test"
    "apk_icon_test shell/apk_icon.cpp -lz"
    "applink_match_test"
    "bluetooth_test"
    "device_props_test"
    "frame_times_test"
    "host_code_test"
    "launcher_state_test"
    "linux_syscalls_test"
    "log_excerpt_test"
    "machine_load_test"
    "primary_abi_test"
    "print_layout_test"
    "sensor_model_test"
    "swap_pacing_test"
    "system_locales_test"
    "text_input_model_test host/text_input_model.cpp"
    "toast_xml_test"
    "uia_tree_test host/uia_tree.cpp"
    "user_verification_test"
    "vsync_clock_test"
    "webview_file_urls_test"
    "webview_universal_test"
)

failed=()
for spec in "${TESTS[@]}"; do
    read -r -a parts <<< "$spec"
    name="${parts[0]}"
    args=("$WIN/test/$name.cpp")
    for p in "${parts[@]:1}"; do
        if [[ "$p" == -l* ]]; then args+=("$p"); else args+=("$WIN/$p"); fi
    done
    if ! "$CXX" "${FLAGS[@]}" "${args[@]}" -o "$OUT/$name" > "$OUT/$name.build.log" 2>&1; then
        echo "[sanitize] $name: did not build"
        tail -n 30 "$OUT/$name.build.log"
        failed+=("$name (build)")
        continue
    fi
    # In the out folder: a test that writes a file writes it there.
    if (cd "$OUT" && "./$name" > "$name.log" 2>&1); then
        echo "[sanitize] $name: passed"
    else
        echo "[sanitize] $name: FAILED"
        tail -n 60 "$OUT/$name.log"
        failed+=("$name")
    fi
done

echo "[sanitize] apk_icon_fuzz: $SECONDS_TO_FUZZ s"
if "$CXX" -std=c++17 -O1 -g -fno-omit-frame-pointer -fsanitize=fuzzer,address,undefined \
        -fno-sanitize-recover=undefined -Wno-unused-function -I "$WIN/shell" \
        "$HERE/apk_icon_fuzz.cpp" "$WIN/shell/apk_icon.cpp" -lz -o "$OUT/apk-icon-fuzz" > "$OUT/apk-icon-fuzz.build.log" 2>&1; then
    mkdir -p "$OUT/corpus"
    # An app file's parts are small; 64 KB reaches every limit the parser has without spending the
    # time on copying. One input may take 10 s and 2 GB before it is a finding of its own.
    if (cd "$OUT" && ./apk-icon-fuzz corpus -seed=1 -max_total_time="$SECONDS_TO_FUZZ" -max_len=65536 -timeout=10 \
            -rss_limit_mb=2048 -print_final_stats=1 > apk-icon-fuzz.log 2>&1); then
        grep -E '^(Done|stat::number_of_executed_units|stat::new_units_added)' "$OUT/apk-icon-fuzz.log" || true
        echo "[sanitize] apk_icon_fuzz: nothing found"
    else
        echo "[sanitize] apk_icon_fuzz: FOUND"
        tail -n 80 "$OUT/apk-icon-fuzz.log"
        failed+=("apk_icon_fuzz")
    fi
else
    echo "[sanitize] apk_icon_fuzz: did not build"
    tail -n 30 "$OUT/apk-icon-fuzz.build.log"
    failed+=("apk_icon_fuzz (build)")
fi

if (( ${#failed[@]} )); then
    echo "[sanitize] FAILED: ${failed[*]}"
    exit 1
fi
echo "[sanitize] OK: ${#TESTS[@]} tests and the fuzzer"
