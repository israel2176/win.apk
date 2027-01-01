#!/usr/bin/env bash
# run.sh -- the API-surface gate: Android's public API, member by member, against the staged runtime
# (README.md beside this file):
#
#   windows/test/apicheck/run.sh <android.jar> <stage> [out]
#
# <android.jar> is the SDK's for API 34 ($ANDROID_HOME/platforms/android-34/android.jar). <stage> has
# the framework's jars (stage_runtime.sh; CI: the runtime-stage artifact); its jre, when it is there,
# is the JDK whose classes count, else the JDK running this. Linux or MSYS2, a JDK 21 or later.
# Writes <out>/missing.txt, every member that does not resolve (ApiSurface.java), and
# <out>/summary.md (default <stage>/.build/apicheck), and compares with missing.txt beside this file:
# it fails when a member is missing that the list does not have. Without that file it writes it from
# this run and passes: that is how the list is seeded.
set -euo pipefail

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
USAGE="usage: run.sh <android.jar> <stage> [out]"
SDK="${1:?$USAGE}"
STAGE="$(cd -- "${2:?$USAGE}" && pwd)"
OUT="${3:-$STAGE/.build/apicheck}"
mkdir -p "$OUT"
OUT="$(cd -- "$OUT" && pwd)"
[[ -f "$SDK" ]] || { echo "[apicheck] no $SDK" >&2; exit 2; }
JAVA="${JAVA_HOME:+$JAVA_HOME/bin/}java"
native_path() { if command -v cygpath > /dev/null 2>&1; then cygpath -m "$1"; else printf '%s\n' "$1"; fi; }

ARGS=()
# The shipped JDK (bake_jre.sh) where the stage has it: trimmed to the modules the runtime runs on.
if [[ -f "$STAGE/jre/lib/modules" && -f "$STAGE/jre/lib/jrt-fs.jar" ]]; then
    ARGS+=(--jdk "$(native_path "$STAGE/jre")")
fi
KNOWN="$HERE/missing.txt"
[[ -f "$KNOWN" ]] && ARGS+=(--known "$(native_path "$KNOWN")")

status=0
rm -f "$OUT/missing.txt"
"$JAVA" "$(native_path "$HERE/ApiSurface.java")" "${ARGS[@]}" "$(native_path "$SDK")" "$(native_path "$STAGE/lib")" \
    "$(native_path "$OUT/missing.txt")" > "$OUT/apicheck.log" 2>&1 || status=$?
tr -d '\r' < "$OUT/apicheck.log" > "$OUT/apicheck.txt"
# The log can be thousands of "newly present" lines after a big step: the ends of it here, all in <out>.
grep -a -E '^\[apicheck\]|^NEW ' "$OUT/apicheck.txt" | head -200 || true
# Nothing was compared: the arguments, a jar or the JDK's image.
[[ -f "$OUT/missing.txt" ]] || { cat "$OUT/apicheck.txt" >&2; exit 2; }
if [[ $status -eq 0 && ! -f "$KNOWN" ]]; then
    {
        echo "# Android 14's public API (the SDK's android.jar, API 34) that does not resolve in Win.apk:"
        echo "# windows/test/apicheck/README.md. Written by run.sh; a change may take lines out, never add one."
        cat "$OUT/missing.txt"
    } > "$KNOWN"
    echo "[apicheck] no missing.txt yet: written from this run, $(wc -l < "$OUT/missing.txt") lines." \
        "Check it in ($KNOWN)"
fi
{
    echo "### API surface (android.jar, API 34)"
    echo
    grep -a -E '^\[apicheck\]' "$OUT/apicheck.txt" | sed 's/^\[apicheck\] /- /' || true
    echo "- by kind: $(cut -c1 "$OUT/missing.txt" | sort | uniq -c | awk '{printf "%s%s %s", s, $2, $1; s=", "}')"
    if grep -a -q '^NEW ' "$OUT/apicheck.txt"; then
        echo
        echo "No longer resolving:"
        echo
        grep -a '^NEW ' "$OUT/apicheck.txt" | head -100 | sed 's/^NEW /- `/; s/$/`/'
    fi
    gone="$(grep -a -c '^newly present ' "$OUT/apicheck.txt" || true)"
    if [[ "$gone" != 0 ]]; then
        echo
        echo "$gone lines of missing.txt resolve now (\`newly present\` in apicheck.txt): take them out of the list."
    fi
} > "$OUT/summary.md"
exit "$status"
