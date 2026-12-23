#!/usr/bin/env bash
# build.sh -- dEQP (AOSP 14's external/deqp: the GLES2 and EGL tests of Android's CTS) as an app,
# <out>/deqp.apk, and Android's must-pass lists beside it, built with the SDK's tools and the NDK:
#
#   windows/test/deqp/build.sh <out dir>    # needs ANDROID_HOME, ANDROID_NDK_HOME, a JDK, cmake, ninja
#
# dEQP's own sources and test activity. Left out of the build: Vulkan, OpenGL CTS, GLES3 and up.
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
OUT="${1:?usage: build.sh <out dir>}"
BRANCH=android14-tests-release
AOSP=https://android.googlesource.com/platform/external
export ANDROID_NDK_PATH="${ANDROID_NDK_HOME:-${ANDROID_NDK_LATEST_HOME:?no Android NDK (ANDROID_NDK_HOME)}}"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:?no Android SDK (ANDROID_HOME)}}"
BT="$(ls -d "$SDK"/build-tools/*/ | sort -V | tail -1)"
ANDROID_JAR="$(ls -d "$SDK"/platforms/android-*/ | sort -V | tail -1)android.jar"
JBIN="${JAVA_HOME:+$JAVA_HOME/bin/}"
mkdir -p "$OUT/work"
OUT="$(cd -- "$OUT" && pwd)"
W="$OUT/work"
SRC="$W/deqp"

fetch() {
    [[ -d "$2" ]] && return
    git clone -q --depth 1 -b "$BRANCH" "$AOSP/$1" "$2.tmp"
    rm -rf "$2.tmp/.git"
    mkdir -p "$(dirname "$2")"
    mv "$2.tmp" "$2"
}
if [[ ! -f "$SRC/.ready" ]]; then
    fetch deqp "$SRC"
    fetch deqp-deps/SPIRV-Tools "$SRC/external/spirv-tools/src"
    fetch deqp-deps/SPIRV-Headers "$SRC/external/spirv-headers/src"
    fetch deqp-deps/glslang "$SRC/external/glslang/src"
    fetch libpng "$SRC/external/libpng/src"
    [[ -f "$SRC/external/libpng/src/pnglibconf.h" ]] ||
        cp "$SRC/external/libpng/src/scripts/pnglibconf.h.prebuilt" "$SRC/external/libpng/src/pnglibconf.h"
    sed -i -E 's,^(add_subdirectory|include_directories)\(external/(amber|jsoncpp|openglcts|vulkancts/modules/vulkan|vulkancts/vkscserver|vulkancts/vkscpc)\),#&,' \
        "$SRC/CMakeLists.txt"
    sed -i -E 's/^add_subdirectory\((gles3|gles31|internal)\)/#&/' "$SRC/modules/CMakeLists.txt"
    # CMake's compiler checks read the toolchain file without this build's variables.
    sed -i '0,/^if (NOT DEFINED ANDROID_NDK_PATH)/s//set(ANDROID_NDK_PATH "$ENV{ANDROID_NDK_PATH}")\n&/' \
        "$SRC/targets/android/ndk-modern.cmake"
    touch "$SRC/.ready"
fi
cp "$SRC"/android/cts/main/{gles2,egl}-master.txt "$OUT/"

# The policy minimum: CMake 4 refuses the version SPIRV-Tools asks for.
cmake -Wno-dev -G Ninja -S "$SRC" -B "$W/build" -DCMAKE_BUILD_TYPE=Release -DDEQP_TARGET=android \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
    -DCMAKE_TOOLCHAIN_FILE=targets/android/ndk-modern.cmake -DCMAKE_C_FLAGS=-w -DCMAKE_CXX_FLAGS=-w \
    -DANDROID_ABI=x86_64 -DDE_ANDROID_API=28 > "$W/cmake.log" 2>&1 || { tail -30 "$W/cmake.log"; exit 1; }
ninja -C "$W/build" deqp deqp-gles2-data > "$W/ninja.log" 2>&1 || { tail -30 "$W/ninja.log"; exit 1; }

rm -rf "$W/apk" "$W/classes" "$W/dex"
mkdir -p "$W/apk/lib/x86_64" "$W/classes" "$W/dex"
cp "$W/build/libdeqp.so" "$W/apk/lib/x86_64/"
cp -r "$W/build/assets" "$W/apk/assets"
"${JBIN}javac" -source 8 -target 8 -nowarn -Xlint:-options -encoding UTF-8 -bootclasspath "$ANDROID_JAR" -d "$W/classes" \
    $(find "$HERE/src" -name '*.java')
"${JBIN}java" -cp "$BT/lib/d8.jar" com.android.tools.r8.D8 --min-api 28 --lib "$ANDROID_JAR" --output "$W/dex" \
    $(find "$W/classes" -name '*.class')
"$BT/aapt2" link -o "$W/unsigned.apk" -I "$ANDROID_JAR" --manifest "$HERE/AndroidManifest.xml"
"${JBIN}jar" uf "$W/unsigned.apk" -C "$W/dex" classes.dex -C "$W/apk" lib -C "$W/apk" assets
[[ -s "$W/key.jks" ]] || "${JBIN}keytool" -genkeypair -keystore "$W/key.jks" -storepass deqpdeqp -keypass deqpdeqp -alias deqp \
    -keyalg RSA -keysize 2048 -validity 3650 -dname "CN=Win.apk dEQP" > /dev/null 2>&1
"${JBIN}java" -jar "$BT/lib/apksigner.jar" sign --ks "$W/key.jks" --ks-pass pass:deqpdeqp --out "$OUT/deqp.apk" "$W/unsigned.apk"
echo "[deqp] $OUT/deqp.apk"
