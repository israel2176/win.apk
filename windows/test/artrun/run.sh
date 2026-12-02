#!/usr/bin/env bash
# run.sh -- ART's own run-tests through Win.apk's DEX converter, on HotSpot
# (docs/research/core-compat.md, section 7):
#
#   windows/test/artrun/run.sh <stage> <deps> [out]
#
# Android's runtime tests (platform/art, test/, android-14.0.0_r1) are small programs with the
# output ART gives. Each one that is plain Java (a src/ folder and expected-stdout.txt; no native
# library, smali, second dex or build script of its own, and no library name asked of its
# arguments) goes the way an app's code does: javac, d8 to DEX, com.macapk.dex.Main to JVM classes,
# then java over the stage's framework, and its standard output is compared with ART's.
#
# <stage> has the framework's jars (stage_runtime.sh; CI: the runtime-stage artifact). <deps> gets
# ART's test folder and R8 (d8) once. Linux. Writes <out>/results.tsv (test, then pass, differs,
# timeout, javac, d8 or convert) and <out>/summary.md, and says which tests of pass.txt (beside this
# file: the ones that passed when it was last written) no longer pass, and which new ones do.
# Informational: it fails only when no test ran.
set -euo pipefail

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
STAGE="$(cd -- "${1:?usage: run.sh <stage> <deps> [out]}" && pwd)"
mkdir -p "${2:?usage: run.sh <stage> <deps> [out]}"
DEPS="$(cd -- "$2" && pwd)"
OUT="${3:-$STAGE/.build/artrun}"
mkdir -p "$OUT"
OUT="$(cd -- "$OUT" && pwd)"
ART_TAG=android-14.0.0_r1
R8_VERSION=8.13.25
JOBS="${ARTRUN_JOBS:-$(nproc)}"

if [[ ! -d "$DEPS/art-test/001-HelloWorld" ]]; then
    mkdir -p "$DEPS/art-test"
    curl -fsSL --retry 3 "https://android.googlesource.com/platform/art/+archive/refs/tags/$ART_TAG/test.tar.gz" |
        tar xz -C "$DEPS/art-test"
fi
R8="$DEPS/r8-$R8_VERSION.jar"
[[ -f "$R8" ]] || curl -fsSL --retry 3 -o "$R8" \
    "https://dl.google.com/android/maven2/com/android/tools/r8/$R8_VERSION/r8-$R8_VERSION.jar"

# The plain-Java tests.
: > "$OUT/tests.txt"
for d in "$DEPS"/art-test/[0-9]*; do
    [[ -d "$d/src" && -f "$d/expected-stdout.txt" ]] || continue
    [[ -d "$d/smali" || -d "$d/jasmin" || -d "$d/src-art" || -d "$d/src-ex" || -d "$d/src2" ||
        -d "$d/src-multidex" || -d "$d/jni" || -f "$d/run.py" || -f "$d/build.py" ||
        -f "$d/generate-sources" ]] && continue
    compgen -G "$d/*.cc" > /dev/null && continue
    grep -rq 'loadLibrary(args\[0\])' "$d/src" && continue   # the test's own native library
    basename "$d" >> "$OUT/tests.txt"
done

L="$STAGE/lib"
export ARTRUN_RT="$L/aosp-app.jar:$L/aosp-views.jar:$L/aosp-resources.jar:$L/aosp-graphics.jar:$L/android-framework.jar:$L/macapk-loader.jar"
export ARTRUN_L="$L" ARTRUN_R8="$R8" ARTRUN_TESTS="$DEPS/art-test" ARTRUN_WORK="$OUT/work"
rm -rf "$OUT/work"

one() {
    local t=$1 src=$ARTRUN_TESTS/$1 w=$ARTRUN_WORK/$1
    mkdir -p "$w/classes" "$w/dex"
    find "$src/src" -name '*.java' > "$w/src.txt"
    javac -nowarn -g -source 8 -target 8 -Xlint:-options -proc:none -cp "$ARTRUN_L/android-framework.jar" \
        -d "$w/classes" @"$w/src.txt" > "$w/javac.log" 2>&1 || { printf '%s\tjavac\n' "$t"; return; }
    find "$w/classes" -name '*.class' > "$w/classes.txt"
    java -cp "$ARTRUN_R8" com.android.tools.r8.D8 --min-api 26 --output "$w/dex" @"$w/classes.txt" \
        > "$w/d8.log" 2>&1 || { printf '%s\td8\n' "$t"; return; }
    java -cp "$ARTRUN_L/macapk-loader.jar" com.macapk.dex.Main "$w/dex/classes.dex" "$w/out.jar" \
        > "$w/convert.log" 2>&1 || { printf '%s\tconvert\n' "$t"; return; }
    local rc=0
    (cd "$w" && MACAPK_LOG_LEVEL=7 timeout 60 java -Xss16m -cp "$w/out.jar:$ARTRUN_RT" Main \
        > "$w/stdout.txt" 2> "$w/stderr.txt") || rc=$?
    if [[ $rc == 124 ]]; then printf '%s\ttimeout\n' "$t"
    elif diff -q "$w/stdout.txt" "$src/expected-stdout.txt" > /dev/null; then printf '%s\tpass\n' "$t"
    else printf '%s\tdiffers\n' "$t"; fi
}
export -f one

xargs -P "$JOBS" -I{} bash -c 'one {}' < "$OUT/tests.txt" | sort > "$OUT/results.tsv"

total=$(wc -l < "$OUT/results.tsv")
(( total )) || { echo "no test ran" >&2; exit 1; }
awk -F'\t' '$2 == "pass" { print $1 }' "$OUT/results.tsv" | sort > "$OUT/pass-now.txt"
passed=$(wc -l < "$OUT/pass-now.txt")
comm -23 <(sort "$HERE/pass.txt") "$OUT/pass-now.txt" > "$OUT/lost.txt"
comm -13 <(sort "$HERE/pass.txt") "$OUT/pass-now.txt" > "$OUT/gained.txt"
{
    echo "### ART run-tests through the DEX converter"
    echo
    echo "$passed of $total pass ($(awk -v p="$passed" -v t="$total" 'BEGIN { printf "%.1f", 100 * p / t }')%):" \
        "$(cut -f2 "$OUT/results.tsv" | sort | uniq -c | sort -rn | awk '{ printf "%s %s, ", $1, $2 }' | sed 's/, $//')"
    echo
    echo "No longer passing ($(wc -l < "$OUT/lost.txt")): $(paste -sd' ' "$OUT/lost.txt")"
    echo
    echo "Newly passing ($(wc -l < "$OUT/gained.txt")): $(paste -sd' ' "$OUT/gained.txt")"
} | tee "$OUT/summary.md"
