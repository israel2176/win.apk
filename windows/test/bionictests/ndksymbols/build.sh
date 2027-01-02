#!/usr/bin/env bash
# build.sh -- the NDK symbols probe: what symbols.py --ndk asks winapk-runtime with.
#
#   windows/test/bionictests/ndksymbols/build.sh <out dir>    # needs ANDROID_HOME, ANDROID_NDK_HOME, a JDK
#
# <out>/ndk/<lib>.txt: the names each of the NDK's x86_64 stub libraries defines at API 34, which is
# what an app can link against (libc, libm and libdl apart: symbols.py counts those from Bionic's map
# files). <out>/ndksymbols.apk: an app whose native library carries those names and asks for each
# with dlopen and dlsym (jni/probe.c), built with the SDK's tools and the NDK.
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
OUT="${1:?usage: build.sh <out dir>}"
API=34
NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_LATEST_HOME:?no Android NDK (ANDROID_NDK_HOME)}}"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:?no Android SDK (ANDROID_HOME)}}"
BT="$(ls -d "$SDK"/build-tools/*/ | sort -V | tail -1)"
ANDROID_JAR="$(ls -d "$SDK"/platforms/android-*/ | sort -V | tail -1)android.jar"
JBIN="${JAVA_HOME:+$JAVA_HOME/bin/}"
LLVM="$NDK/toolchains/llvm/prebuilt/linux-x86_64"
mkdir -p "$OUT"
OUT="$(cd -- "$OUT" && pwd)"
W="$OUT/work"
rm -rf "$W" "$OUT/ndk"
mkdir -p "$W/classes" "$W/dex" "$W/apk/lib/x86_64"

python3 "$HERE/../symbols.py" --ndk-lists "$LLVM/sysroot/usr/lib/x86_64-linux-android/$API" "$OUT/ndk"
for list in "$OUT"/ndk/*.txt; do
    printf '"%s.so",\n' "$(basename "$list" .txt)"
    sed 's/.*/"&",/' "$list"
    echo '0,'
done > "$W/names.inc"
"$LLVM/bin/clang" --target=x86_64-linux-android$API -O1 -fPIC -Wall -shared -I"$W" -Wl,-soname,libndksymbols.so \
    -o "$W/apk/lib/x86_64/libndksymbols.so" "$HERE/jni/probe.c" -ldl

"${JBIN}javac" -source 8 -target 8 -nowarn -Xlint:-options -encoding UTF-8 -bootclasspath "$ANDROID_JAR" \
    -d "$W/classes" "$HERE"/src/dev/winapk/ndksymbols/*.java
"${JBIN}java" -cp "$BT/lib/d8.jar" com.android.tools.r8.D8 --release --min-api 26 --lib "$ANDROID_JAR" \
    --output "$W/dex" $(find "$W/classes" -name '*.class')
"$BT/aapt2" link -o "$W/unsigned.apk" -I "$ANDROID_JAR" --manifest "$HERE/AndroidManifest.xml"
"${JBIN}jar" uf "$W/unsigned.apk" -C "$W/dex" classes.dex -C "$W/apk" lib
"${JBIN}keytool" -genkeypair -keystore "$W/key.jks" -storepass ndksymbols -keypass ndksymbols -alias ndksymbols \
    -keyalg RSA -keysize 2048 -validity 3650 -dname "CN=Win.apk NDK symbols probe" > /dev/null 2>&1
"${JBIN}java" -jar "$BT/lib/apksigner.jar" sign --ks "$W/key.jks" --ks-pass pass:ndksymbols \
    --out "$OUT/ndksymbols.apk" "$W/unsigned.apk"
echo "[ndksymbols] $OUT/ndksymbols.apk: $(cat "$OUT"/ndk/*.txt | wc -l) names of $(ls "$OUT"/ndk | wc -l) libraries"
