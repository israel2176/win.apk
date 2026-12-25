#!/usr/bin/env bash
# report.sh -- the results in one run's log (run.sh): report.sh <run.log> <out dir>
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
LOG="${1:?usage: report.sh <run.log> <out dir>}"
OUT="${2:?usage: report.sh <run.log> <out dir>}"
lines() { tr -d '\r' < "$LOG" | sed -n 's/.*JNICTS: //p'; }
lines | grep -aE '^(PASS|FAIL) ' | LC_ALL=C sort > "$OUT/results.txt" || true
grep -v '^#' "$HERE/known.txt" | tr -d '\r' | LC_ALL=C sort > "$OUT/known.txt"
sed -n 's/^FAIL \([^ ]*\).*/\1/p' "$OUT/results.txt" | LC_ALL=C sort > "$OUT/failed.txt"
sed -n 's/^PASS \([^ ]*\).*/\1/p' "$OUT/results.txt" | LC_ALL=C sort > "$OUT/passed.txt"
status=0
{
    echo "### CtsJniTestCases in Win.apk"
    echo
    echo "- $(wc -l < "$OUT/passed.txt") of $(wc -l < "$OUT/results.txt") pass"
    LC_ALL=C comm -23 "$OUT/failed.txt" "$OUT/known.txt" | sed 's/^/- **No longer passes:** /'
    LC_ALL=C comm -12 "$OUT/passed.txt" "$OUT/known.txt" | sed 's/$/, take it out of known.txt/; s/^/- Now passes: /'
    lines | grep -qx END || echo "- **The run stopped in** $(lines | sed -n 's/^RUN //p' | tail -n 1)"
} > "$OUT/summary.md"
cat "$OUT/summary.md"
if grep -qF '**' "$OUT/summary.md"; then status=1; fi
exit $status
