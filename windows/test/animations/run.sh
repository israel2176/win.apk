#!/usr/bin/env bash
# Runs the window animations test (build.sh's animations.apk): when the activities under and over a transition
# are stopped and destroyed, and the last frame, in the middle of one: the activity opening (blue) half its width
# in, its dismissed dialog (green) with it, over the one it opened from (red) at half its alpha.
#
#   windows/test/animations/run.sh <winapk-runtime.exe> <animations.apk> <out dir>
set -euo pipefail

RUNTIME="${1:?usage: run.sh <winapk-runtime.exe> <animations.apk> <out dir>}"
APK="${2:?usage: run.sh <winapk-runtime.exe> <animations.apk> <out dir>}"
OUT="${3:?usage: run.sh <winapk-runtime.exe> <animations.apk> <out dir>}"
mkdir -p "$OUT"
native() { if command -v cygpath > /dev/null 2>&1; then cygpath -w "$1"; else printf '%s\n' "$1"; fi; }
log="$OUT/animations.log"
rm -rf "$OUT/data"
# Ten seconds of display frames: the last transition starts about six in and holds still for nine.
WINAPK_AOSP_VIEWS_TRACE=1 WINAPK_HEADLESS_FRAME="$(native "$OUT/animations.bmp")" \
    WINAPK_HEADLESS_EXIT_AFTER_FRAMES=600 timeout 600 "$RUNTIME" \
    --apk "$(native "$APK")" --data "$(native "$OUT/data")" > "$log" 2>&1 || { tail -n 100 "$log"; exit 1; }
fail=0
for line in "SecondActivity: enter 450 ms, exit 450 ms" "ANIMATIONS: first stopped, after the transition true" \
    "ANIMATIONS: second destroyed, after the transition true" "FirstActivity type=2: 220 ms" \
    "FirstActivity type=2: 150 ms" "SecondActivity: enter 9000 ms, exit 9000 ms" \
    "ANIMATIONS: dialog dismissed in the transition"; do
    if grep -aqF "$line" "$log"; then echo "  ok: $line"; else echo "  MISSING: $line"; fail=1; fi
done
"${PYTHON:-python3}" "$(dirname "$0")/../frame_pixels.py" "$OUT/animations.bmp" "the activity under=7f0000@25,50" \
    "the activity opening=0000ff@75,50" "its dismissed dialog=00ff00@75,90" "beside the dialog=7f0000@25,90" || fail=1
exit "$fail"
