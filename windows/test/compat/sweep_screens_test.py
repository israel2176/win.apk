#!/usr/bin/env python3
"""sweep.py --screens with a stand-in for winapk-runtime.exe (a script that prints a run's lines and
writes its frame), on any machine with a POSIX shell:

    python3 sweep_screens_test.py

The first run draws; then each exported activity is a run of its own in the same data directory,
one draws, one closes itself and is not waited for, and the budget stops the rest. Their logs feed
the backlog.
"""

import argparse
import json
import os
import stat
import struct
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import backlog  # noqa: E402
import screens_crawl  # noqa: E402
import sweep  # noqa: E402

# $2 is the APK, $4 the data directory. The frame is the BMP the test left beside the script.
RUNTIME = r"""#!/bin/sh
here=$(dirname "$0")
echo "run $MACAPK_LAUNCH_ACTIVITY" >> "$4/runs.txt"
case "$MACAPK_LAUNCH_ACTIVITY" in
  "")
    echo "[win.apk] native not implemented on Windows yet, returning 0: a.First.n()V" ;;
  com.example.Settings)
    echo "[win.apk] native not implemented on Windows yet, returning 0: a.Settings.n()V"
    echo "[win.apk] not implemented on Windows yet, called this run (1):"
    echo "[win.apk]   7x native method a.Settings.n()V" ;;
  com.example.Share)
    echo "[I] Win.apk.Boot: task is empty (last activity finished) -> hiding the app"
    exec sleep 60 ;;
  *)
    exec sleep 60 ;;
esac
cp "$here/frame.bmp" "$WINAPK_HEADLESS_FRAME"
echo "[win.apk] first frame presented"
echo "[win.apk] $WINAPK_HEADLESS_EXIT_AFTER_FRAMES frames presented"
"""


def bmp(path):
    """A 64x64 32-bit BMP of many colors."""
    pixels = b"".join(struct.pack("<BBBB", x * 4, y * 4, (x + y) * 2, 255) for y in range(64) for x in range(64))
    with open(path, "wb") as f:
        f.write(b"BM" + struct.pack("<IHHI", 54 + len(pixels), 0, 0, 54)
                + struct.pack("<IiiHHIIiiII", 40, 64, 64, 1, 32, 0, len(pixels), 0, 0, 0, 0) + pixels)


@unittest.skipIf(os.name == "nt", "the stand-in runtime is a shell script")
class ScreensTest(unittest.TestCase):
    def test_exported_activities(self):
        acts = [{"class": "a.Main", "exported": True, "enabled": None, "launcher": True},
                {"class": "a.Open", "exported": True, "enabled": None, "launcher": False},
                {"class": "a.Inner", "exported": False, "enabled": None, "launcher": False},
                {"class": "a.Off", "exported": True, "enabled": False, "launcher": False}]
        real = screens_crawl.apk_activities
        try:
            screens_crawl.apk_activities = lambda apk: ("a", acts)
            self.assertEqual(sweep.exported_activities("x.apk"), ["a.Open"])
        finally:
            screens_crawl.apk_activities = real
        # Not an APK at all (a bundle has no manifest at its root): no screens, no error.
        self.assertEqual(sweep.exported_activities(os.path.join(HERE, "apps.txt")), [])

    def test_screens(self):
        with tempfile.TemporaryDirectory() as tmp:
            os.makedirs(os.path.join(tmp, "rt", "bin"))
            exe = os.path.join(tmp, "rt", "bin", "winapk-runtime.exe")
            with open(exe, "w") as f:
                f.write(RUNTIME)
            os.chmod(exe, os.stat(exe).st_mode | stat.S_IXUSR)
            bmp(os.path.join(tmp, "rt", "bin", "frame.bmp"))
            out = os.path.join(tmp, "out")
            for sub in ("logs", "frames", "data"):
                os.makedirs(os.path.join(out, sub))
            args = argparse.Namespace(runtime=os.path.join(tmp, "rt"), launcher=None, jdk=None, locales="",
                                      frames=5, timeout=30)
            pkg, apk = "com.example", os.path.join(tmp, "app.apk")
            first = sweep.run_app(pkg, apk, args, out)
            self.assertEqual(first["status"], "drew")
            # The task the first run left: no screen starts over it.
            kept = os.path.join(out, "data", pkg, "apps", "app", "task-state.parcel")
            os.makedirs(os.path.dirname(kept))
            open(kept, "w").close()
            real = sweep.exported_activities
            try:
                sweep.exported_activities = lambda apk: ["com.example.Settings", "com.example.Share",
                                                         "com.example.Slow", "com.example.Never"]
                start = time.time()
                screens = sweep.run_screens(pkg, apk, args, out, 12)
                took = time.time() - start
            finally:
                sweep.exported_activities = real
            # Settings drew; Share closed itself and was stopped 3 s later, not after its minute; Slow
            # got what was left of the 12 s; Never was not started.
            self.assertEqual([(s["activity"], s["status"]) for s in screens],
                             [("com.example.Settings", "drew"), ("com.example.Share", "finished"),
                              ("com.example.Slow", "no-frame")])
            self.assertLess(took, 20)
            self.assertFalse(os.path.exists(kept))
            self.assertEqual(screens[0]["stubbed_natives"], ["a.Settings.n()V"])
            # One data directory, left by the first run, for every screen.
            with open(os.path.join(out, "data", pkg, "runs.txt")) as f:
                self.assertEqual(f.read().split("\n")[:4], ["run ", "run com.example.Settings",
                                                           "run com.example.Share", "run com.example.Slow"])
            logs = os.path.join(out, "logs")
            self.assertEqual(sorted(os.listdir(os.path.join(logs, pkg + ".screens"))),
                             ["01-Settings.log", "02-Share.log", "03-Slow.log"])
            self.assertTrue(os.path.exists(os.path.join(out, "frames", pkg + ".bmp")))  # the first screen's
            self.assertFalse(os.path.exists(os.path.join(out, "data", pkg + ".screen.bmp")))
            # The screens' logs are the app's in the backlog.
            first["screens"] = screens
            report = sweep.write_report([first], out)
            self.assertIn("Screens past the first (--screens): 3 started in 1 apps", report)
            with open(os.path.join(out, "backlog.json"), encoding="utf-8") as f:
                stubs = {r["name"]: r for r in json.load(f)["stubs"]}
            self.assertEqual((stubs["a.Settings.n()V"]["apps"], stubs["a.Settings.n()V"]["calls"]), ([pkg], 7))
            self.assertEqual(stubs["a.First.n()V"]["apps"], [pkg])
            self.assertEqual(backlog.collect(logs)[pkg][0], os.path.join(logs, pkg + ".log"))


if __name__ == "__main__":
    unittest.main()
