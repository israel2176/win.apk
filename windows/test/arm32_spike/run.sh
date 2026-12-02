#!/usr/bin/env bash
# The ARM32 spike (docs/research/arm32.md): Mac.apk's ARM32 lifter on armeabi-v7a code, its LLVM IR
# compiled for x86_64 and run. Research only; nothing here is part of the runtime.
#
#   run.sh [workdir]            the test library, ARM and Thumb builds, lifted, compiled and checked
#   REAL=1 run.sh [workdir]     also lifts and compiles F-Droid apps' armeabi-v7a libraries
#
# Linux. Needs clang and lld with the ARM target, cmake, curl, unzip, python3.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=${1:-$(mktemp -d)}
mkdir -p "$work" && cd "$work"
# Mac.apk at the commit the spike measured; its lifter needs Capstone 5 (Ubuntu's 4.0 lacks its enums).
MACAPK_COMMIT=020afb75ff9d8f17b230fa3836ce8c978c9788cc
CAPSTONE_TAG=5.0.3

if [ ! -d macapk ]; then
    git init -q macapk
    git -C macapk fetch -q --depth 1 https://github.com/kksimp/Mac.apk.git "$MACAPK_COMMIT"
    git -C macapk checkout -q FETCH_HEAD
fi
if [ ! -f capstone/inst/include/capstone/capstone.h ]; then
    git clone -q --depth 1 --branch "$CAPSTONE_TAG" https://github.com/capstone-engine/capstone.git capstone/src
    cmake -S capstone/src -B capstone/build -DCMAKE_BUILD_TYPE=Release -DCAPSTONE_ARCHITECTURE_DEFAULT=OFF \
        -DCAPSTONE_ARM_SUPPORT=ON -DCAPSTONE_BUILD_TESTS=OFF -DCAPSTONE_BUILD_CSTOOL=OFF \
        -DCMAKE_INSTALL_PREFIX="$work/capstone/inst" >/dev/null
    cmake --build capstone/build -j"$(nproc)" >/dev/null
    cmake --install capstone/build >/dev/null
fi
up=$work/macapk/runtime/translator
cs=$work/capstone/inst
cslib=$(ls "$cs"/lib*/libcapstone.a | head -1)
# The lifter compiles as is but for one include macOS's libc++ brings in by itself.
cxx=(clang++ -std=c++20 -O1 -include atomic -I"$cs/include" -I"$up/include")

"${cxx[@]}" "$here/lift_driver.cpp" "$up/src/arm32_lifter.cpp" "$up/src/elf_reader.cpp" "$cslib" -o lift_driver

# The test library, linked against a stub libc.so so that its imports go through a real PLT.
arm=(clang --target=armv7a-linux-androideabi21 -march=armv7-a -mfpu=neon -mfloat-abi=softfp -O2 -fPIC -nostdlib
     -ffreestanding -fuse-ld=lld)
printf 'unsigned long strlen(const char*s){return 0;}\nunsigned __aeabi_uidiv(unsigned a,unsigned b){return 0;}\n' > stubc.c
"${arm[@]}" -shared -Wl,-soname,libc.so -o libc.so stubc.c

status=0
for mode in arm thumb; do
    "${arm[@]}" -m$mode -shared -fno-builtin-strlen -Wl,-soname,libtest.so -o libtest_$mode.so "$here/testlib.c" -L. -lc
    ./lift_driver libtest_$mode.so > lift_$mode.ll 2> lift_$mode.log
    python3 -I "$here/mkmod.py" lift_$mode.ll mod_$mode.ll
    clang -O2 -Wno-override-module -c --target=x86_64-linux-gnu mod_$mode.ll -o mod_$mode.o
    # The harness answers the calls into the PLT by address; lld puts Thumb's calls through long thunks.
    targets=($(grep -o '@__macapk_target_[0-9a-f]*' lift_$mode.ll | sort -u | sed 's/@__macapk_target_//'))
    "${cxx[@]}" -DSTRLEN_AT=__macapk_target_${targets[0]} -DUIDIV_AT=__macapk_target_${targets[1]} \
        "$here/harness.cpp" mod_$mode.o "$up/src/elf_reader.cpp" "$cslib" -o run_$mode
    echo "== $mode"
    ./run_$mode libtest_$mode.so || status=1
done

if [ "${REAL:-0}" = 1 ]; then
    mkdir -p apks libs
    for apk in name.boyle.chris.sgtpuzzles_149 org.petero.droidfish_100; do
        [ -f apks/$apk.apk ] || curl -sSf -o apks/$apk.apk "https://f-droid.org/repo/$apk.apk" \
            || curl -sSf -o apks/$apk.apk "https://f-droid.org/archive/$apk.apk"
        unzip -o -q -j apks/$apk.apk 'lib/armeabi-v7a/*' -d libs
    done
    for so in libnativeutil.so libgtb.so libpuzzles.so librtb.so; do
        ./lift_driver libs/$so > real_$so.ll 2> real_$so.log
        ./lift_driver libs/$so strict > /dev/null 2> strict_$so.log || true
        python3 -I "$here/mkmod.py" real_$so.ll rmod_$so.ll
        start=$(date +%s.%N)
        clang -O2 -mllvm -fast-isel -Wno-override-module -c --target=x86_64-linux-gnu rmod_$so.ll -o rmod_$so.o
        end=$(date +%s.%N)
        echo "$so: $(grep -c ' ok' real_$so.log || true) functions lifted, $(grep -c FAIL strict_$so.log || true)" \
             "fail in strict mode, compiled in $(echo "$end - $start" | bc) s"
    done
fi
exit $status
