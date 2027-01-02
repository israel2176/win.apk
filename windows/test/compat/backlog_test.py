#!/usr/bin/env python3
"""backlog.py over logs made here, with the lines the runtime writes (host/stub_hits.h,
host/host_natives.cpp, host/guest_libs.cpp, host/crash_report.cpp, Boot's FATAL EXCEPTION):

    python3 backlog_test.py

Then sweep.py --merge over two report directories of those logs: the merged report ends with the
backlog and backlog.json is beside it.
"""

import json
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import backlog  # noqa: E402

# An app that drew; sweep.py's stamps lead its lines.
DREW = """\
   0.512 [win.apk] native not implemented on Windows yet, returning 0: android.media.Foo.native_setup()V
   0.913 [win.apk] guest called a system function not implemented on Windows yet, returning 0: AMidi_open
   0.914 [win.apk] guest uses a system variable not implemented on Windows yet, bound to zeroed memory: __sF2
   1.100 [win.apk] stub-imports: library=libgame.so count=4 loaded with imports not implemented on Windows yet, \
bound to a stub (Android would not load it): AMidi_open (libamidi.so), AMidi_close, ASensor_getName (libandroid.so), \
__sF3 (variable, libc.so)
   2.000 [W] Win.apk.ActivityHost: onCreate threw java.lang.IllegalStateException: boom -- continuing
   2.000 java.lang.RuntimeException: Unable to start activity
   2.000 \tat android.app.ActivityThread.performLaunchActivity(ActivityThread.java:3645)
   2.000 Caused by: java.lang.IllegalStateException: boom
   2.000 \tat com.example.Main.onCreate(Main.java:12)
   2.000 \tat android.app.Activity.performCreate(Activity.java:8305)
   2.500 [W] AudioTrack: setPresentation not implemented
   3.000 [win.apk] 60 frames presented
   3.001 [win.apk] not implemented on Windows yet, called this run (2):
   3.001 [win.apk]   41x native method android.media.Foo.native_setup()V
   3.001 [win.apk]   3x system function AMidi_open
"""

# The same app's second screen: the stub again, and the framework refusing.
SCREEN = """\
   0.500 [win.apk] not implemented on Windows yet, called this run (1):
   0.500 [win.apk]   9x native method android.media.Foo.native_setup()V
   0.700 [E] AndroidRuntime: FATAL EXCEPTION: main
   0.700 Process: com.example.one, PID: 4
   0.700 java.lang.UnsupportedOperationException: Slices are not supported at 0x7ffe1234
   0.700 \tat android.app.slice.SliceManager.pinSlice(SliceManager.java:120)
   0.700 \tat com.example.Settings.onCreate(Settings.java:40)
"""

# Killed before its summary; a fault in its own library, then the same fault unhandled.
CRASHED = """\
[win.apk] native not implemented on Windows yet, returning 0: android.media.Foo.native_setup()V
[win.apk] stub-imports: library=libengine.so count=2 loaded with imports not implemented on Windows yet, \
bound to a stub (Android would not load it): ASensor_getName, AMidi_open
[win.apk] stub-imports: total=2 functions=2 variables=0 libraries=1
[win.apk] first frame presented
[win.apk] crash: access violation reading 0x18 at libengine.so+0x1f20 (Engine_tick+0x10) (rip 0x7ff612341f20, thread 42)
[win.apk]   stack[+8]: libengine.so+0x2000
[win.apk] crash: unhandled access violation (0xc0000005) at libengine.so+0x1f20 (rip 0x7ff612341f20, thread 42); \
the process ends
java.lang.UnsupportedOperationException
\tat java.util.ImmutableCollections.uoe(ImmutableCollections.java:142)
\tat com.example.two.List.add(List.java:3)
"""

# The same exception as DREW's from another app's own frames, an abort and HotSpot's report.
OTHER = """\
[E] AndroidRuntime: FATAL EXCEPTION: main
Process: com.example.three, PID: 9
java.lang.IllegalStateException: other words
\tat com.example.three.Start.onCreate(Start.java:7)
\tat android.app.Activity.performCreate(Activity.java:8305)
[win.apk] abort(): the lines above say who called it (guest code through the shim, or the host)
[win.apk]   #0 winapk-runtime.exe+0x1234
[win.apk]   #1 libengine.so+0x99 (Engine_die+0x9)
[win.apk] crash: the guest called abort(); the process ends
# A fatal error has been detected by the Java Runtime Environment:
#
#  EXCEPTION_ACCESS_VIOLATION (0xc0000005) at pc=0x00007ff8a1b2c3d4, pid=12, tid=34
#
# Problematic frame:
# C  [aosp-hwui.dll+0x2c3d4]
"""


class BacklogTest(unittest.TestCase):
    def setUp(self):
        self.apps = {"com.example.one": ["one.log", "one.screens/01-Settings.log"], "com.example.two": ["two.log"],
                     "com.example.three": ["three.log"]}
        texts = {"one.log": DREW, "one.screens/01-Settings.log": SCREEN, "two.log": CRASHED, "three.log": OTHER}
        self.backlog = backlog.aggregate(self.apps, texts.__getitem__)

    def test_stubs(self):
        rows = {r["name"]: r for r in self.backlog["stubs"]}
        foo = rows["android.media.Foo.native_setup()V"]
        self.assertEqual(self.backlog["stubs"][0], foo)  # two apps called it: first
        self.assertEqual((foo["kind"], foo["apps"], foo["calls"]),
                         ("native method", ["com.example.one", "com.example.two"], 41 + 9 + 1))
        midi = rows["AMidi_open"]
        # Called in one app, only imported by the other.
        self.assertEqual((midi["apps"], midi["imported_by"], midi["calls"]),
                         (["com.example.one"], ["com.example.two"], 3))
        self.assertEqual(rows["__sF2"]["apps"], ["com.example.one"])
        sensor = rows["ASensor_getName"]
        self.assertEqual((sensor["apps"], sensor["imported_by"]), ([], ["com.example.one", "com.example.two"]))
        self.assertEqual((rows["AMidi_close"]["apps"], rows["AMidi_close"]["imported_by"]), ([], ["com.example.one"]))
        # Called ranks over imported, however many import it.
        names = [r["name"] for r in self.backlog["stubs"]]
        self.assertLess(names.index("__sF2"), names.index("ASensor_getName"))
        self.assertEqual((rows["__sF3"]["kind"], rows["__sF3"]["imported_by"]),
                         ("system variable", ["com.example.one"]))
        # The libraries and the run's total name no import.
        self.assertEqual(len(rows), 6, rows.keys())

    def test_crashes(self):
        rows = {r["signature"]: r for r in self.backlog["crashes"]}
        # The innermost cause and the framework's first frame: one line for both apps.
        java = rows["java.lang.IllegalStateException at android.app.Activity.performCreate"]
        self.assertEqual(java["apps"], ["com.example.one", "com.example.three"])
        self.assertEqual(self.backlog["crashes"][0], java)
        # The fault and its unhandled line are one crash.
        self.assertEqual(rows["access violation in libengine.so"]["apps"], ["com.example.two"])
        self.assertEqual(rows["abort() in libengine.so"]["apps"], ["com.example.three"])
        self.assertEqual(rows["EXCEPTION_ACCESS_VIOLATION in aosp-hwui.dll (HotSpot)"]["apps"], ["com.example.three"])
        self.assertIn("the guest called abort()", rows)
        self.assertIn("java.lang.UnsupportedOperationException at android.app.slice.SliceManager.pinSlice", rows)
        self.assertEqual(rows["access violation in libengine.so"]["example"]["log"], "two.log")
        self.assertEqual(len(rows), 6, rows.keys())  # the trace an app only logged is no crash

    def test_not_implemented(self):
        rows = {r["signature"]: r for r in self.backlog["not_implemented"]}
        self.assertEqual(sorted(rows), [
            "[W] AudioTrack: setPresentation not implemented",
            "java.lang.UnsupportedOperationException: Slices are not supported at 0x# "
            "at android.app.slice.SliceManager.pinSlice"])  # not the app's immutable list, not the stub lines
        self.assertEqual(rows["[W] AudioTrack: setPresentation not implemented"]["example"],
                         {"app": "com.example.one", "log": "one.log",
                          "line": "[W] AudioTrack: setPresentation not implemented"})

    def test_markdown(self):
        text = backlog.markdown(self.backlog, top=1)
        self.assertIn("4 logs of 3 apps", text)
        self.assertIn("| 2 | 0 | 51 | native method | `android.media.Foo.native_setup()V` |", text)
        self.assertNotIn("AMidi_open", text)  # past the first row
        self.assertIn("| 2 | `java.lang.IllegalStateException at android.app.Activity.performCreate` | "
                      "com.example.one, com.example.three |", text)

    def test_merge(self):
        with tempfile.TemporaryDirectory() as tmp:
            def part(name, logs):
                for rel, text in logs.items():
                    path = os.path.join(tmp, name, "logs", rel)
                    os.makedirs(os.path.dirname(path), exist_ok=True)
                    with open(path, "w", encoding="utf-8") as f:
                        f.write(text)
                with open(os.path.join(tmp, name, "report.json"), "w", encoding="utf-8") as f:
                    json.dump([], f)

            part("a", {"com.example.one.log": DREW, "com.example.one.screens/01-Settings.log": SCREEN,
                       "com.example.two.1.log": CRASHED, "com.example.two.log": CRASHED})
            part("b", {"com.example.three.log": OTHER})
            out = os.path.join(tmp, "out")
            done = subprocess.run([sys.executable, os.path.join(HERE, "sweep.py"), "--merge", os.path.join(tmp, "a"),
                                   os.path.join(tmp, "b"), "--out", out, "--backlog-top", "5"],
                                  capture_output=True, text=True)
            self.assertEqual(done.returncode, 0, done.stderr)
            with open(os.path.join(out, "backlog.json"), encoding="utf-8") as f:
                merged = json.load(f)
            self.assertEqual((merged["apps"], merged["logs"]), (3, 5))
            foo = merged["stubs"][0]
            # The first try and the second are one app, each run's calls counted.
            self.assertEqual((foo["apps"], foo["calls"]), (["com.example.one", "com.example.two"], 41 + 9 + 1 + 1))
            with open(os.path.join(out, "report.md"), encoding="utf-8") as f:
                report = f.read()
            self.assertIn("## Backlog", report)
            self.assertIn("`access violation in libengine.so`", report)
            self.assertIn("## Backlog", done.stdout)
            self.assertTrue(os.path.exists(os.path.join(out, "backlog.md")))


if __name__ == "__main__":
    unittest.main()
