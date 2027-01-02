#!/usr/bin/env python3
"""The apps users reported (user_apps.txt): fetched for the sweep, and their section of its report.

    user_apps.py --apkeep <apkeep> --runtime <staged runtime dir> --apks <dir> --out <report dir>
                 [--apps user_apps.txt] [--set all|pr] [--jdk <dir>] [--launcher wine] [--only pkg,...] [--shard I/N]
    sweep.py --runtime <staged runtime dir> --apps <apks dir>/apps.txt --apks <apks dir> --out <report dir>
    sweep.py --merge <report dir>... --out <report dir> --baseline ""
             [--user-apps user_apps.txt] [--user-apps-set all|pr] [--user-apps-state user_apps_state.txt]

The sweep's own corpus (apps.txt) is F-Droid's, which has none of the apps people open issues about.
user_apps.txt lists those, by package, with the issues that reported each and what is expected of it
today. They are commercial apps: none is kept in the repository, in a cache or in an artifact. This
fetches each from APKPure with the apkeep the build stages (windows/scripts/fetch_apkeep.sh,
<stage>/bin/tools/apkeep.exe), as CI's "Google's pinned apps" step does: three tries, asked as
Android 14 (sdk=34), then `winapk-runtime --verify-apk` for the file's package, version, ABIs and
signer. What came is compared with the line's pins:

    version   APKPure's version name; "-" takes the newest
    arch      x86_64 or arm64-v8a; "-" asks as Win.apk's device lists them, x86_64 then arm64-v8a: the
              newest version with code for either, its x86_64 build where it has one. (Asked for x86_64
              alone APKPure gives the last version that had any: soundcore's is 3.9.1 beside 6.4.0.)
    sha256    the file's; "-" takes any
    signer    the signing certificates' SHA-256, --verify-apk's SIGNER; "-" while the line is new

APKPure packs its own .xapk files and may pack one again, so a file whose hash changed is still run
when its pinned signer is the same (the report says so); with no signer pinned, or another signer,
it is not run. A line with only its signer pinned runs the newest version its publisher signed, which
is what a user who installs the app today has. A line with no signer is run as fetched, and the
report gives its version, hash and signer to pin it with.

--set pr takes only the lines marked "pr": the few a pull request boots (CI's "Apps users reported");
--merge wants the same set (--user-apps-set), or the rest would read as not tried.

It writes <apks dir>/apps.txt, "package versionCode file" for each app that may run, which sweep.py
takes as its corpus (--apps; the file is in --apks already, a bundle too), and
<report dir>/user_apps_fetch.json, each app's fetch: "fetched", or why not:

    not-on-apkpure   APKPure lists no version of it for this device: it is not there, or not served
                     to the machine's address (a region's app)
    version-gone     APKPure lists versions, not the pinned one
    download-failed  the version is listed and no file came in three tries, or APKPure could not be asked
    not-verified     the file is not an app --verify-apk can read, or its signature does not verify
    wrong-package, wrong-version   the file is another app's, or another version's
    no-64-bit-code   no version APKPure lists has code for the ABIs asked for (only armeabi-v7a, x86):
                     Win.apk refuses it
    hash-changed, signer-changed   against the pins, above

A fetch that fails is reported and fails nothing. <report dir>/fetch/<package>.log is apkeep's and
--verify-apk's output.

sweep.py --merge puts the section "Apps users reported" in its report when a part has a
user_apps_fetch.json: per app whether it was fetched, its status, the first crash signature of its
log (backlog.py), its issues, and its state against a baseline (--user-apps-state,
user_apps_state.txt beside this file, absent at first: "package state" per line, the state a
status of the sweep or not-run). An app that was not fetched has no state: the baseline's is kept.
<report dir>/user_apps_state.txt is the baseline as this sweep has it, to copy over the file when
the sweep is accepted. "drew" is any first screen: the list's note says which one is expected (a
login, a terms screen), and the kept frame shows which one it was.
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ISSUES = "https://github.com/israel2176/win.apk/issues/"
FETCH_JSON = "user_apps_fetch.json"
STATE_TXT = "user_apps_state.txt"
ARCHES = ("x86_64", "arm64-v8a")
# What a line expects of the app today: its first screen draws; it draws a login or terms screen and
# goes no further without an account or a device; it is known not to start (the issue says why);
# nothing is known yet (its issue is open, or was closed with no run of a 64-bit build).
EXPECT = ("draws", "login", "fails", "unknown")
APP_FILES = (".apk", ".xapk", ".apkm", ".apks")
# 5 s then 20 s apart, as the launcher's setup_fetch_thread and CI's "Google's pinned apps".
TRY_WAITS = (0, 5, 20)
# What apkeep prints when the app is listed and no file of it has the code asked for: another try gives no other.
NO_VARIANT = "Could not find a download containing the specified arch"
SETS = ("all", "pr")
# --verify-apk's exit codes for a file it read: signed by Google, and by another signer (3 and 1 are a signature
# that does not verify and no app).
VERIFY_READ = (0, 4)
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
PACKAGE_RE = re.compile(r"^[A-Za-z][\w]*(\.[A-Za-z_][\w]*)+$")


def read_user_apps(path):
    """The list's lines: tab-separated package, version, arch, sha256, signer, issues, expect, set, note.
    '#' starts a comment line; "-" is an empty pin. A line that does not read is an error, not skipped:
    a skipped app would silently not run."""
    apps, seen = [], set()
    with open(path, encoding="utf-8") as f:
        for n, raw in enumerate(f, 1):
            line = raw.rstrip("\r\n")
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            fields = [x.strip() for x in line.split("\t")]
            if len(fields) not in (8, 9):
                raise ValueError(f"{path}:{n}: {len(fields)} tab-separated fields, not 8 or 9")
            pkg, version, arch, sha256, signer, issues, expect, mark = fields[:8]

            def bad(what):
                return ValueError(f"{path}:{n}: {pkg}: {what}")

            if not PACKAGE_RE.match(pkg):
                raise bad("not a package name")
            if pkg in seen:
                raise bad("listed twice")
            if arch != "-" and arch not in ARCHES:
                raise bad(f"arch {arch!r} is not one of {', '.join(ARCHES)} or -")
            if sha256 != "-" and not SHA256_RE.match(sha256):
                raise bad("sha256 is not 64 lowercase hex digits or -")
            if signer != "-" and not all(SHA256_RE.match(s) for s in signer.split(",")):
                raise bad("signer is not --verify-apk's SIGNER (SHA-256 digests, comma-separated) or -")
            numbers = [i.lstrip("#") for i in issues.split(",")] if issues != "-" else []
            if not all(i.isdigit() for i in numbers):
                raise bad(f"issues {issues!r} is not #N,#N or -")
            if expect not in EXPECT:
                raise bad(f"expect {expect!r} is not one of {', '.join(EXPECT)}")
            if mark not in ("pr", "-"):
                raise bad(f"set {mark!r} is not pr or -")
            if not version:
                raise bad("no version (- takes the newest)")
            seen.add(pkg)
            apps.append({"package": pkg, "version": None if version == "-" else version,
                         "arch": None if arch == "-" else arch, "sha256": None if sha256 == "-" else sha256,
                         "signer": None if signer == "-" else signer, "issues": [int(i) for i in numbers],
                         "expect": expect, "pr": mark == "pr", "note": fields[8] if len(fields) == 9 else ""})
    return apps


def in_set(apps, which):
    """The list's apps of --set: all of them, or the ones marked "pr"."""
    return [a for a in apps if which == "all" or a["pr"]]


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def listed_versions(text):
    """The version names of `apkeep -l`'s output: its lines past the heading, "| 1.2.3, 1.2.2"."""
    versions = []
    for line in text.splitlines():
        line = line.strip()
        if line.startswith("|"):
            versions += [v.strip() for v in line.lstrip("| ").split(",") if v.strip()]
    return versions


class Tools:
    """apkeep and --verify-apk as they are run; the tests put their own in its place."""

    def __init__(self, apkeep, runtime, jdk=None, launcher=None, data=None, log=None):
        self.apkeep, self.runtime, self.jdk, self.launcher, self.data = apkeep, runtime, jdk, launcher, data
        self.log = log or (lambda text: None)

    def _run(self, cmd, timeout, cwd=None):
        self.log("$ " + " ".join(cmd) + "\n")
        try:
            done = subprocess.run(cmd, cwd=cwd, timeout=timeout, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                  stdin=subprocess.DEVNULL)
            out, err, code = done.stdout, done.stderr, done.returncode
        except subprocess.TimeoutExpired as e:
            out, err, code = e.stdout or b"", e.stderr or b"", "timeout"
        except OSError as e:
            out, err, code = b"", str(e).encode(), "not started"
        out, err = out.decode("utf-8", "replace"), err.decode("utf-8", "replace")
        self.log(out + err + f"(exit {code})\n")
        return code, out, err

    def _path(self, path):
        import sweep  # not at import: sweep imports this
        return sweep.win_path(path, self.launcher)

    def _wrap(self, exe):
        return ([self.launcher] if self.launcher and exe.lower().endswith(".exe") else []) + [exe]

    def download(self, pkg, version, arch, into):
        """One apkeep run into the empty folder `into`; the app file it left, None, or NO_VARIANT."""
        _, out, _ = self._run(self._wrap(self.apkeep) + ["-a", f"{pkg}@{version}" if version else pkg, "-d", "apk-pure",
                                                         "-o", f"acknowledge_dangers=true,arch={arch},sdk=34",
                                                         "."], 900, cwd=into)  # also right for a Linux apkeep
        files = [os.path.join(into, f) for f in sorted(os.listdir(into))
                 if f.lower().endswith(APP_FILES) and os.path.getsize(os.path.join(into, f)) > 0]
        return files[0] if files else NO_VARIANT if NO_VARIANT in out else None

    def versions(self, pkg, arch):
        """The versions APKPure lists for the app, as this device; empty when it lists none, None when it could not
        be asked."""
        code, out, _ = self._run(self._wrap(self.apkeep) + ["-l", "-a", pkg, "-d", "apk-pure", "-o",
                                                         f"arch={arch},sdk=34"], 300)
        return listed_versions(out) if code == 0 else None

    def verify(self, path):
        """--verify-apk's lines as a dict, with "exit" its exit code."""
        cmd = [os.path.join(self.runtime, "bin", "winapk-runtime.exe")]
        if self.jdk:
            cmd += ["--jdk", self._path(self.jdk)]
        if self.data:
            cmd += ["--data", self._path(self.data)]
        code, out, _ = self._run(([self.launcher] if self.launcher else []) + cmd + ["--verify-apk", self._path(path)],
                                 600)
        info = {"exit": code}
        for line in out.splitlines():
            key, tab, value = line.partition("\t")
            if tab:
                info.setdefault(key, value.strip())
        return info


def fetch_app(app, tools, apks, tmp, sleep=time.sleep):
    """Fetches one app of the list into `apks` and judges the file; its record of user_apps_fetch.json."""
    pkg = app["package"]
    rec = {"package": pkg, "status": None, "detail": "", "pinned": {k: app[k] for k in ("version", "arch", "sha256",
                                                                                      "signer")}}

    def end(status, detail=""):
        rec["status"], rec["detail"] = status, detail
        return rec

    abis_wanted = [app["arch"]] if app["arch"] else ARCHES
    arch = ";".join(abis_wanted)  # apkeep's list, in order of preference
    path = None
    for attempt, wait in enumerate(TRY_WAITS):
        if wait:
            sleep(wait)
        part = os.path.join(tmp, f"{pkg}.{attempt}")
        shutil.rmtree(part, ignore_errors=True)
        os.makedirs(part)
        path = tools.download(pkg, app["version"], arch, part)
        if path:
            break
    if path == NO_VARIANT:
        return end("no-64-bit-code", f"no file APKPure lists has code for {arch}")
    if not path:
        listed = tools.versions(pkg, arch)
        if listed is None:
            return end("download-failed", "apkeep could not ask APKPure (fetch/<package>.log has its error)")
        if not listed:
            return end("not-on-apkpure", f"APKPure lists no version for {arch}: not there, or not served to this "
                                         "address")
        if app["version"] and app["version"] not in listed:
            return end("version-gone", f"{app['version']} is not among the versions APKPure lists for {arch}: "
                                       + ", ".join(listed[:8]))
        return end("download-failed", f"no file in {len(TRY_WAITS)} tries ({arch})")
    info = tools.verify(path)
    abis = [a for a in info.get("ABIS", "").split(",") if a]
    rec.update({"arch": next((a for a in abis_wanted if a in abis), None), "bundle": not path.lower().endswith(".apk"),
                "version_name": info.get("VERSIONNAME"), "version_code": info.get("VERSIONCODE"), "abis": abis,
                "signer": info.get("SIGNER") or None, "sha256": sha256_of(path), "size": os.path.getsize(path)})
    if info["exit"] not in VERIFY_READ or not info.get("PACKAGE"):
        return end("not-verified", f"--verify-apk: exit {info['exit']}, " + (info.get("REASON") or "no package"))
    if info["PACKAGE"] != pkg:
        return end("wrong-package", f"the file is {info['PACKAGE']}")
    if info.get("VERIFIED") != "1":
        return end("not-verified", info.get("REASON") or "the signature does not verify")
    if app["version"] and info.get("VERSIONNAME") != app["version"]:
        return end("wrong-version", f"the file is {info.get('VERSIONNAME')}")
    if abis and not rec["arch"]:  # no native code at all runs anywhere
        return end("no-64-bit-code", f"asked for {arch}, the file's code is " + ",".join(abis))
    if app["signer"] and rec["signer"] != app["signer"]:
        return end("signer-changed", f"signed by {rec['signer']}")
    if app["sha256"] and rec["sha256"] != app["sha256"]:
        if not app["signer"]:
            return end("hash-changed", f"the file is {rec['sha256']}, and no signer is pinned to tell who made it")
        rec["detail"] = f"the file changed ({rec['sha256']}), same signer"
    # One name per app whatever the version: sweep.py finds it in --apks by the list's third field.
    name = pkg + os.path.splitext(path)[1].lower()
    os.makedirs(apks, exist_ok=True)
    shutil.move(path, os.path.join(apks, name))
    rec.update({"status": "fetched", "file": name})
    return rec


def pin_line(app, rec):
    """The list's line for the app with what was fetched as its pins."""
    issues = ",".join(f"#{i}" for i in app["issues"]) or "-"
    return "\t".join([app["package"], rec.get("version_name") or "-", rec.get("arch") or "-", rec.get("sha256") or "-",
                      rec.get("signer") or "-", issues, app["expect"], "pr" if app["pr"] else "-"]
                     + ([app["note"]] if app["note"] else []))


def read_state(path):
    """{package: state} of a user_apps_state.txt, or None when there is no such file or it is empty."""
    if not path or not os.path.exists(path):
        return None
    state = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            fields = line.split("#", 1)[0].split()
            if len(fields) >= 2:
                state[fields[0]] = fields[1]
    return state or None


def _signature(logs, pkg, extract):
    """The first crash signature of the app's log (its second try's, when there were two)."""
    path = os.path.join(logs, f"{pkg}.log")
    if not os.path.exists(path):
        return ""
    with open(path, encoding="utf-8", errors="replace") as f:
        return next(iter(extract(f.read())["crashes"]), "")


def section(apps, fetched, results, baseline, logs, extract):
    """(the report's lines, {package: state}) for the list's apps: `fetched` is {package: record} of the parts'
    user_apps_fetch.json, `results` the sweep's, `baseline` a read_state() or None, `extract` backlog.extract."""
    status = {r["package"]: r["status"] for r in results}
    rows, state, changed, unexpected, unpinned = [], {}, [], [], []
    counts = {"listed": len(apps), "fetched": 0, "drew": 0}
    for app in apps:
        pkg = app["package"]
        rec = fetched.get(pkg)
        issues = ", ".join(f"[#{i}]({ISSUES}{i})" for i in app["issues"])
        was = (baseline or {}).get(pkg)
        if not rec or rec["status"] != "fetched":
            why = f"{rec['status']}: {rec['detail']}" if rec else "not tried (no fetch record: a shard did not report)"
            if was:
                state[pkg] = was  # a fetch that failed says nothing of the app
            rows.append((pkg, issues, app["expect"], f"no, {why}", "", "", f"not run (baseline: {was})" if was else ""))
            continue
        counts["fetched"] += 1
        got = status.get(pkg, "not-run")
        state[pkg] = got
        counts["drew"] += got == "drew"
        what = f"yes, {rec.get('version_name') or '?'} ({rec.get('version_code') or '?'}), " + (
            rec.get("arch") or "no native code") + (
            ", bundle" if rec.get("bundle") else "") + (f"; {rec['detail']}" if rec.get("detail") else "")
        against = "" if baseline is None else "new" if not was else "same" if was == got else f"**was {was}**"
        if was and was != got:
            changed.append(f"{pkg}: {was} -> {got}")
        # "draws" and "login" both expect a first screen; "unknown" expects nothing yet.
        if (app["expect"] in ("draws", "login")) != (got == "drew") and app["expect"] != "unknown" and got != "not-run":
            unexpected.append(f"{pkg}: expected {app['expect']}, {got}")
        if not app["signer"]:
            unpinned.append(pin_line(app, rec))
        rows.append((pkg, issues, app["expect"], what, got, "" if got == "drew" else _signature(logs, pkg, extract),
                     against))
    lines = ["", "## Apps users reported", "",
             f"{counts['listed']} apps of user_apps.txt: {counts['fetched']} fetched from APKPure, {counts['drew']} "
             "drew. \"drew\" is any first screen, a login or terms screen too: the frame shows which."
             + ("" if baseline else " No baseline yet (user_apps_state.txt): nothing to compare with."), "",
             "| App | Issues | Expected | Fetched | Status | Crash signature | Against the baseline |",
             "|---|---|---|---|---|---|---|"]
    lines += ["| " + " | ".join(str(c).replace("|", "/") for c in row) + " |" for row in rows]
    for title, items in (("Changed against the baseline", changed if baseline else None),
                         ("Not as user_apps.txt expects", unexpected)):
        if items is not None:
            lines += ["", f"{title} ({len(items)}):" if items else f"{title}: none."] + [f"- {i}" for i in items]
    if unpinned:
        lines += ["", f"Not pinned ({len(unpinned)}): their lines of user_apps.txt with what this sweep fetched, to "
                      "pin them with (the signer alone keeps the newest version coming).", "", "```"]
        lines += unpinned + ["```"]
    return lines, state


def report(parts, out, results, apps_path, which, state_path, extract):
    """The section for a merged report over the list's --set `which`, or [] when no part fetched user apps; writes
    <out>/user_apps_state.txt and <out>/user_apps_fetch.json."""
    fetched = {}
    for part in parts:
        path = os.path.join(part, FETCH_JSON)
        if os.path.exists(path):
            with open(path, encoding="utf-8") as f:
                fetched.update({rec["package"]: rec for rec in json.load(f)})
    if not fetched:
        return []
    listed = read_user_apps(apps_path)
    apps, baseline = in_set(listed, which), read_state(state_path)
    lines, state = section(apps, fetched, results, baseline, os.path.join(out, "logs"), extract)
    # The apps of the list outside the set keep the state they had, as one that was not fetched.
    state = {**{a["package"]: baseline[a["package"]] for a in listed if a["package"] in (baseline or {})}, **state}
    with open(os.path.join(out, FETCH_JSON), "w", encoding="utf-8") as f:
        json.dump([fetched[p] for p in sorted(fetched)], f, indent=2)
    with open(os.path.join(out, STATE_TXT), "w", encoding="utf-8", newline="\n") as f:
        f.write("# The state of each app of user_apps.txt in the last sweep of them that was accepted (sweep.py\n"
                "# --merge): the baseline the report's \"Against the baseline\" compares with. \"package state\", the\n"
                "# state a status of the sweep (drew, blank, no-frame, crashed) or not-run. An app that was not\n"
                "# fetched keeps the state it had. Copy a sweep's user_apps_state.txt here when it is accepted.\n")
        f.writelines(f"{p} {state[p]}\n" for p in sorted(state))
    return lines


def write_fetched(records, out, apks):
    """<out>/user_apps_fetch.json and the corpus for sweep.py, <apks>/apps.txt."""
    with open(os.path.join(out, FETCH_JSON), "w", encoding="utf-8") as f:
        json.dump(records, f, indent=2)
    with open(os.path.join(apks, "apps.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("# Made by user_apps.py: the apps of user_apps.txt that were fetched, for sweep.py --apps.\n")
        f.writelines(f"{r['package']} {r.get('version_code') or 0} {r['file']}\n" for r in records
                     if r["status"] == "fetched")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--apkeep", required=True, help="apkeep (the stage's bin/tools/apkeep.exe)")
    ap.add_argument("--runtime", required=True, help="the staged runtime, for --verify-apk")
    ap.add_argument("--apks", required=True, help="where the apps go; apps.txt in it is sweep.py's --apps")
    ap.add_argument("--out", required=True, help="the sweep's report directory")
    ap.add_argument("--apps", default=os.path.join(HERE, "user_apps.txt"))
    ap.add_argument("--set", choices=SETS, default="all", help="all the list, or its lines marked pr")
    ap.add_argument("--jdk")
    ap.add_argument("--launcher", default=None)
    ap.add_argument("--only", default="")
    ap.add_argument("--shard", default="1/1", help="I/N: every Nth app from the Ith (1-based)")
    args = ap.parse_args()
    index, count = (int(n) for n in args.shard.split("/"))
    if not 1 <= index <= count:
        ap.error("--shard is I/N with 1 <= I <= N")
    only = set(filter(None, args.only.split(",")))
    apps = [a for a in in_set(read_user_apps(args.apps), args.set) if not only or a["package"] in only]
    missing = only - {a["package"] for a in apps}
    if missing:
        ap.error("not in " + args.apps + ": " + ", ".join(sorted(missing)))
    out, apks = os.path.abspath(args.out), os.path.abspath(args.apks)
    tmp, logs = os.path.join(apks, "part"), os.path.join(out, "fetch")
    for d in (out, apks, logs):
        os.makedirs(d, exist_ok=True)
    records = []
    for app in apps[index - 1::count]:
        with open(os.path.join(logs, app["package"] + ".log"), "w", encoding="utf-8") as log:
            tools = Tools(os.path.abspath(args.apkeep), os.path.abspath(args.runtime), args.jdk, args.launcher,
                          os.path.join(apks, "verify-data"), log.write)
            try:
                rec = fetch_app(app, tools, apks, tmp)
            except OSError as e:  # a full disk, a file Windows holds: this app's, not the shard's
                rec = {"package": app["package"], "status": "download-failed", "detail": str(e)}
        shutil.rmtree(tmp, ignore_errors=True)  # a file not taken would sit on the disk for the rest of the shard
        records.append(rec)
        write_fetched(records, out, apks)  # after each: a step stopped at its time limit leaves what came
        print(f"[user-apps] {app['package']}: {rec['status']}"
              + (f" {rec.get('version_name')} ({rec.get('version_code')}) {rec.get('arch')} sha256 {rec.get('sha256')}"
                 if rec["status"] == "fetched" else "") + (f": {rec['detail']}" if rec["detail"] else ""), flush=True)
    got = sum(r["status"] == "fetched" for r in records)
    print(f"[user-apps] {got} of {len(records)} fetched", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
