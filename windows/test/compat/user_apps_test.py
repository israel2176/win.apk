#!/usr/bin/env python3
"""user_apps.py on a list, downloads and reports made here (no apkeep, no runtime, no network):

    python3 user_apps_test.py

The list's parser, the fetch's verdict for each way a download ends, the report's section and the
state against a baseline, then sweep.py --merge over two report directories of such a sweep; and
user_apps.txt itself reads.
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
import user_apps  # noqa: E402

SHA_A, SHA_B = "a" * 64, "b" * 64
BOTH = "x86_64;arm64-v8a"  # what an unpinned line asks apkeep for
LIST = "\n".join([
    "# a comment",
    "",
    "\t".join(["com.example.one", "-", "-", "-", "-", "#11,#12", "draws", "pr", "One: its home page"]),
    "\t".join(["com.example.two", "2.0 (beta)", "arm64-v8a", "-", SHA_A, "#20", "login", "-"]),
    "\t".join(["com.example.three", "-", "-", "-", "-", "-", "fails", "-", "Three: a packer"]),
    "\t".join(["com.example.four", "-", "-", "-", "-", "#40", "unknown", "-", "Four"]),
]) + "\n"

CRASH_LOG = """\
   1.000 [win.apk] crash: access violation reading 0x18 at libpack.so+0x1f20 (rip 0x7ff612341f20, thread 42)
   1.001 [win.apk] crash: unhandled access violation (0xc0000005) at libpack.so+0x1f20 (rip 0x7ff612341f20, thread \
42); the process ends
"""


def result(pkg, status):
    return {"package": pkg, "status": status, "seconds": 1.0, "jvm_crash": False, "stubbed_natives": [],
            "exceptions": {}, "guest_missing": [], "guest_load_failures": []}


class FakeTools:
    """What APKPure has: {(package, apkeep's arch=): (file name, bytes, --verify-apk's answer)}, and the versions
    it lists."""

    no_variant = False  # apkeep found no file with the code asked for

    def __init__(self, files, listed=None):
        self.files, self.listed, self.asked = files, listed or {}, []

    def download(self, pkg, version, arch, into):
        self.asked.append((pkg, version, arch))
        if (pkg, arch) not in self.files:
            return user_apps.NO_VARIANT if self.no_variant else None
        name, data, _ = self.files[(pkg, arch)]
        path = os.path.join(into, name)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def versions(self, pkg, arch):
        return self.listed.get(pkg, [])

    def verify(self, path):
        for (pkg, arch), (name, _, info) in self.files.items():
            if os.path.basename(path) == name:
                return dict({"exit": 4, "PACKAGE": pkg, "VERIFIED": "1", "VERSIONNAME": "1.0", "VERSIONCODE": "10",
                             "ABIS": arch.split(";")[0], "SIGNER": SHA_A}, **info)
        raise AssertionError(path)


class ListTest(unittest.TestCase):
    def read(self, text):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "list.txt")
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            return user_apps.read_user_apps(path)

    def test_lines(self):
        apps = self.read(LIST)
        self.assertEqual([a["package"] for a in apps],
                         ["com.example.one", "com.example.two", "com.example.three", "com.example.four"])
        self.assertEqual(apps[0], {"package": "com.example.one", "version": None, "arch": None, "sha256": None,
                                   "signer": None, "issues": [11, 12], "expect": "draws", "pr": True,
                                   "note": "One: its home page"})
        # A version name with a space, a pinned signer, no note.
        self.assertEqual((apps[1]["version"], apps[1]["arch"], apps[1]["signer"], apps[1]["note"]),
                         ("2.0 (beta)", "arm64-v8a", SHA_A, ""))
        self.assertEqual(apps[2]["issues"], [])
        self.assertEqual([a["package"] for a in user_apps.in_set(apps, "pr")], ["com.example.one"])
        self.assertEqual(user_apps.in_set(apps, "all"), apps)

    def test_a_line_that_does_not_read_is_an_error(self):
        good = ["com.example.one", "-", "-", "-", "-", "#1", "draws", "-"]
        for field, value, words in ((0, "example", "not a package name"), (2, "armeabi-v7a", "arch"),
                                    (3, "abc", "sha256"), (4, "abc", "signer"), (5, "one", "issues"),
                                    (6, "works", "expect"), (7, "yes", "set")):
            line = list(good)
            line[field] = value
            with self.assertRaisesRegex(ValueError, words):
                self.read("\t".join(line) + "\n")
        with self.assertRaisesRegex(ValueError, "1 tab-separated fields, not 8 or 9"):
            self.read(" ".join(good) + "\n")  # spaces, not tabs
        with self.assertRaisesRegex(ValueError, "listed twice"):
            self.read(("\t".join(good) + "\n") * 2)

    def test_the_checked_in_list(self):
        apps = user_apps.read_user_apps(os.path.join(HERE, "user_apps.txt"))
        self.assertGreater(len(apps), 40)
        # Apps with more than one report are there, and every app names its issues or is docs/APPS.md's.
        by = {a["package"]: a for a in apps}
        self.assertEqual(len(by["com.oceanwing.soundcore"]["issues"]), 9)
        for a in apps:
            self.assertTrue(a["issues"] or "docs/APPS.md" in a["note"], a["package"])
            self.assertTrue(a["note"], a["package"])
        # A pull request's few are ones with a first screen to draw.
        few = user_apps.in_set(apps, "pr")
        self.assertTrue(0 < len(few) <= 8, len(few))
        for a in few:
            self.assertIn(a["expect"], ("draws", "login"), a["package"])

    def test_listed_versions(self):
        self.assertEqual(user_apps.listed_versions("Versions available for com.example on APKPure:\n"
                                                   "| 2.0 (beta), 1.9, 1.8\n"), ["2.0 (beta)", "1.9", "1.8"])
        self.assertEqual(user_apps.listed_versions("Could not get versions\n"), [])


class FetchTest(unittest.TestCase):
    def fetch(self, app, tools):
        app = dict({"version": None, "arch": None, "sha256": None, "signer": None, "issues": [], "expect": "draws",
                    "pr": False, "note": ""}, **app)
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.apks = os.path.join(self.tmp.name, "apks")
        return user_apps.fetch_app(app, tools, self.apks, os.path.join(self.tmp.name, "part"), sleep=lambda s: None)

    def test_fetched_unpinned(self):
        tools = FakeTools({("com.example.one", BOTH): ("com.example.one@1.0.xapk", b"one", {})})
        rec = self.fetch({"package": "com.example.one"}, tools)
        self.assertEqual((rec["status"], rec["file"], rec["arch"], rec["bundle"], rec["version_name"],
                          rec["version_code"], rec["signer"]),
                         ("fetched", "com.example.one.xapk", "x86_64", True, "1.0", "10", SHA_A))
        self.assertEqual(rec["sha256"], user_apps.sha256_of(os.path.join(self.apks, "com.example.one.xapk")))
        # Asked once, as a device with both ABIs: x86_64 alone would get an older version (soundcore's 3.9.1).
        self.assertEqual(tools.asked, [("com.example.one", None, BOTH)])

    def test_the_files_code(self):
        def fetch(abis, asked=BOTH, **app):
            return self.fetch(dict({"package": "com.example.one"}, **app),
                              FakeTools({("com.example.one", asked): ("a.apk", b"a", {"ABIS": abis})}))

        rec = fetch("arm64-v8a,armeabi-v7a")
        self.assertEqual((rec["status"], rec["arch"], rec["bundle"]), ("fetched", "arm64-v8a", False))
        self.assertEqual(fetch("arm64-v8a,x86_64")["arch"], "x86_64")
        rec = fetch("x86,armeabi-v7a")
        self.assertEqual(rec["status"], "no-64-bit-code")
        self.assertIn("armeabi-v7a", rec["detail"])
        self.assertFalse(os.path.exists(self.apks))  # nothing to run
        # An app with no native code runs anywhere.
        rec = fetch("")
        self.assertEqual((rec["status"], rec["arch"]), ("fetched", None))
        # A pinned arch is the only one asked for, and the file has to have it.
        self.assertEqual(fetch("arm64-v8a", "arm64-v8a", arch="arm64-v8a")["status"], "fetched")
        self.assertEqual(fetch("x86_64", "arm64-v8a", arch="arm64-v8a")["status"], "no-64-bit-code")

    def test_no_file(self):
        tools = FakeTools({})
        self.assertEqual(self.fetch({"package": "com.example.one"}, tools)["status"], "not-on-apkpure")
        self.assertEqual(len(tools.asked), 3)
        rec = self.fetch({"package": "com.example.one", "version": "1.0"},
                         FakeTools({}, {"com.example.one": ["1.2", "1.1"]}))
        self.assertEqual(rec["status"], "version-gone")
        self.assertIn("1.2, 1.1", rec["detail"])
        rec = self.fetch({"package": "com.example.one", "version": "1.1"},
                         FakeTools({}, {"com.example.one": ["1.2", "1.1"]}))
        self.assertEqual(rec["status"], "download-failed")
        # APKPure could not be asked: that says nothing of whether it has the app.
        rec = self.fetch({"package": "com.example.one"}, FakeTools({}, {"com.example.one": None}))
        self.assertEqual(rec["status"], "download-failed")
        # Listed, and only as 32-bit code: apkeep says so, and is not asked again.
        tools = FakeTools({}, {"com.example.one": ["1.2"]})
        tools.no_variant = True
        self.assertEqual(self.fetch({"package": "com.example.one"}, tools)["status"], "no-64-bit-code")
        self.assertEqual(len(tools.asked), 1)

    def test_the_file_is_not_the_app(self):
        key = ("com.example.one", BOTH)

        def status(info, **app):
            return self.fetch(dict({"package": "com.example.one"}, **app), FakeTools({key: ("a.apk", b"a", info)}))

        self.assertEqual(status({"PACKAGE": "com.example.other"})["status"], "wrong-package")
        self.assertEqual(status({"VERIFIED": "0", "REASON": "digest mismatch"})["detail"], "digest mismatch")
        self.assertEqual(status({"exit": 1, "PACKAGE": ""})["status"], "not-verified")
        self.assertEqual(status({"exit": 3, "VERIFIED": "0", "REASON": "digest mismatch"})["status"], "not-verified")
        self.assertEqual(status({"exit": 0})["status"], "fetched")  # Google's own app; every other exits 4
        self.assertEqual(status({"VERSIONNAME": "1.1"}, version="1.0")["status"], "wrong-version")

    def test_pins(self):
        key = ("com.example.one", BOTH)
        tools = FakeTools({key: ("a.apk", b"a", {})})
        real = user_apps.hashlib.sha256(b"a").hexdigest()

        def status(**app):
            rec = self.fetch(dict({"package": "com.example.one"}, **app), tools)
            return rec["status"], rec["detail"]

        self.assertEqual(status(sha256=real, signer=SHA_A), ("fetched", ""))
        self.assertEqual(status(signer=SHA_B)[0], "signer-changed")
        self.assertEqual(status(sha256=SHA_B)[0], "hash-changed")  # who made the new file is not known
        # APKPure packed the file again: the same publisher's, run and said.
        self.assertEqual(status(sha256=SHA_B, signer=SHA_A), ("fetched", f"the file changed ({real}), same signer"))


class ReportTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.list = os.path.join(self.tmp.name, "list.txt")
        with open(self.list, "w", encoding="utf-8") as f:
            f.write(LIST)
        self.apps = user_apps.read_user_apps(self.list)
        self.logs = os.path.join(self.tmp.name, "logs")
        os.makedirs(self.logs)
        with open(os.path.join(self.logs, "com.example.two.log"), "w", encoding="utf-8") as f:
            f.write(CRASH_LOG)
        self.fetched = {
            "com.example.one": {"package": "com.example.one", "status": "fetched", "detail": "", "arch": "x86_64",
                                "bundle": True, "version_name": "1.0", "version_code": "10", "sha256": SHA_B,
                                "signer": SHA_A, "file": "com.example.one.xapk"},
            "com.example.two": {"package": "com.example.two", "status": "fetched", "detail": "", "arch": "arm64-v8a",
                                "bundle": False, "version_name": "2.0 (beta)", "version_code": "20", "sha256": SHA_B,
                                "signer": SHA_A, "file": "com.example.two.apk"},
            "com.example.three": {"package": "com.example.three", "status": "not-on-apkpure",
                                  "detail": "APKPure lists no version for arm64-v8a"}}
        self.results = [result("com.example.one", "drew"), result("com.example.two", "crashed")]

    def section(self, baseline):
        lines, state = user_apps.section(self.apps, self.fetched, self.results, baseline, self.logs, backlog.extract)
        return "\n".join(lines), state

    def test_no_baseline(self):
        text, state = self.section(None)
        self.assertIn("4 apps of user_apps.txt: 2 fetched from APKPure, 1 drew.", text)
        self.assertIn("No baseline yet", text)
        self.assertIn("| com.example.one | [#11](https://github.com/israel2176/win.apk/issues/11), "
                      "[#12](https://github.com/israel2176/win.apk/issues/12) | draws | yes, 1.0 (10), x86_64, bundle "
                      "| drew |  |  |", text)
        self.assertIn("| com.example.two | [#20](https://github.com/israel2176/win.apk/issues/20) | login | "
                      "yes, 2.0 (beta) (20), arm64-v8a | crashed | access violation in libpack.so |  |", text)
        self.assertIn("| com.example.three |  | fails | no, not-on-apkpure: APKPure lists no version for arm64-v8a |",
                      text)
        self.assertIn("| com.example.four | [#40](https://github.com/israel2176/win.apk/issues/40) | unknown | "
                      "no, not tried", text)
        self.assertNotIn("Changed against the baseline", text)
        self.assertIn("Not as user_apps.txt expects (1):\n- com.example.two: expected login, crashed", text)
        # Only the apps that ran have a state; the one with no signer pinned gets its line to pin.
        self.assertEqual(state, {"com.example.one": "drew", "com.example.two": "crashed"})
        self.assertIn("\t".join(["com.example.one", "1.0", "x86_64", SHA_B, SHA_A, "#11,#12", "draws",
                                 "pr", "One: its home page"]), text)
        # com.example.two's signer is pinned: the newest version its publisher signed is what it runs.
        self.assertIn("Not pinned (1)", text)

    def test_against_a_baseline(self):
        text, state = self.section({"com.example.one": "crashed", "com.example.two": "crashed",
                                    "com.example.three": "drew"})
        self.assertIn("| drew |  | **was crashed** |", text)
        self.assertIn("| crashed | access violation in libpack.so | same |", text)
        self.assertIn("|  |  | not run (baseline: drew) |", text)
        self.assertIn("Changed against the baseline (1):\n- com.example.one: crashed -> drew", text)
        # Not fetched says nothing of the app: its state stays.
        self.assertEqual(state["com.example.three"], "drew")
        self.assertNotIn("com.example.four", state)

    def test_an_app_new_to_the_baseline_and_one_the_sweep_did_not_run(self):
        self.results = self.results[:1]
        text, state = self.section({"com.example.two": "drew"})
        self.assertIn("| drew |  | new |", text)
        self.assertEqual(state["com.example.two"], "not-run")
        self.assertIn("- com.example.two: drew -> not-run", text)
        self.assertIn("Not as user_apps.txt expects: none.", text)

    def test_a_known_failure_that_drew_is_said(self):
        self.fetched["com.example.three"] = dict(self.fetched["com.example.one"], package="com.example.three")
        self.results.append(result("com.example.three", "drew"))
        self.assertIn("- com.example.three: expected fails, drew", self.section(None)[0])

    def test_state_file(self):
        path = os.path.join(self.tmp.name, "state.txt")
        self.assertIsNone(user_apps.read_state(path))
        with open(path, "w", encoding="utf-8") as f:
            f.write("# heading\ncom.example.one drew\ncom.example.two crashed # note\n\n")
        self.assertEqual(user_apps.read_state(path), {"com.example.one": "drew", "com.example.two": "crashed"})

    def test_merge(self):
        def part(name, records, results, logs):
            root = os.path.join(self.tmp.name, name)
            os.makedirs(os.path.join(root, "logs"))
            for pkg, text in logs.items():
                with open(os.path.join(root, "logs", pkg + ".log"), "w", encoding="utf-8") as f:
                    f.write(text)
            for file, data in (("report.json", results), (user_apps.FETCH_JSON, records)):
                with open(os.path.join(root, file), "w", encoding="utf-8") as f:
                    json.dump(data, f)
            return root

        a = part("a", [self.fetched["com.example.one"], self.fetched["com.example.three"]], self.results[:1], {})
        b = part("b", [self.fetched["com.example.two"]], self.results[1:], {"com.example.two": CRASH_LOG})
        state = os.path.join(self.tmp.name, "state.txt")
        with open(state, "w", encoding="utf-8") as f:
            f.write("com.example.one drew\ncom.example.two drew\ncom.example.three crashed\n")
        out = os.path.join(self.tmp.name, "out")
        sweep = [sys.executable, os.path.join(HERE, "sweep.py"), "--merge", a, b, "--out", out, "--baseline", "",
                 "--user-apps", self.list, "--user-apps-state", state]
        done = subprocess.run(sweep, capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stderr)
        with open(os.path.join(out, "report.md"), encoding="utf-8") as f:
            report = f.read()
        self.assertIn("## Apps users reported", report)
        self.assertIn("| crashed | access violation in libpack.so | **was drew** |", report)
        self.assertLess(report.index("## Apps users reported"), report.index("## Backlog"))
        with open(os.path.join(out, user_apps.STATE_TXT), encoding="utf-8") as f:
            lines = [line.strip() for line in f if not line.startswith("#")]
        self.assertEqual(lines, ["com.example.one drew", "com.example.three crashed", "com.example.two crashed"])
        with open(os.path.join(out, user_apps.FETCH_JSON), encoding="utf-8") as f:
            self.assertEqual([r["package"] for r in json.load(f)],
                             ["com.example.one", "com.example.three", "com.example.two"])
        # A pull request's set: only its apps are in the section, and the rest keep the state they had.
        few = os.path.join(self.tmp.name, "few")
        done = subprocess.run(sweep[:3] + [a, "--out", few] + sweep[7:] + ["--user-apps-set", "pr"],
                              capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn("1 apps of user_apps.txt: 1 fetched from APKPure, 1 drew.", done.stdout)
        self.assertNotIn("| com.example.two |", done.stdout)
        with open(os.path.join(few, user_apps.STATE_TXT), encoding="utf-8") as f:
            self.assertEqual([line.strip() for line in f if not line.startswith("#")],
                             ["com.example.one drew", "com.example.three crashed", "com.example.two drew"])
        # The F-Droid sweep's merge, with no fetch record in its parts, has no such section.
        os.remove(os.path.join(a, user_apps.FETCH_JSON))
        os.remove(os.path.join(b, user_apps.FETCH_JSON))
        plain = os.path.join(self.tmp.name, "plain")
        done = subprocess.run(sweep[:3] + [a, b, "--out", plain], capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertNotIn("Apps users reported", done.stdout)
        self.assertFalse(os.path.exists(os.path.join(plain, user_apps.STATE_TXT)))


class CommandTest(unittest.TestCase):
    def test_the_fetch_writes_the_sweeps_list(self):
        """main() with a stand-in apkeep and runtime: scripts that answer as the tools do."""
        if os.name == "nt":
            self.skipTest("the stand-ins are shell scripts")
        with tempfile.TemporaryDirectory() as tmp:
            apkeep = os.path.join(tmp, "apkeep")
            with open(apkeep, "w") as f:
                # -l lists nothing; com.example.one comes as a bundle, the others do not come.
                f.write('#!/bin/sh\n[ "$1" = -l ] && exit 0\ncase "$2" in com.example.one) '
                        'cd "$7" && printf one > com.example.one.xapk;; esac\n')
            runtime = os.path.join(tmp, "stage", "bin", "winapk-runtime.exe")
            os.makedirs(os.path.dirname(runtime))
            with open(runtime, "w") as f:
                f.write("#!/bin/sh\nprintf 'PACKAGE\\tcom.example.one\\nVERIFIED\\t1\\nABIS\\tx86_64,arm64-v8a\\n"
                        "VERSIONCODE\\t10\\nVERSIONNAME\\t1.0\\nSIGNER\\t%s\\n'\nexit 4\n" % SHA_A)
            for exe in (apkeep, runtime):
                os.chmod(exe, 0o755)
            lst = os.path.join(tmp, "list.txt")
            with open(lst, "w", encoding="utf-8") as f:
                f.write(LIST)
            real_waits, user_apps.TRY_WAITS = user_apps.TRY_WAITS, (0,)
            argv = sys.argv
            sys.argv = ["user_apps.py", "--apkeep", apkeep, "--runtime", os.path.join(tmp, "stage"), "--apks",
                        os.path.join(tmp, "apks"), "--out", os.path.join(tmp, "out"), "--apps", lst, "--only",
                        "com.example.one,com.example.three"]
            try:
                self.assertEqual(user_apps.main(), 0)  # a fetch that fails fails nothing
            finally:
                sys.argv, user_apps.TRY_WAITS = argv, real_waits
            with open(os.path.join(tmp, "apks", "apps.txt"), encoding="utf-8") as f:
                self.assertEqual([line.strip() for line in f if not line.startswith("#")],
                                 ["com.example.one 10 com.example.one.xapk"])
            with open(os.path.join(tmp, "out", user_apps.FETCH_JSON), encoding="utf-8") as f:
                self.assertEqual([(r["package"], r["status"]) for r in json.load(f)],
                                 [("com.example.one", "fetched"), ("com.example.three", "not-on-apkpure")])
            # sweep.py reads that list and finds the bundle in the folder without a download.
            import sweep
            apps = sweep.read_apps(os.path.join(tmp, "apks", "apps.txt"), set())
            self.assertEqual(sweep.fetch(*apps[0], os.path.join(tmp, "apks")),
                             os.path.join(tmp, "apks", "com.example.one.xapk"))
            self.assertTrue(os.path.exists(os.path.join(tmp, "out", "fetch", "com.example.three.log")))
            self.assertFalse(os.path.exists(os.path.join(tmp, "apks", "part")))


if __name__ == "__main__":
    unittest.main()
