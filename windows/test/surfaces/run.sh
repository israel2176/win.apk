#!/usr/bin/env bash
# Runs the surfaces test (build.sh's surfaces.apk): its SURFACES lines, and on the last frame the surface on top of
# its window (red) and the HARDWARE bitmap (green), each where its view is.
#
#   windows/test/surfaces/run.sh <winapk-runtime.exe> <surfaces.apk> <out dir>
set -euo pipefail

RUNTIME="${1:?usage: run.sh <winapk-runtime.exe> <surfaces.apk> <out dir>}"
APK="${2:?usage: run.sh <winapk-runtime.exe> <surfaces.apk> <out dir>}"
OUT="${3:?usage: run.sh <winapk-runtime.exe> <surfaces.apk> <out dir>}"
mkdir -p "$OUT"
native() { if command -v cygpath > /dev/null 2>&1; then cygpath -w "$1"; else printf '%s\n' "$1"; fi; }
log="$OUT/surfaces.log"
rm -rf "$OUT/data"
WINAPK_HEADLESS_FRAME="$(native "$OUT/surfaces.bmp")" WINAPK_HEADLESS_EXIT_AFTER_FRAMES=300 timeout 600 "$RUNTIME" \
    --apk "$(native "$APK")" --data "$(native "$OUT/data")" > "$log" 2>&1 || { tail -n 100 "$log"; exit 1; }
fail=0
for line in "hardware bitmap ARGB_8888" "surface on top drew" "texture drew 30 frames" \
    "pixelcopy result 0 pixel at the hardware bitmap ff00ff00"; do
    if grep -aqF "SURFACES: $line" "$log"; then echo "  ok: $line"; else echo "  MISSING: $line"; fail=1; fi
done
"${PYTHON:-python3}" "$(dirname "$0")/../frame_pixels.py" "$OUT/surfaces.bmp" "the surface on top=ff0000@75,30" \
    "the hardware bitmap=00ff00@25,60" || fail=1
exit "$fail"
