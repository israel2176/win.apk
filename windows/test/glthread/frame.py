"""Checks the last frame of ForkActivity (run.sh): `python3 frame.py <frame.bmp> <rrggbb>`. The window is that
colour, its bottom left corner green."""
import struct
import sys

data = open(sys.argv[1], "rb").read()
offset = struct.unpack_from("<I", data, 10)[0]
width, height = struct.unpack_from("<ii", data, 18)
rows, top_first = abs(height), height < 0


def pixel(x, y):  # y from the top
    row = y if top_first else rows - 1 - y
    b, g, r = data[offset + (row * width + x) * 4:][:3]
    return "%02x%02x%02x" % (r, g, b)


bad = 0
for what, x, y, want in (
    ("the left, under the title bar", 10, rows // 3, sys.argv[2]),
    ("the middle", width // 2, rows // 2, sys.argv[2]),
    ("bottom right", width - 10, rows - 10, sys.argv[2]),
    ("bottom left", 10, rows - 10, "00ff00"),
):
    got = pixel(x, y)
    ok = all(abs(int(got[i:i + 2], 16) - int(want[i:i + 2], 16)) <= 2 for i in (0, 2, 4))
    print("  %s: %s is %s" % ("ok" if ok else "WRONG", what, got) + ("" if ok else ", not " + want))
    bad += not ok
sys.exit(1 if bad else 0)
