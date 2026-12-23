#!/usr/bin/env bash
# report.sh -- the results in the runs' logs (run.sh): report.sh <out dir>
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
OUT="${1:?usage: report.sh <out dir>}"
{
    echo "### Robolectric's tests of the framework in Win.apk"
    echo
    for m in ctesque nativegraphics; do
        R="$OUT/$m"
        lines() { tr -d '\r' < "$R/run.log" | sed -n 's/.*CTESQUE: //p'; }
        lines | grep -aE '^(PASS|SKIP|FAIL) ' | LC_ALL=C sort > "$R/results.txt" || true
        grep -v '^#' "$HERE/$m/known.txt" | tr -d '\r' | LC_ALL=C sort > "$R/known.txt"
        for k in PASS SKIP FAIL; do sed -n "s/^$k \([^ ]*\).*/\1/p" "$R/results.txt" | LC_ALL=C sort > "$R/$k.txt"; done
        echo "- $m: $(wc -l < "$R/PASS.txt") pass, $(wc -l < "$R/FAIL.txt") fail, $(wc -l < "$R/SKIP.txt") skipped"
        LC_ALL=C comm -23 "$R/FAIL.txt" "$R/known.txt" | sed 's/^/- **No longer passes:** /'
        LC_ALL=C comm -12 "$R/PASS.txt" "$R/known.txt" | sed 's/$/, take it out of known.txt/; s/^/- Now passes: /'
        lines | grep -qx END || echo "- **$m stopped in** $(lines | sed -n 's/^RUN //p' | tail -n 1)"
    done
} > "$OUT/summary.md"
cat "$OUT/summary.md"
if grep -qF '**' "$OUT/summary.md"; then exit 1; fi
