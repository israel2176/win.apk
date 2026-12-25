#!/usr/bin/env bash
# Builds the NDK libraries' test: native code on libbinder_ndk, libjnigraphics and libneuralnetworks, and Java on the
# other side of its binders and parcels, each check an NDKLIBS line. The SDK's tools, and the system's clang and lld for
# the library (no NDK: the system libraries it names are stand-ins with the same names, and none of their functions).
#
#   windows/test/ndklibs/build.sh <out dir>    # <out>/ndklibs.apk
#
# Needs an Android SDK with build-tools and a platform (ANDROID_HOME or ANDROID_SDK_ROOT), a JDK.
set -euo pipefail

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
OUT="${1:?usage: build.sh <out dir>}"
mkdir -p "$OUT"
OUT="$(cd -- "$OUT" && pwd)"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
if command -v cygpath > /dev/null 2>&1 && [[ -n "$SDK" ]]; then SDK="$(cygpath -u "$SDK")"; fi
[[ -n "$SDK" && -d "$SDK/build-tools" ]] || { echo "[ndklibs] no Android SDK (ANDROID_HOME)" >&2; exit 1; }
BT="$(ls -d "$SDK"/build-tools/*/ | sort -V | tail -1)"
PLATFORM="$(ls -d "$SDK"/platforms/android-*/ | sort -V | tail -1)"
ANDROID_JAR="$PLATFORM/android.jar"
JBIN=""
if [[ -n "${JAVA_HOME:-}" ]]; then
    JBIN="$JAVA_HOME/bin/"
    if command -v cygpath > /dev/null 2>&1; then JBIN="$(cygpath -u "$JAVA_HOME")/bin/"; fi
fi
# On Windows (MSYS2) the SDK's tools are .exe / .bat, and Java wants Windows paths.
native() { if command -v cygpath > /dev/null 2>&1; then cygpath -w "$1"; else printf '%s\n' "$1"; fi; }
AAPT2="$BT/aapt2"
[[ -f "$AAPT2" ]] || AAPT2="$BT/aapt2.exe"

W="$OUT/.ndklibs"
rm -rf "$W"
mkdir -p "$W/classes" "$W/dex"
"$AAPT2" link -o "$(native "$W/base.apk")" -I "$(native "$ANDROID_JAR")" \
    --manifest "$(native "$HERE/AndroidManifest.xml")"
sources=()
for f in "$HERE"/src/dev/winapk/ndklibs/*.java; do sources+=("$(native "$f")"); done
"${JBIN}javac" -source 8 -target 8 -Xlint:-options -encoding UTF-8 -bootclasspath "$(native "$ANDROID_JAR")" \
    -d "$(native "$W/classes")" "${sources[@]}"
# d8 and apksigner as jars: their .bat and shell wrappers differ between the SDK's hosts.
classes=()
while IFS= read -r f; do classes+=("$(native "$f")"); done < <(find "$W/classes" -name '*.class')
"${JBIN}java" -cp "$(native "$BT/lib/d8.jar")" com.android.tools.r8.D8 --release --min-api 21 \
    --lib "$(native "$ANDROID_JAR")" --output "$(native "$W/dex")" "${classes[@]}"
cp "$W/base.apk" "$W/unsigned.apk"
"${JBIN}jar" uf "$(native "$W/unsigned.apk")" -C "$(native "$W/dex")" classes.dex
# The library, as an NDK build links it: against the system libraries by name.
mkdir -p "$W/stubs" "$W/apk/lib/x86_64"
CC="${CC_ANDROID:-clang}"
COMMON=(--target=x86_64-linux-android29 -fPIC -O2 -ffreestanding -nostdlib -shared -fuse-ld=lld -fvisibility=hidden)
libs=()
for lib in c log binder_ndk jnigraphics neuralnetworks; do
    "$CC" "${COMMON[@]}" -Wl,-soname,lib$lib.so -o "$W/stubs/lib$lib.so" -x c /dev/null
    libs+=("-l$lib")
done
"$CC" "${COMMON[@]}" -Wall -Wl,-soname,libndklibs.so -o "$W/apk/lib/x86_64/libndklibs.so" \
    "$HERE/jni/ndklibs.c" -L"$W/stubs" -Wl,--no-as-needed "${libs[@]}"
"${JBIN}jar" uf "$(native "$W/unsigned.apk")" -C "$(native "$W/apk")" lib/x86_64/libndklibs.so
"${JBIN}keytool" -genkeypair -keystore "$(native "$W/key.jks")" -storepass ndklibs -keypass ndklibs \
    -alias bench -keyalg RSA -keysize 2048 -validity 3650 -dname "CN=Win.apk NDK libraries test" > /dev/null 2>&1
"${JBIN}java" -jar "$(native "$BT/lib/apksigner.jar")" sign --ks "$(native "$W/key.jks")" \
    --ks-pass pass:ndklibs --out "$(native "$OUT/ndklibs.apk")" "$(native "$W/unsigned.apk")"
echo "[ndklibs] $OUT/ndklibs.apk"
