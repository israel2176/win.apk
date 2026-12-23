#!/usr/bin/env bash
# run.sh -- CtsJniTestCases (build.sh's jnicts.apk) in Win.apk, each test's result against known.txt:
#
#   windows/test/jnicts/run.sh <winapk-runtime.exe> <jnicts.apk> <out dir>
#
# Writes <out>/results.txt ("<PASS|FAIL> <class>.<test> <why>") and <out>/summary.md. Fails when a test
# known.txt does not name fails, or when the run does not reach its end (a test that ended the process).
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
RUNTIME="${1:?usage: run.sh <winapk-runtime.exe> <jnicts.apk> <out dir>}"
APK="${2:?usage: run.sh <winapk-runtime.exe> <jnicts.apk> <out dir>}"
OUT="${3:?usage: run.sh <winapk-runtime.exe> <jnicts.apk> <out dir>}"
mkdir -p "$OUT"
native() { if command -v cygpath > /dev/null 2>&1; then cygpath -w "$1"; else printf '%s\n' "$1"; fi; }
rm -rf "$OUT/data"
WINAPK_HEADLESS=1 timeout 300 "$RUNTIME" --apk "$(native "$APK")" --data "$(native "$OUT/data")" > "$OUT/run.log" 2>&1 ||
    echo "[jnicts] the runtime ended with $?"
"$HERE/report.sh" "$OUT/run.log" "$OUT"
