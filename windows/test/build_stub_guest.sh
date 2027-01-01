#!/usr/bin/env bash
# build_stub_guest.sh -- builds the libraries of winapk-stubbed-imports-test with plain clang + lld,
# as build_guest.sh builds the others.
#
#   windows/test/build_stub_guest.sh [out_dir]      (default: windows/build/guest/stubbed)

set -euo pipefail

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
OUT="${1:-$HERE/../build/guest/stubbed}"
CC="${CC_ANDROID:-clang}"
STUBS="$OUT/stubs"
mkdir -p "$OUT" "$STUBS"

COMMON=(
    --target=x86_64-linux-android24
    -fPIC -O2 -ffreestanding
    -nostdlib -shared -fuse-ld=lld
    -fvisibility=hidden
    -Wl,-z,relro -Wl,-z,now
)

# The system libraries the guest is linked against, link inputs only. libmediandk.so versions its
# symbols as the NDK's does, which is what puts the library's name beside the import (DT_VERNEED).
"$CC" "${COMMON[@]}" -Wl,-soname,libc.so -o "$STUBS/libc.so" -x c /dev/null
printf '%s\n' 'LIBMEDIANDK { global: winapk_stub_versioned; winapk_stub_variable; local: *; };' > "$STUBS/mediandk.map"
printf '%s\n' '__attribute__((visibility("default"))) int winapk_stub_versioned(void) { return 0; }' \
    '__attribute__((visibility("default"))) int winapk_stub_variable = 0;' > "$STUBS/mediandk_stub.c"
"$CC" "${COMMON[@]}" -Wl,-soname,libmediandk.so -Wl,--version-script="$STUBS/mediandk.map" \
    -o "$STUBS/libmediandk.so" "$STUBS/mediandk_stub.c"

"$CC" "${COMMON[@]}" -Wl,-soname,libwinapk_stub_guest.so -Wl,--no-as-needed \
    -o "$OUT/libwinapk_stub_guest.so" "$HERE/guest/stub_guest.c" -L"$STUBS" -lmediandk -lc
# A library with nothing missing: its load is not reported.
printf '%s\n' '__attribute__((visibility("default"))) int stub_guest_none(const char* s) { return s ? 1 : 0; }' \
    > "$STUBS/none.c"
"$CC" "${COMMON[@]}" -Wl,-soname,libwinapk_stub_none.so -Wl,--no-as-needed \
    -o "$OUT/libwinapk_stub_none.so" "$STUBS/none.c" -L"$STUBS" -lc

echo "built: $OUT/libwinapk_stub_guest.so libwinapk_stub_none.so"
