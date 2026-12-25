#!/usr/bin/env bash
# run.sh -- build.sh's two apps in Win.apk, each test's result against the module's known.txt:
#
#   windows/test/ctesque/run.sh <winapk-runtime.exe> <apk dir> <out dir>
#
# <apk dir> is build.sh's out dir. Writes <out>/<module>/results.txt ("<PASS|SKIP|FAIL> <class>.<test> <why>") and
# <out>/summary.md. Fails when a test known.txt does not name fails, or a run does not reach its end (a test that
# ended the process).
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
RUNTIME="${1:?usage: run.sh <winapk-runtime.exe> <apk dir> <out dir>}"
APKS="${2:?usage: run.sh <winapk-runtime.exe> <apk dir> <out dir>}"
OUT="${3:?usage: run.sh <winapk-runtime.exe> <apk dir> <out dir>}"
native() { if command -v cygpath > /dev/null 2>&1; then cygpath -w "$1"; else printf '%s\n' "$1"; fi; }
for m in ctesque nativegraphics; do
    mkdir -p "$OUT/$m"
    # A data folder left from an earlier run holds its databases.
    rm -rf "${OUT:?}/$m/data"
    WINAPK_HEADLESS=1 timeout 600 "$RUNTIME" --apk "$(native "$APKS/$m.apk")" --data "$(native "$OUT/$m/data")" \
        > "$OUT/$m/run.log" 2>&1 || echo "[ctesque] $m: the runtime ended with $?" &
done
wait
"$HERE/report.sh" "$OUT"
