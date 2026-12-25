"""Checks pixels of a frame file (WINAPK_HEADLESS_FRAME): `python3 frame_pixels.py <frame.bmp> <what>=<rrggbb>@<x>,<y>...`,
x and y in per cent of the frame, from its top left corner."""
import struct
import sys

data = open(sys.argv[1], "rb").read()
offset = struct.unpack_from("<I", data, 10)[0]
width, height = struct.unpack_from("<ii", data, 18)
rows, top_first = abs(height), height < 0


def pixel(x, y):
    row = y if top_first else rows - 1 - y
    b, g, r = data[offset + (row * width + x) * 4:][:3]
    return "%02x%02x%02x" % (r, g, b)


bad = 0
for check in sys.argv[2:]:
    what, _, rest = check.partition("=")
    want, _, at = rest.partition("@")
    x, y = (float(v) / 100 for v in at.split(","))
    got = pixel(min(int(width * x), width - 1), min(int(rows * y), rows - 1))
    ok = all(abs(int(got[i:i + 2], 16) - int(want[i:i + 2], 16)) <= 2 for i in (0, 2, 4))
    print("  %s: %s is %s" % ("ok" if ok else "WRONG", what, got) + ("" if ok else ", not " + want))
    bad += not ok
sys.exit(1 if bad else 0)
