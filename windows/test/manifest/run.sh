#!/usr/bin/env bash
# run.sh -- Win.apk's manifest reader against AOSP 14's parser, on a plain JVM
# (docs/research/core-compat.md, section 6; issue #393):
#
#   windows/test/manifest/run.sh <stage> <deps> <dir of .apk files> [out]
#
# <stage> has the framework's jars and bin/aosp/ (stage_runtime.sh; CI: the runtime-stage
# artifact); AOSP's parser is lib/aosp-app.jar's (aosp_app_take.sh, PARSER_TAKE). <deps> is the
# folder windows/test/aospgfx/fetch.sh fills: android-all 14 is only what the test compiles against
# (a signature names PermissionManager, which the stage has no class of). Linux; prints ManifestCompare's lines
# and writes <out>/manifest-compare.txt and <out>/summary.md (default <stage>/.build/manifest-test).
# Informational: it fails only when no app could be read.
set -euo pipefail

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
STAGE="$(cd -- "${1:?usage: run.sh <stage> <deps> <apk dir> [out]}" && pwd)"
DEPS="$(cd -- "${2:?usage: run.sh <stage> <deps> <apk dir> [out]}" && pwd)"
APKS="$(cd -- "${3:?usage: run.sh <stage> <deps> <apk dir> [out]}" && pwd)"
OUT="${4:-$STAGE/.build/manifest-test}"
mkdir -p "$OUT"
OUT="$(cd -- "$OUT" && pwd)"
JAVA_HOME="${JAVA_HOME:-$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")}"
CXX="${CXX:-$(command -v clang++ || command -v c++)}"
ALL="$DEPS/android-all-14.jar"
[[ -f "$ALL" ]] || { echo "no $ALL: windows/test/aospgfx/fetch.sh $DEPS jar" >&2; exit 1; }

# The host's log native for a plain JVM, as windows/test/aospapp has it.
"$CXX" -std=c++17 -O1 -shared -fPIC -I"$JAVA_HOME/include" -I"$JAVA_HOME/include/linux" \
    "$HERE/../aospapp/plainjvm_host.cpp" "$HERE/../../host/aosp_gfx_redirect.cpp" -o "$OUT/libplainjvm_host.so"

L="$STAGE/lib"
CP="$L/aosp-app.jar:$L/aosp-views.jar:$L/aosp-resources.jar:$L/aosp-graphics.jar:$L/android-framework.jar:$L/macapk-loader.jar"
rm -rf "$OUT/classes"
"$JAVA_HOME/bin/javac" -nowarn -cp "$CP:$ALL" -d "$OUT/classes" "$HERE/ManifestCompare.java"

shopt -s nullglob
files=("$APKS"/*.apk)
(( ${#files[@]} )) || { echo "no .apk in $APKS" >&2; exit 1; }
status=0
"$JAVA_HOME/bin/java" -Djava.awt.headless=true -Dwinapk.aosp.gfx=1 -Dwinapk.aosp.res=1 -Dwinapk.aosp.views=1 \
    -Dwinapk.aosp.res.framework="$STAGE/bin/aosp/framework-res-34.apk" \
    -Dwinapk.test.host="$OUT/libplainjvm_host.so" \
    -cp "$CP:$OUT/classes" ManifestCompare "${files[@]}" > "$OUT/manifest-compare.txt" 2>&1 || status=$?

grep -a -E '^(AOSP-ERROR|AOSP-THROW|OWN-THROW|APPINFO-THROW|COMPONENT-THROW|REGISTRY|SUMMARY)' "$OUT/manifest-compare.txt" || true
{
    echo "### Manifest reader against AOSP's parser"
    echo
    grep -a '^SUMMARY	' "$OUT/manifest-compare.txt" | sed 's/^SUMMARY	//; s/	/, /g' || true
    echo
    echo "| Field | Differences |"
    echo "|---|---:|"
    grep -a '^SUMMARY-FIELD	' "$OUT/manifest-compare.txt" | awk -F'\t' '{print "| `" $2 "` | " $3 " |"}' || true
    echo
    grep -a '^SUMMARY-APPINFO	' "$OUT/manifest-compare.txt" | sed 's/^SUMMARY-APPINFO	/Application records: /; s/	/, /g' || true
    echo
    grep -a '^SUMMARY-COMPONENTS	' "$OUT/manifest-compare.txt" | sed 's/^SUMMARY-COMPONENTS	/Activity, receiver, service and provider records: /; s/	/, /g' || true
    echo
    grep -a -E '^(AOSP-ERROR|AOSP-THROW|OWN-THROW|APPINFO-THROW|COMPONENT-THROW)	' "$OUT/manifest-compare.txt" | cut -c1-300 | sed 's/^/- /' || true
    grep -a -E '^REGISTRY	(DIFFERS|THROW)' "$OUT/manifest-compare.txt" | cut -c1-300 | sed 's/^/- /' || true
} > "$OUT/summary.md"
exit "$status"
