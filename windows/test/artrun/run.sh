#!/usr/bin/env bash
# run.sh -- ART's own run-tests through Win.apk's DEX converter, on HotSpot
# (docs/research/core-compat.md, section 7):
#
#   windows/test/artrun/run.sh <stage> <deps> [out]
#
# Android's runtime tests (platform/art, test/, android-14.0.0_r1) are small programs with the
# output ART gives. Each one that is Java or smali alone (a src/ or smali/ folder and
# expected-stdout.txt; no native library, second dex or build script of its own, and no library name
# asked of its arguments) goes the way an app's code does: javac, d8 to DEX (its smali/ assembled and
# merged by d8, as ART's build does), com.macapk.dex.Main to JVM classes,
# then java over the stage's framework with the runtime's JVM options, and its standard output is
# compared with ART's.
#
# <stage> has the framework's jars (stage_runtime.sh; CI: the runtime-stage artifact). <deps> gets
# ART's test folder, R8 (d8) and the smali assembler once. Linux. Writes <out>/results.tsv (test, then pass, differs,
# timeout, javac, smali, d8 or convert) and <out>/summary.md, and says which tests of pass.txt (beside this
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
# Google's smali and what it runs on.
MAVEN=https://maven-central.storage-download.googleapis.com/maven2 GOOGLE=https://dl.google.com/android/maven2/com/android/tools/smali
SMALI_VERSION=3.0.10
SMALI=""
mkdir -p "$DEPS/smali"
for url in "$GOOGLE/smali/$SMALI_VERSION/smali-$SMALI_VERSION.jar" \
    "$GOOGLE/smali-dexlib2/$SMALI_VERSION/smali-dexlib2-$SMALI_VERSION.jar" \
    "$GOOGLE/smali-util/$SMALI_VERSION/smali-util-$SMALI_VERSION.jar" \
    "$MAVEN/org/antlr/antlr-runtime/3.5.2/antlr-runtime-3.5.2.jar" \
    "$MAVEN/com/beust/jcommander/1.82/jcommander-1.82.jar" \
    "$MAVEN/com/google/guava/guava/33.3.1-jre/guava-33.3.1-jre.jar" \
    "$MAVEN/com/google/guava/failureaccess/1.0.2/failureaccess-1.0.2.jar"; do
    jar="$DEPS/smali/${url##*/}"
    [[ -f "$jar" ]] || curl -fsSL --retry 3 -o "$jar" "$url"
    SMALI+="${SMALI:+:}$jar"
done

# The host natives the framework's classes reach, and the agent that loads them before Main.
JAVA_HOME="${JAVA_HOME:-$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")}"
"${CC:-cc}" -O1 -shared -fPIC -I"$JAVA_HOME/include" -I"$JAVA_HOME/include/linux" \
    "$HERE/artrun_host.c" -o "$OUT/libartrun_host.so"
rm -rf "$OUT/agent"
mkdir -p "$OUT/agent"
javac -nowarn -d "$OUT/agent" "$HERE/ArtRun.java"
printf 'Premain-Class: ArtRun\n' > "$OUT/agent/manifest.txt"
jar --create --file "$OUT/artrun-agent.jar" --manifest "$OUT/agent/manifest.txt" -C "$OUT/agent" ArtRun.class
export ARTRUN_HOST="$OUT/libartrun_host.so" ARTRUN_AGENT="$OUT/artrun-agent.jar"

# The Java and smali tests.
: > "$OUT/tests.txt"
for d in "$DEPS"/art-test/[0-9]*; do
    [[ ( -d "$d/src" || -d "$d/smali" ) && -f "$d/expected-stdout.txt" ]] || continue
    [[ -d "$d/smali-multidex" || -d "$d/jasmin" || -d "$d/src-art" || -d "$d/src-ex" || -d "$d/src2" ||
        -d "$d/src-multidex" || -d "$d/jni" || -f "$d/run.py" || -f "$d/build.py" ||
        -f "$d/generate-sources" ]] && continue
    compgen -G "$d/*.cc" > /dev/null && continue
    grep -rqs 'loadLibrary(args\[0\])' "$d/src" && continue   # the test's own native library
    basename "$d" >> "$OUT/tests.txt"
done

L="$STAGE/lib"
export ARTRUN_RT="$L/aosp-app.jar:$L/aosp-views.jar:$L/aosp-resources.jar:$L/aosp-graphics.jar:$L/android-framework.jar:$L/macapk-loader.jar"
export ARTRUN_L="$L" ARTRUN_R8="$R8" ARTRUN_SMALI="$SMALI" ARTRUN_TESTS="$DEPS/art-test" ARTRUN_WORK="$OUT/work"
rm -rf "$OUT/work"

one() {
    local t=$1 src=$ARTRUN_TESTS/$1 w=$ARTRUN_WORK/$1
    mkdir -p "$w/classes" "$w/dex"
    if [[ -d "$src/src" ]]; then
        find "$src/src" -name '*.java' > "$w/src.txt"
        javac -nowarn -g -source 8 -target 8 -Xlint:-options -proc:none -cp "$ARTRUN_L/android-framework.jar" \
            -d "$w/classes" @"$w/src.txt" > "$w/javac.log" 2>&1 || { printf '%s\tjavac\n' "$t"; return; }
    fi
    find "$w/classes" -name '*.class' > "$w/classes.txt"
    if [[ -d "$src/smali" ]]; then
        java -cp "$ARTRUN_SMALI" com.android.tools.smali.smali.Main assemble --output "$w/smali.dex" \
            "$src/smali" > "$w/smali.log" 2>&1 || { printf '%s\tsmali\n' "$t"; return; }
        echo "$w/smali.dex" >> "$w/classes.txt"
    fi
    java -cp "$ARTRUN_R8" com.android.tools.r8.D8 --min-api 26 --output "$w/dex" @"$w/classes.txt" \
        > "$w/d8.log" 2>&1 || { printf '%s\td8\n' "$t"; return; }
    java -cp "$ARTRUN_L/macapk-loader.jar" com.macapk.dex.Main "$w/dex/classes.dex" "$w/out.jar" \
        > "$w/convert.log" 2>&1 || { printf '%s\tconvert\n' "$t"; return; }
    local rc=0
    # One argument, as ART's own runner gives every test (the name of its native library).
    # The runtime's own JVM options that change what code does (host/runtime_main.cpp): no bytecode
    # verification, the serial collector, 16 MB stacks, a 1 GB heap. System.out is UTF-8, as Android's is and
    # ART's expected output: with the machine's own encoding a test that prints a yen sign (092-locale)
    # passed only where the locale is a UTF-8 one.
    (cd "$w" && timeout 60 java -Xss16m -Xmx1g -XX:+UseSerialGC -XX:+UnlockDiagnosticVMOptions \
        -XX:-BytecodeVerificationRemote -XX:-BytecodeVerificationLocal -Dartrun.host="$ARTRUN_HOST" \
        -Dstdout.encoding=UTF-8 -Dstderr.encoding=UTF-8 \
        -javaagent:"$ARTRUN_AGENT" -cp "$w/out.jar:$ARTRUN_RT" Main arttest \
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
