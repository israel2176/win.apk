#!/usr/bin/env bash
# Runs the NDK libraries' test (build.sh's ndklibs.apk) and checks its NDKLIBS lines: every check ok, to the last one,
# which is the death of the other process (its isolated service's).
#
#   windows/test/ndklibs/run.sh <winapk-runtime.exe> <ndklibs.apk> <out dir>
set -euo pipefail

RUNTIME="${1:?usage: run.sh <winapk-runtime.exe> <ndklibs.apk> <out dir>}"
APK="${2:?usage: run.sh <winapk-runtime.exe> <ndklibs.apk> <out dir>}"
OUT="${3:?usage: run.sh <winapk-runtime.exe> <ndklibs.apk> <out dir>}"
mkdir -p "$OUT"
native() { if command -v cygpath > /dev/null 2>&1; then cygpath -w "$1"; else printf '%s\n' "$1"; fi; }
log="$OUT/ndklibs.log"
rm -rf "$OUT/data"
WINAPK_HEADLESS_EXIT_AFTER_FRAMES=1500 timeout 600 "$RUNTIME" --apk "$(native "$APK")" \
    --data "$(native "$OUT/data")" > "$log" 2>&1 || { tail -n 100 "$log"; exit 1; }
grep -aoE "NDKLIBS (ok|FAIL|done).*" "$log" | sort -u
if grep -aq "NDKLIBS FAIL" "$log" || ! grep -aq "NDKLIBS done" "$log"; then
    tail -n 100 "$log"
    exit 1
fi
