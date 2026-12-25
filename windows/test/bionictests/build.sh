#!/usr/bin/env bash
# build.sh -- Bionic's own tests (AOSP 14's bionic/tests, GoogleTest) as one Android x86_64 program,
# built with the NDK outside AOSP's build: what run.py runs through the shim.
#
#   windows/test/bionictests/build.sh <work dir>      (needs ANDROID_NDK_HOME; fetches the sources)
#
# Every test file that compiles against the NDK's headers and links against its libc.so is in: the
# ones that need AOSP's helper libraries (the dlfcn, dlext and ELF TLS tests' .so files), the
# platform's private allocator or a library the NDK lacks are left out, and listed. main.cpp is
# GoogleTest's plain main (AOSP's isolates each test in a forked child; run.py gives each suite a
# process instead). <work>/bionic-tests is the program.

set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
WORK="${1:?usage: build.sh <work dir>}"
TAG=android-14.0.0_r1
NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_LATEST_HOME:?no Android NDK (ANDROID_NDK_HOME)}}"
CXX="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/clang++"
GTEST="$NDK/sources/third_party/googletest"
mkdir -p "$WORK/obj" "$WORK/log" "$WORK/extra/private"
WORK="$(cd "$WORK" && pwd)"

for project in bionic system/libbase; do
    dir="$WORK/$(basename "$project")"
    [ -d "$dir" ] || git clone -q --depth 1 -b "$TAG" "https://android.googlesource.com/platform/$project" "$dir"
done
[ -s "$WORK/extra/private/android_filesystem_config.h" ] || curl -fsSL \
    "https://android.googlesource.com/platform/system/core/+/refs/tags/$TAG/libcutils/include/private/android_filesystem_config.h?format=TEXT" \
    | base64 -d > "$WORK/extra/private/android_filesystem_config.h"
# Android's users and groups as AOSP's build generates them for grp_pwd_test, from the shim's table of the same.
python3 - "$HERE/../../src/bionic/android_ids.inc" "$WORK/extra/generated_android_ids.h" <<'PY'
import re, sys
rows = re.findall(r'\{\s*"([^"]+)"\s*,\s*(\d+)\s*\}', open(sys.argv[1]).read())
with open(sys.argv[2], "w") as f:
    f.write("struct android_id_info { const char name[32]; unsigned aid; };\n")
    f.write("static const struct android_id_info android_ids[] = {\n")
    f.writelines('  {"%s", %s},\n' % r for r in rows)
    f.write("};\n#define android_id_count (sizeof(android_ids) / sizeof(android_ids[0]))\n")
PY

# -fno-builtin as AOSP builds them: the compiler would otherwise answer a call itself (an allocation
# compared with null is "not null" without the call).
compile() {  # compile <source> [-std=...]
    local src="$1" name
    name="$(basename "$src" | sed 's/\.[a-z]*$//')"
    "$CXX" --target=x86_64-linux-android34 "${2:--std=gnu++20}" -O1 -fPIE -fno-builtin -D_GNU_SOURCE -D_FORTIFY_SOURCE=2 -w \
        -I"$GTEST/include" -I"$GTEST" -I"$WORK/bionic/tests" -I"$WORK/bionic/libc" -I"$WORK/bionic/libc/platform" \
        -I"$WORK/bionic/libc/kernel" -I"$WORK/libbase/include" -I"$WORK/extra" \
        -c "$src" -o "$WORK/obj/$name.o" > "$WORK/log/$name.log" 2>&1 || { rm -f "$WORK/obj/$name.o"; echo "$name"; }
}
export -f compile
export CXX GTEST WORK
T="$WORK/bionic/tests"
{
    ls "$T"/*_test.cpp
    printf '%s\n' "$T/utils.cpp" "$T/gtest_globals.cpp" "$T/buffer_tests.cpp" "$T/string_posix_strerror_r_wrapper.cpp" \
        "$T/stack_protector_test_helper.cpp" "$HERE/main.cpp" "$HERE/platform_only.cpp" "$GTEST/src/gtest-all.cc"
    for f in file strings stringprintf test_utils threads posix_strerror_r logging properties parsebool cmsg; do
        echo "$WORK/libbase/$f.cpp"
    done
} | grep -v '/wctype_test.cpp$' | xargs -P "$(nproc)" -I{} bash -c 'compile {}' > "$WORK/not-compiled.txt"
compile "$T/wctype_test.cpp" -std=gnu++17 >> "$WORK/not-compiled.txt"  # an operator<< C++20 deletes

# Linked against the NDK's libc.so: an object that needs a symbol it has none of leaves, until the rest links.
: > "$WORK/not-linked.txt"
for _ in 1 2 3 4 5 6 7 8; do
    if "$CXX" --target=x86_64-linux-android34 -pie -static-libstdc++ -Wl,--export-dynamic \
        -o "$WORK/bionic-tests" "$WORK"/obj/*.o -llog 2> "$WORK/log/link.log"; then
        break
    fi
    grep -A2 'undefined symbol' "$WORK/log/link.log" | grep -o 'obj/[A-Za-z0-9_]*\.o' | sort -u > "$WORK/log/drop.txt"
    [ -s "$WORK/log/drop.txt" ] || { cat "$WORK/log/link.log"; exit 1; }
    while read -r o; do
        rm -f "$WORK/$o"
        basename "$o" .o >> "$WORK/not-linked.txt"
    done < "$WORK/log/drop.txt"
done
[ -x "$WORK/bionic-tests" ] || { cat "$WORK/log/link.log"; exit 1; }
# What symbols.py reads: the names each library gives an app.
mkdir -p "$WORK/maps"
cp "$WORK"/bionic/{libc/libc,libm/libm,libdl/libdl}.map.txt "$WORK/maps/"
echo "[bionictests] $WORK/bionic-tests: $(ls "$WORK"/obj/*_test.o | wc -l) test files"
echo "[bionictests] not compiled: $(sort "$WORK/not-compiled.txt" | tr '\n' ' ')"
echo "[bionictests] not linked: $(sort -u "$WORK/not-linked.txt" | tr '\n' ' ')"
