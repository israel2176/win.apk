#!/usr/bin/env bash
# Makes windows/third_party/tzdata/tzdata, Android's one file of all time zones, from IANA's release of a version:
#   windows/scripts/update_tzdata.sh 2026f
# Needs curl, zic (glibc's or tzcode's) and python3. The zones as Android builds them (system/timezone): the main
# files and "backward", with 64-bit and 32-bit data written out ("fat"), which every reader understands.
set -euo pipefail
VERSION="${1:?usage: update_tzdata.sh <version, e.g. 2026f>}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
curl -fsSL --retry 3 -o "$WORK/tzdata.tar.gz" "https://data.iana.org/time-zones/releases/tzdata$VERSION.tar.gz"
mkdir "$WORK/src"
tar -xzf "$WORK/tzdata.tar.gz" -C "$WORK/src"
[[ "$(cat "$WORK/src/version")" == "$VERSION" ]]
(cd "$WORK/src" && zic -b fat -d "$WORK/zones" \
    africa antarctica asia australasia europe northamerica southamerica etcetera backward)
python3 - "$WORK/zones" "$VERSION" "$HERE/../third_party/tzdata/tzdata" <<'PY'
import os, struct, sys
zones, version, out = sys.argv[1:]
files = {}
for folder, _, names in os.walk(zones):
    for name in names:
        path = os.path.join(folder, name)
        files[os.path.relpath(path, zones).replace(os.sep, "/")] = open(path, "rb").read()
# A zone's links share its data.
index, data, at = b"", b"", {}
for name in sorted(files):
    body = files[name]
    if body not in at:
        at[body] = len(data)
        data += body
    index += struct.pack(">40sIII", name.encode(), at[body], len(body), 0)
head = ("tzdata" + version).encode().ljust(12, b"\0")
assert len(head) == 12 and head[11] == 0
header = head + struct.pack(">III", 24, 24 + len(index), 24 + len(index) + len(data))
with open(out, "wb") as f:
    f.write(header + index + data)
print(f"{out}: tzdata {version}, {len(files)} zones, {len(header + index + data)} bytes")
PY
