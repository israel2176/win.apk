#!/usr/bin/env bash
# build.sh -- CtsJniTestCases (AOSP 14's cts/tests/tests/jni: Google's tests of JNI and of an app's
# library loading) as one app, <out>/jnicts.apk, built with the SDK's tools and the NDK outside AOSP's build:
#
#   windows/test/jnicts/build.sh <out dir>    # needs ANDROID_HOME, ANDROID_NDK_HOME, a JDK; fetches the sources
#
# The module's sources as they are. In place of its instrumentation an activity runs its JUnit 3
# classes (src/), and the two calls it makes of androidx.test and CTS's utilities are answered there.
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
OUT="${1:?usage: build.sh <out dir>}"
TAG=android-14.0.0_r1
NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_LATEST_HOME:?no Android NDK (ANDROID_NDK_HOME)}}"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:?no Android SDK (ANDROID_HOME)}}"
BT="$(ls -d "$SDK"/build-tools/*/ | sort -V | tail -1)"
ANDROID_JAR="$(ls -d "$SDK"/platforms/android-*/ | sort -V | tail -1)android.jar"
JBIN="${JAVA_HOME:+$JAVA_HOME/bin/}"
CXX="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/clang++"
mkdir -p "$OUT/work"
OUT="$(cd -- "$OUT" && pwd)"
W="$OUT/work"

if [[ ! -d "$W/jni/src" ]]; then
    mkdir -p "$W/jni"
    curl -fsSL "https://android.googlesource.com/platform/cts/+archive/refs/tags/$TAG/tests/tests/jni.tar.gz" | tar xz -C "$W/jni"
fi
for project in libnativehelper system/libbase; do
    dir="$W/$(basename "$project")"
    [[ -d "$dir" ]] || git -c advice.detachedHead=false clone -q --depth 1 -b "$TAG" "https://android.googlesource.com/platform/$project" "$dir"
done
JUNIT="$W/junit-4.13.2.jar"
[[ -s "$JUNIT" ]] || curl -fsSL -o "$JUNIT" https://repo1.maven.org/maven2/junit/junit/4.13.2/junit-4.13.2.jar

rm -rf "$W/obj" "$W/apk" "$W/hidden" "$W/classes" "$W/dex"
LIB="$W/apk/lib/x86_64"
mkdir -p "$W/obj" "$LIB" "$W/hidden" "$W/classes" "$W/dex"
N="$W/jni"
CFLAGS=(--target=x86_64-linux-android34 -O2 -fPIC -w -I"$N/libjnicommon" -I"$W/libnativehelper/header_only_include"
    -I"$W/libnativehelper/include_platform_header_only" -I"$W/libbase/include")
objects=()
for f in "$N"/libjnitest/android_jni_cts_*.c* "$N"/libjnitest/helper.c "$N"/libjnitest/register.c \
    "$W"/libbase/{file,strings,stringprintf,threads,posix_strerror_r,logging,properties,parsebool}.cpp; do
    o="$W/obj/$(basename "$f").o"
    if [[ "$f" == *.c ]]; then "${CXX%++}" "${CFLAGS[@]}" -c "$f" -o "$o"; else "$CXX" "${CFLAGS[@]}" -std=gnu++20 -c "$f" -o "$o"; fi
    objects+=("$o")
done
link() { "$CXX" --target=x86_64-linux-android34 -shared -static-libstdc++ -Wl,-soname,"$1" -o "$LIB/$1" "${@:2}"; }
link libjnitest.so "${objects[@]}" -llog -ldl
link libjni_test_dlclose.so -fPIC "$N/libjnitest/taxicab_number.cpp"
link libjnicommon.so "${CFLAGS[@]}" "$N/libjnicommon/common.cpp" -llog
for n in a1 a2 b; do link "libjninamespace$n.so" "${CFLAGS[@]}" "$N/libjninamespace$n/namespace$n.cpp" "$LIB/libjnicommon.so" -llog; done

# -parameters: D8 stops at JDK 21's record of an anonymous class's parameters, which has no names.
J=(-parameters -source 8 -target 8 -nowarn -Xlint:-options -encoding UTF-8 -bootclasspath "$ANDROID_JAR")
"${JBIN}javac" "${J[@]}" -d "$W/hidden" $(find "$HERE/hidden" -name '*.java')
"${JBIN}javac" "${J[@]}" -cp "$W/hidden:$JUNIT" -d "$W/classes" $(find "$HERE/src" "$N/src" -name '*.java')
"${JBIN}java" -cp "$BT/lib/d8.jar" com.android.tools.r8.D8 --min-api 26 --lib "$ANDROID_JAR" --classpath "$W/hidden" \
    --output "$W/dex" "$JUNIT" $(find "$W/classes" -name '*.class') 2> "$W/d8.log" || { cat "$W/d8.log"; exit 1; }
"$BT/aapt2" link -o "$W/unsigned.apk" -I "$ANDROID_JAR" --manifest "$HERE/AndroidManifest.xml"
"${JBIN}jar" uf "$W/unsigned.apk" -C "$W/dex" classes.dex -C "$W/apk" lib
[[ -s "$W/key.jks" ]] || "${JBIN}keytool" -genkeypair -keystore "$W/key.jks" -storepass jnicts -keypass jnicts -alias jnicts \
    -keyalg RSA -keysize 2048 -validity 3650 -dname "CN=Win.apk JNI CTS" > /dev/null 2>&1
"${JBIN}java" -jar "$BT/lib/apksigner.jar" sign --ks "$W/key.jks" --ks-pass pass:jnicts --out "$OUT/jnicts.apk" "$W/unsigned.apk"
echo "[jnicts] $OUT/jnicts.apk"
