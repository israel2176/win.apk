#!/usr/bin/env python3
"""Compatibility sweep: boot every app of the corpus headless and report what
blocks them, ranked by how many apps each problem affects.

    sweep.py --runtime <staged runtime dir> --out <report dir>
             [--jdk <dir>] [--apps apps.txt] [--apks <cache dir>]
             [--frames 60] [--timeout 180] [--launcher wine] [--only pkg,...]
             [--shard I/N] [--only-from smoke.txt] [--require-drew]
             [--screens SECONDS] [--backlog-top 25]
    sweep.py --merge <report dir>... --out <report dir> [--baseline drew.txt] [--backlog-top 25]
             [--user-apps user_apps.txt] [--user-apps-set all|pr] [--user-apps-state user_apps_state.txt]
    sweep.py --check-budget smoke_budget.txt --out <report dir>

--shard I/N runs only every Nth app starting at the Ith (1-based), so N
machines share the corpus; --merge joins their report directories (report.json,
logs, frames) into one report, as if one machine had run them all.
--only-from takes the packages to run from a file (smoke.txt), and
--require-drew makes the sweep a test: an app that does not draw is run once
more, with three times the frames (a game whose own GL thread draws its first
frame late, on a busy machine with software rendering, has the time to), its
first run's log kept as <package>.1.log; if it still does not draw the exit
code is 1.

For each app it runs winapk-runtime with WINAPK_HEADLESS=1 and a fresh data
directory, waits for --frames presented frames (or the timeout), and keeps the
log, each line led by the seconds since the start, and the last frame. apps.txt lists "package versionCode", with the APK's
file name as a third field when it is not <package>_<versionCode>.apk. Each run
gets one status:

    drew      ran its frames, and the last frame has real content
    blank     ran its frames, but the last frame is one or two colors
    no-frame  ran until the timeout without presenting a frame
    crashed   the process ended on its own before that (exit code != 0)

Each app's memory goes in the report too: the peak working set and the peak private
bytes (commit) of the runtime's process over the whole run, sampled through
GetProcessMemoryInfo on Windows, and what the runtime prints itself at the first
frame (its "startup: first frame at" line, host/cds.cpp): the seconds from the
process's start to that frame, the working set and the private bytes then (also
under Wine, whose private bytes read 0). The
install helpers and background workers the runtime starts (dex conversion, the
arm64 translation, the CDS dump) are processes of their own and not counted.

--check-budget reads a report directory's report.json and compares each app's
seconds to the first frame and private bytes at it with a budget file's
(smoke_budget.txt: "package seconds MB", '#' starts a comment): the table goes to
stdout and, under GitHub Actions, the job's summary, and the exit code is 1 when
an app is over either. An app the file has no line for is not judged; <report
dir>/budget.txt gets the file with a line added for each such app, twice its
seconds (rounded up) and 1.3 times its private bytes (rounded up to 10 MB), to
copy over the budget file once the numbers are accepted. A budget is raised by
hand, in the change that needs the room, as footprint_check.py's are.

--merge also compares with a baseline (--baseline, drew.txt beside this file:
the packages that drew in the last sweep that was accepted): the report names
the apps that no longer drew and the ones that newly did, and <report
dir>/drew.txt is the list as this sweep has it, to copy over the baseline when
the sweep is accepted. With no baseline, or an empty one, only the list is
written. It fails nothing: the sweep's machines draw a slow start or not by a
few hundred ms.

It then collects, per app, the host natives that were called while still
stubbed, the exceptions Java logged, a HotSpot crash file if there was one,
and for the app's own native code the system functions it called that the
shim does not have yet and the libraries that could not be loaded, and writes
report.json and report.md with the problems sorted by the number of apps they
appear in. That ranking is what decides what to fix next:
a fix to the framework or the host helps every app the problem shows up in.

A run ends at the app's first screen, so what only a later screen reaches is
never seen. --screens SECONDS goes on, for an app that drew: each other
activity its manifest exports (one another app may start; screens_crawl.py
reads the manifest) is started headless in the app's data directory as the
first run left it, through MACAPK_LAUNCH_ACTIVITY as `am start -n` would, for
--frames frames, until SECONDS have passed for the app. A bundle's manifest is
not read: its screens are skipped. Each screen's log is
logs/<package>.screens/<n>-<class>.log and its status (drew, blank, no-frame,
crashed, or finished: it closed itself and nothing took its place) is in the
app's "screens" in report.json; what they reached is in the backlog, not in
the tables of the first screen.

The corpus is F-Droid's. The apps users reported (user_apps.txt) are fetched from APKPure by
user_apps.py, which writes the list this then runs as --apps; --merge over such report directories
(each has a user_apps_fetch.json) adds the section "Apps users reported": per app whether it was
fetched, its status, its log's first crash signature, its issues, and its state against
--user-apps-state (user_apps_state.txt beside this file). user_apps.py has the rest.

The report ends with the backlog (backlog.py): the stubs reached, the crash
signatures and what the framework said it does not implement, read from all
the logs together and ranked by the number of apps, the first --backlog-top of
each list; backlog.json has every row. A merged report's backlog is over every
shard's logs.

Paths given to the runtime are made Windows paths with `winepath -w` when
--launcher is wine. MACAPK_JVM_OPTS from the environment is passed through
(run_app_wine.sh explains the one Wine needs).
"""

import argparse
import collections
import glob
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import threading
import time
import traceback
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import backlog  # noqa: E402
import user_apps  # noqa: E402

STUB_RE = re.compile(r"native not implemented on Windows yet, returning 0: (\S+)")
# "[W] Win.apk.ActivityHost: onCreate threw java.lang.Foo: msg -- continuing"
THREW_RE = re.compile(r"threw ([\w.$]+(?:Exception|Error))(?::\s*(.*?))?(?: -- continuing)?$")
# A bare stack-trace head: "java.lang.IllegalStateException: msg"
TRACE_RE = re.compile(r"^([a-z][\w.]*\.[A-Z][\w$]*(?:Exception|Error))(?::\s*(.*))?$")
FRAMES_RE = re.compile(r"\[win\.apk\] (\d+) frames presented")
# host/cds.cpp, at the first frame.
FIRST_FRAME_MEM_RE = re.compile(r"\[win\.apk\] startup: first frame at ([\d.]+) s; working set (\d+) MB"
                                r"(?: \(peak \d+\), private (\d+) MB)?")
# An app's own native code (host/guest_libs.cpp): a system function the shim
# does not have yet, and a library that could not be loaded at all.
GUEST_MISSING_RE = re.compile(
    r"guest (?:called a system function|uses a system variable) not implemented on Windows yet, [^:]*: (\S+)")
GUEST_LOAD_RE = re.compile(r"\[win\.apk\] cannot load (\S+?\.so): (?:cannot load \"[^\"]*\": )?(.*)$")
# The time run_app puts in front of each log line.
STAMP_RE = re.compile(r"^ *\d+\.\d{3} ", re.M)
# Boot's line when the last activity of the task finished (screens_crawl.py's TASK_EMPTY).
TASK_EMPTY = "task is empty (last activity finished)"


def read_list(path):
    """Package names, one per line, '#' starts a comment."""
    names = set()
    for line in open(path, encoding="utf-8"):
        line = line.split("#", 1)[0].strip()
        if line:
            names.add(line)
    return names


def read_apps(path, only):
    apps = []
    for line in open(path, encoding="utf-8"):
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        fields = line.split()
        pkg, version = fields[0], fields[1]
        if only and pkg not in only:
            continue
        # The file is <package>_<versionCode>.apk unless the line names it (a
        # few builds carry a commit hash in the name).
        apps.append((pkg, version, fields[2] if len(fields) > 2 else f"{pkg}_{version}.apk"))
    return apps


def fetch(pkg, version, name, cache):
    os.makedirs(cache, exist_ok=True)
    # When apps.txt names a non-default file (e.g. .zip/.apkm bundle), check
    # for it in cache before falling back to the default <pkg>_<version>.apk.
    named = os.path.join(cache, name)
    if named != os.path.join(cache, f"{pkg}_{version}.apk") and os.path.exists(named):
        return named
    path = os.path.join(cache, f"{pkg}_{version}.apk")
    if os.path.exists(path):
        return path
    for base in ("repo", "archive"):
        try:
            tmp = path + ".part"
            urllib.request.urlretrieve(f"https://f-droid.org/{base}/{name}", tmp)
            os.replace(tmp, path)
            return path
        except Exception:
            continue
    return None


def win_path(path, launcher):
    path = os.path.abspath(path)
    if launcher and os.path.basename(launcher).startswith("wine"):
        out = subprocess.run([launcher, "winepath", "-w", path], capture_output=True, text=True)
        if out.returncode == 0 and out.stdout.strip():
            return out.stdout.strip()
    return path


def bmp_colors(path, limit=16):
    """Distinct colors among a grid of samples of a 32-bit BMP, capped at limit."""
    try:
        with open(path, "rb") as f:
            data = f.read()
        offset = struct.unpack_from("<I", data, 10)[0]
        width, height = struct.unpack_from("<ii", data, 18)
        height = abs(height)
        colors = set()
        for y in range(0, height, max(1, height // 64)):
            for x in range(0, width, max(1, width // 36)):
                i = offset + (y * width + x) * 4
                colors.add(data[i:i + 3])
                if len(colors) >= limit:
                    return len(colors)
        return len(colors)
    except Exception:
        return 0


class MemoryWatch:
    """The peak working set and peak private bytes (MB) of one process while it runs, polled with
    GetProcessMemoryInfo; both are the process's own peaks, so a poll that misses the moment still
    sees it. Nothing (None) off Windows: under Wine the process is not the one Popen started."""

    def __init__(self, pid):
        self.peak_ws = self.peak_private = None
        self._stop = threading.Event()
        self._thread = None
        if sys.platform != "win32":
            return
        import ctypes
        self._ctypes = ctypes
        self._k32 = ctypes.WinDLL("kernel32")
        self._k32.OpenProcess.restype = ctypes.c_void_p
        self._h = self._k32.OpenProcess(0x1000 | 0x0010, False, pid)  # QUERY_LIMITED_INFORMATION | VM_READ
        if self._h:
            self._thread = threading.Thread(target=self._poll, daemon=True)
            self._thread.start()

    def _sample(self):
        ctypes = self._ctypes

        class Counters(ctypes.Structure):
            _fields_ = [("cb", ctypes.c_ulong), ("PageFaultCount", ctypes.c_ulong),
                        ("PeakWorkingSetSize", ctypes.c_size_t), ("WorkingSetSize", ctypes.c_size_t),
                        ("QuotaPeakPagedPoolUsage", ctypes.c_size_t), ("QuotaPagedPoolUsage", ctypes.c_size_t),
                        ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t), ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
                        ("PagefileUsage", ctypes.c_size_t), ("PeakPagefileUsage", ctypes.c_size_t)]

        c = Counters()
        c.cb = ctypes.sizeof(c)
        try:
            ok = self._k32.K32GetProcessMemoryInfo(ctypes.c_void_p(self._h), ctypes.byref(c), c.cb)
        except Exception:
            ok = False  # a number missing from the report, never a sweep that stops
        if ok:
            ws, private = round(c.PeakWorkingSetSize / 1048576), round(c.PeakPagefileUsage / 1048576)
            if ws:  # an exited process reads all zero
                self.peak_ws = max(self.peak_ws or 0, ws)
                self.peak_private = max(self.peak_private or 0, private)

    def _poll(self):
        while not self._stop.wait(0.5):
            self._sample()

    def stop(self):
        if self._thread:
            self._stop.set()
            self._thread.join()
            self._thread = None
            self._sample()
            self._k32.CloseHandle(self._ctypes.c_void_p(self._h))


def run_app(pkg, apk, args, out, frames=None, screen=None, timeout=None):
    """One headless run. screen is (n, activity class) for a run past the first (--screens): that
    activity is the one started, in the data directory the first run left, with a log of its own."""
    log_path = os.path.join(out, "logs", f"{pkg}.log")
    frame_path = os.path.join(out, "frames", f"{pkg}.bmp")
    data_dir = os.path.join(out, "data", pkg)
    if screen:
        log_path = os.path.join(out, "logs", f"{pkg}.screens", f"{screen[0]:02d}-{screen[1].rsplit('.', 1)[-1]}.log")
        frame_path = os.path.join(out, "data", f"{pkg}.screen.bmp")  # only looked at: frames/ keeps the first screen's
        os.makedirs(os.path.dirname(log_path), exist_ok=True)
        # The task the run before left (apps\<name>\task-state.parcel) would come back under this
        # activity: each screen is the root of its own task, so one that closes itself empties it.
        for kept in glob.glob(os.path.join(data_dir, "apps", "*", "task-state.parcel")):
            os.remove(kept)
    else:
        shutil.rmtree(data_dir, ignore_errors=True)
    os.makedirs(data_dir, exist_ok=True)
    exe = os.path.join(args.runtime, "bin", "winapk-runtime.exe")
    cmd = ([args.launcher] if args.launcher else []) + [
        exe, "--apk", win_path(apk, args.launcher), "--data", win_path(data_dir, args.launcher)]
    if args.jdk:
        cmd += ["--jdk", win_path(args.jdk, args.launcher)]
    env = dict(os.environ)
    env["WINAPK_HEADLESS"] = "1"
    if args.locales: env["WINAPK_LOCALES"] = args.locales  # the device's system languages, ranked
    if args.launcher: env["WINAPK_SHORT_DATA_DIR"] = "0"  # Wine's made-up 8.3 names do not find new files
    if args.launcher: env.setdefault("WINEDLLOVERRIDES", "iphlpapi=n,b")  # test/wine_iphlpapi.sh, run once before
    env["WINAPK_HEADLESS_EXIT_AFTER_FRAMES"] = str(frames or args.frames)
    env["WINAPK_HEADLESS_FRAME"] = win_path(frame_path, args.launcher)
    env.setdefault("WINEDEBUG", "-all")
    if screen: env["MACAPK_LAUNCH_ACTIVITY"] = screen[1]
    start = time.time()
    # A screen that closed itself, or whose main thread died, has nothing more to show: the reader
    # sets when to stop waiting for its frames (screens_crawl.py's rule).
    done_at = [None]
    task_empty, fatal = [False], [False]
    with open(log_path, "w", encoding="utf-8", errors="replace") as log:
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)

        # Each line gets the seconds since the start: the frame budget is a
        # time, and an app that misses it by a little (a slow first-run setup)
        # only shows where its time went with a clock beside its lines.
        def copy():
            try:
                for raw in proc.stdout:
                    line = raw.decode("utf-8", "replace")
                    log.write(f"{time.time() - start:8.3f} " + line)
                    log.flush()
                    if screen and TASK_EMPTY in line:
                        task_empty[0] = True
                        done_at[0] = time.time() + 3
                    elif screen and "FATAL EXCEPTION: main" in line and done_at[0] is None:
                        fatal[0] = True
                        done_at[0] = time.time() + 8  # long enough for the trace
            except (OSError, ValueError):
                pass  # the log was closed under a pipe something else still held

        reader = threading.Thread(target=copy, daemon=True)
        reader.start()
        memory = MemoryWatch(proc.pid)
        code, timed_out = None, False
        while True:
            try:
                code = proc.wait(timeout=0.5)
                break
            except subprocess.TimeoutExpired:
                now = time.time()
                if now - start > (timeout or args.timeout) or (done_at[0] is not None and now > done_at[0]):
                    memory.stop()  # before the kill: a killed process's counters are gone
                    proc.kill()
                    proc.wait()
                    timed_out = True
                    break
        memory.stop()
        # A process the runtime started may still hold the pipe; never wait on it.
        reader.join(timeout=10)
    if args.launcher and os.path.basename(args.launcher).startswith("wine"):
        # A killed wine leaves the JVM behind in the wineserver.
        subprocess.run(["wineserver", "-k"], capture_output=True)
    seconds = round(time.time() - start, 1)
    text = STAMP_RE.sub("", open(log_path, encoding="utf-8", errors="replace").read())
    r = analyze(pkg, text, code, timed_out, seconds, frame_path, out)
    r["peak_working_set_mb"], r["peak_private_mb"] = memory.peak_ws, memory.peak_private
    if screen:
        if r["status"] == "no-frame" and (task_empty[0] or fatal[0]):
            r["status"] = "finished" if task_empty[0] else "crashed"  # stopped here, not at the timeout
        for path in (frame_path, frame_path + ".part"):  # .part: a frame being written when the run was stopped
            if os.path.exists(path):
                os.remove(path)
    return r


def exported_activities(apk):
    """The activities of the APK another app may start, the launcher activity left out (the first
    run was it); none for a file whose manifest is not at its root (a bundle) or cannot be read."""
    import screens_crawl  # here: it imports this module
    try:
        _, activities = screens_crawl.apk_activities(apk)
    except Exception:
        return []
    return [a["class"] for a in activities if a["exported"] and a["enabled"] is not False and not a["launcher"]]


def run_screens(pkg, apk, args, out, budget, run=run_app):
    """--screens: each exported activity as a run of its own until `budget` seconds have passed; a
    screen's run gets the time that is left, at most --timeout. What report.json keeps of each."""
    screens = []
    start = time.time()
    for n, activity in enumerate(exported_activities(apk), 1):
        left = budget - (time.time() - start)
        if left < 5:
            print(f"[sweep] {pkg}: {budget} s of screens used, {activity} and what follows not started", flush=True)
            break
        r = run(pkg, apk, args, out, screen=(n, activity), timeout=min(args.timeout, left))
        print(f"[sweep] {pkg} screen {n} {activity}: {r['status']} in {r['seconds']} s", flush=True)
        screens.append({"activity": activity, **{k: r[k] for k in (
            "status", "exit_code", "seconds", "jvm_crash", "stubbed_natives", "guest_missing", "exceptions")}})
    return screens


def analyze(pkg, text, code, timed_out, seconds, frame_path, out):
    stubs = sorted(set(STUB_RE.findall(text)))
    guest_missing = sorted(set(GUEST_MISSING_RE.findall(text)))
    # Why a library failed, with the path cut to the file name; the reason is
    # what ranks (the same gap shows up in many apps).
    load_failures = sorted(set(f"{os.path.basename(lib.replace(chr(92), '/'))}: {why[:160]}"
                               for lib, why in GUEST_LOAD_RE.findall(text)))
    exceptions = collections.OrderedDict()
    for line in text.splitlines():
        line = line.strip()
        m = THREW_RE.search(line) or TRACE_RE.match(line)
        if m:
            name, msg = m.group(1), (m.group(2) or "").strip()
            exceptions.setdefault(name, msg[:200])
    frames = max([int(n) for n in FRAMES_RE.findall(text)] or [0])
    first_frame = "first frame presented" in text
    hs_err = "A fatal error has been detected by the Java Runtime Environment" in text
    first_frame_mem = FIRST_FRAME_MEM_RE.search(text)
    if frames > 0 and code == 0:
        colors = bmp_colors(frame_path)
        status = "drew" if colors > 2 else "blank"
    elif timed_out:
        status = "no-frame"
        colors = bmp_colors(frame_path) if first_frame else 0
    else:
        status = "crashed"
        colors = 0
    return {
        "package": pkg,
        "status": status,
        "exit_code": code,
        "seconds": seconds,
        "first_frame": first_frame,
        "frame_colors": colors,
        "first_frame_seconds": float(first_frame_mem.group(1)) if first_frame_mem else None,
        "first_frame_working_set_mb": int(first_frame_mem.group(2)) if first_frame_mem else None,
        "first_frame_private_mb": int(first_frame_mem.group(3)) if first_frame_mem and first_frame_mem.group(3)
        else None,
        "jvm_crash": hs_err,
        "stubbed_natives": stubs,
        "guest_missing": guest_missing,
        "guest_load_failures": load_failures,
        "exceptions": exceptions,
    }


def rank(results, key):
    counter = collections.Counter()
    sample = {}
    for r in results:
        items = r[key]
        names = items.keys() if isinstance(items, dict) else items
        for name in names:
            counter[name] += 1
            if isinstance(items, dict) and name not in sample:
                sample[name] = (r["package"], items[name])
    return counter, sample


def read_baseline(path):
    """The packages of a drew.txt, or None when there is no such file or it names none (no baseline yet)."""
    if not path or not os.path.exists(path):
        return None
    return read_list(path) or None


def baseline_sections(results, baseline):
    """The report's lines on what changed since the baseline."""
    status = {r["package"]: r["status"] for r in results}
    drew = {p for p, s in status.items() if s == "drew"}
    lost = sorted(p for p in baseline if p in status and p not in drew)
    not_run = sorted(p for p in baseline if p not in status)
    gained = sorted(drew - baseline)
    lines = ["", f"## No longer drew ({len(lost)}), against the baseline's {len(baseline)} apps", ""]
    lines += [f"- {p} ({status[p]})" for p in lost] or ["None."]
    if not_run:
        # A shard that did not report, or an app taken out of apps.txt: not a regression, and not a pass.
        lines += ["", f"In the baseline and not run ({len(not_run)}): " + ", ".join(not_run)]
    lines += ["", f"## Newly drew ({len(gained)})", ""]
    lines += [f"- {p}" for p in gained] or ["None."]
    return lines


def write_report(results, out, baseline=None, top=25, reported=()):
    with open(os.path.join(out, "report.json"), "w", encoding="utf-8") as f:
        json.dump(results, f, indent=2)
    by_status = collections.Counter(r["status"] for r in results)
    lines = ["# Win.apk compatibility sweep", ""]
    lines.append(f"{len(results)} apps: " + ", ".join(
        f"{by_status[s]} {s}" for s in ("drew", "blank", "no-frame", "crashed") if by_status[s]))
    lines += ["", "| App | Status | Seconds | First frame | Working set at first frame | Private at first frame | "
              "Peak working set | Peak private | Stubbed natives | Exceptions |",
              "|---|---|---|---:|---:|---:|---:|---:|---|---|"]

    def mb(v):
        return "" if v is None else f"{v} MB"

    def sec(v):
        return "" if v is None else f"{v:.1f} s"

    for r in sorted(results, key=lambda r: (r["status"], r["package"])):
        # .get: a report.json from before the memory columns, merged with --merge.
        lines.append(f"| {r['package']} | {r['status']}{' (JVM crash)' if r['jvm_crash'] else ''} | "
                     f"{r['seconds']} | {sec(r.get('first_frame_seconds'))} | "
                     f"{mb(r.get('first_frame_working_set_mb'))} | {mb(r.get('first_frame_private_mb'))} | "
                     f"{mb(r.get('peak_working_set_mb'))} | {mb(r.get('peak_private_mb'))} | "
                     f"{len(r['stubbed_natives'])} | {len(r['exceptions'])} |")
    screens = collections.Counter(s["status"] for r in results for s in r.get("screens", ()))
    if screens:
        lines += ["", f"Screens past the first (--screens): {sum(screens.values())} started in "
                      f"{sum(1 for r in results if r.get('screens'))} apps: "
                      + ", ".join(f"{n} {status}" for status, n in screens.most_common())
                      + ". Their logs are logs/<package>.screens/; what they reached is in the backlog."]
    peaks = [r.get("peak_working_set_mb") or r.get("first_frame_working_set_mb") for r in results]
    peaks = sorted(p for p in peaks if p)
    if peaks:
        lines += ["", f"Memory: peak working set {peaks[0]}-{peaks[-1]} MB per app, median "
                      f"{peaks[len(peaks) // 2]} MB (the runtime's own process; the working set at the first "
                      "frame where no peak was sampled)."]
    if baseline:
        lines += baseline_sections(results, baseline)
    lines += reported
    stubs, _ = rank(results, "stubbed_natives")
    lines += ["", "## Stubbed natives, by number of apps that called them", "",
              "| Apps | Native |", "|---|---|"]
    lines += [f"| {n} | `{name}` |" for name, n in stubs.most_common()]
    missing, _ = rank(results, "guest_missing")
    lines += ["", "## System functions the app's native code called, missing on Windows", "",
              "| Apps | Function |", "|---|---|"]
    lines += [f"| {n} | `{name}` |" for name, n in missing.most_common()]
    reasons = collections.Counter()
    for r in results:
        for f in set(f.split(": ", 1)[1] for f in r["guest_load_failures"]):
            reasons[f] += 1
    lines += ["", "## Native libraries that could not be loaded, by reason", "", "| Apps | Reason |", "|---|---|"]
    lines += [f"| {n} | {why.replace('|', '/')} |" for why, n in reasons.most_common()]
    exc, sample = rank(results, "exceptions")
    lines += ["", "## Exceptions, by number of apps", "", "| Apps | Exception | First seen in |", "|---|---|---|"]
    for name, n in exc.most_common():
        pkg, msg = sample[name]
        detail = f"{pkg}: {msg}" if msg else pkg
        lines.append(f"| {n} | `{name}` | {detail.replace('|', '/')} |")
    # Last, and over the logs rather than the results: it also reads what the runs' own analysis
    # does not keep (the calls counted at exit, where a crash was).
    try:
        lines += ["", backlog.write(out, top)]
    except Exception as e:  # the tables above are the report; a log the backlog cannot read must not cost them
        traceback.print_exc()
        lines += ["", f"## Backlog\n\nNot made: {type(e).__name__}: {e}"]
    with open(os.path.join(out, "report.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    return "\n".join(lines)


def merge(parts, out, baseline_path, top=25, user_list=None, user_set="all", user_state=None):
    results = []
    for part in parts:
        path = os.path.join(part, "report.json")
        if not os.path.exists(path):
            print(f"[sweep] {part}: no report.json, skipped", flush=True)
            continue
        results += json.load(open(path, encoding="utf-8"))
        for sub in ("logs", "frames"):
            src = os.path.join(part, sub)
            if os.path.isdir(src):
                shutil.copytree(src, os.path.join(out, sub), dirs_exist_ok=True)
    try:
        reported = user_apps.report(parts, out, results, user_list, user_set, user_state, backlog.extract)
    except Exception as e:  # as the backlog: the sweep's own tables must not be lost to it
        traceback.print_exc()
        reported = ["", f"## Apps users reported\n\nNot made: {type(e).__name__}: {e}"]
    print(write_report(results, out, read_baseline(baseline_path), top, reported))
    with open(os.path.join(out, "drew.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write(f"# The packages that drew in a compatibility sweep of {len(results)} apps (sweep.py --merge): the\n"
                "# baseline the next sweep's report is compared with, \"No longer drew\" and \"Newly drew\".\n"
                "# Copy a sweep's drew.txt here when the sweep is accepted.\n")
        f.writelines(p + "\n" for p in sorted(r["package"] for r in results if r["status"] == "drew"))
    return 0


# What budget.txt proposes for an app with no budget yet: CI's machines differ by more in time than in memory.
BUDGET_SECONDS_ROOM = 2.0
BUDGET_PRIVATE_ROOM = 1.3


def read_budget(path):
    """package -> (seconds to the first frame, private MB at it), and the file's lines as they are."""
    budget, lines = {}, []
    if os.path.exists(path):
        for raw in open(path, encoding="utf-8"):
            lines.append(raw.rstrip("\r\n"))
            fields = raw.split("#", 1)[0].split()
            if len(fields) >= 3:
                budget[fields[0]] = (float(fields[1]), float(fields[2]))
    return budget, lines


def check_budget(path, out):
    report = os.path.join(out, "report.json")
    if not os.path.exists(report):
        print(f"[budget] no {report}: the sweep did not get as far")
        return 1
    results = json.load(open(report, encoding="utf-8"))
    budget, kept = read_budget(path)
    rows, over, proposed = [], [], []
    for r in sorted(results, key=lambda r: r["package"]):
        pkg, seconds, private = r["package"], r.get("first_frame_seconds"), r.get("first_frame_private_mb")
        have = budget.get(pkg)

        def cell(value, limit, unit, digits):
            if value is None:
                return "", ""
            text = f"{value:.{digits}f} {unit}"
            if limit is None:
                return text, "none yet"
            return text, f"{limit:g} {unit}{' **over**' if value > limit else ''}"

        s_now, s_budget = cell(seconds, have and have[0], "s", 1)
        p_now, p_budget = cell(private, have and have[1], "MB", 0)
        rows.append(f"| {pkg} | {r['status']} | {s_now} | {s_budget} | {p_now} | {p_budget} |")
        if have and seconds is not None and seconds > have[0]:
            over.append(f"{pkg} first frame {seconds:.1f} s > {have[0]:g} s")
        if have and private is not None and private > have[1]:
            over.append(f"{pkg} private {private} MB > {have[1]:g} MB")
        # Only a run that drew has a start worth budgeting, and Wine's private bytes read 0.
        if not have and r["status"] == "drew" and seconds is not None and private:
            proposed.append(f"{pkg} {int(-(-seconds * BUDGET_SECONDS_ROOM // 1))} "
                            f"{int(-(-private * BUDGET_PRIVATE_ROOM // 10) * 10)}")
    lines = ["| App | Status | First frame | Budget | Private at first frame | Budget |", "|---|---|---:|---:|---:|---:|"]
    lines += rows
    note = ""
    if proposed:
        note = (f"{len(proposed)} app(s) have no budget yet: the report's `budget.txt` has a line for each "
                f"(x{BUDGET_SECONDS_ROOM:g} the seconds, x{BUDGET_PRIVATE_ROOM:g} the private bytes), to copy to "
                f"`{os.path.basename(path)}`.")
    print("\n".join(lines + (["", note] if note else [])))
    with open(os.path.join(out, "budget.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(kept + proposed) + "\n")
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as f:
            f.write("### Start time and memory (windows/test/compat/sweep.py --check-budget)\n\n" +
                    "\n".join(lines) + "\n\n" + (note + "\n\n" if note else ""))
    if over:
        print("\n[budget] OVER BUDGET: " + ", ".join(over) + ". Make the start faster or lighter, or raise the "
              f"budget in {path} with the reason.")
        return 1
    print("\n[budget] within budget" if budget else "\n[budget] no budget yet")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--runtime")
    ap.add_argument("--out", required=True)
    ap.add_argument("--jdk")
    ap.add_argument("--apps", default=os.path.join(HERE, "apps.txt"))
    ap.add_argument("--apks", default=None, help="APK cache (default: <out>/apks)")
    ap.add_argument("--frames", type=int, default=60)
    ap.add_argument("--timeout", type=int, default=180)
    ap.add_argument("--launcher", default=None)
    ap.add_argument("--locales", default="",
                    help="the device's system languages for every run, ranked (WINAPK_LOCALES), e.g. he-IL,en-US")
    ap.add_argument("--only", default="")
    ap.add_argument("--shard", default="1/1", help="I/N: every Nth app from the Ith (1-based)")
    ap.add_argument("--merge", nargs="+", metavar="DIR", help="join these report directories into --out")
    ap.add_argument("--baseline", default=os.path.join(HERE, "drew.txt"), metavar="FILE",
                    help="with --merge: the packages that drew in the last accepted sweep (default: drew.txt)")
    ap.add_argument("--user-apps", default=os.path.join(HERE, "user_apps.txt"), metavar="FILE",
                    help="with --merge: the list of the apps users reported (default: user_apps.txt)")
    ap.add_argument("--user-apps-set", choices=user_apps.SETS, default="all",
                    help="with --merge: the --set user_apps.py fetched")
    ap.add_argument("--user-apps-state", default=os.path.join(HERE, user_apps.STATE_TXT), metavar="FILE",
                    help="with --merge: each such app's state in the last accepted sweep (default: "
                         "user_apps_state.txt)")
    ap.add_argument("--check-budget", metavar="FILE",
                    help="compare --out's report.json with this budget file (smoke_budget.txt); exit 1 when over")
    ap.add_argument("--only-from", metavar="FILE", help="run only the packages this file lists (smoke.txt)")
    ap.add_argument("--screens", type=int, default=0, metavar="SECONDS",
                    help="for an app that drew, start each other exported activity too, for at most SECONDS per app")
    ap.add_argument("--backlog-top", type=int, default=25, metavar="N",
                    help="rows of each list of the backlog the report ends with (backlog.py)")
    ap.add_argument("--require-drew", action="store_true",
                    help="exit 1 when an app does not draw, after one more try")
    args = ap.parse_args()

    out = os.path.abspath(args.out)
    if args.merge:
        os.makedirs(out, exist_ok=True)
        return merge(args.merge, out, args.baseline, args.backlog_top, args.user_apps, args.user_apps_set,
                     args.user_apps_state)
    if args.check_budget:
        return check_budget(args.check_budget, out)
    if not args.runtime:
        ap.error("--runtime is required unless --merge or --check-budget is given")
    index, count = (int(n) for n in args.shard.split("/"))
    if not 1 <= index <= count:
        ap.error("--shard is I/N with 1 <= I <= N")
    for sub in ("logs", "frames", "data"):
        os.makedirs(os.path.join(out, sub), exist_ok=True)
    cache = args.apks or os.path.join(out, "apks")
    only = set(filter(None, args.only.split(",")))
    if args.only_from:
        only |= read_list(args.only_from)
    apps = read_apps(args.apps, only)
    missing = only - {pkg for pkg, _, _ in apps}
    if missing:
        # A smoke app that is not in the corpus would silently not run.
        ap.error("not in " + args.apps + ": " + ", ".join(sorted(missing)))
    results = []
    for pkg, version, name in apps[index - 1::count]:
        apk = fetch(pkg, version, name, cache)
        if not apk:
            print(f"[sweep] {pkg}: download failed", flush=True)
            continue
        r = run_app(pkg, apk, args, out)
        print(f"[sweep] {pkg}: {r['status']} in {r['seconds']} s, peak working set {r['peak_working_set_mb']} MB "
              f"(first frame {r['first_frame_working_set_mb']} MB), peak private {r['peak_private_mb']} MB, "
              f"{len(r['stubbed_natives'])} stubbed natives, "
              f"{len(r['exceptions'])} exceptions, {len(r['guest_missing'])} missing system functions, "
              f"{len(r['guest_load_failures'])} libraries not loaded", flush=True)
        if args.require_drew and r["status"] != "drew":
            # One more try tells a slow start on a busy machine from a break. The frames counted are the
            # window's, from its first; an app that draws into its own GL surface (a libGDX game) shows
            # nothing of its own until its GL thread has loaded and compiled its shaders, which on the
            # runners' software renderer, with the machine busy, can outlast the first budget. The second
            # try waits three times as long; an app that never draws still fails it.
            print(f"[sweep] {pkg}: {r['status']}, trying once more with {3 * args.frames} frames", flush=True)
            logs = os.path.join(out, "logs")
            os.replace(os.path.join(logs, f"{pkg}.log"), os.path.join(logs, f"{pkg}.1.log"))
            shutil.rmtree(os.path.join(out, "data", pkg), ignore_errors=True)
            r = run_app(pkg, apk, args, out, frames=3 * args.frames)
            print(f"[sweep] {pkg}: {r['status']} in {r['seconds']} s", flush=True)
        if args.screens > 0 and r["status"] == "drew":
            r["screens"] = run_screens(pkg, apk, args, out, args.screens)
        results.append(r)
        shutil.rmtree(os.path.join(out, "data", pkg), ignore_errors=True)
    print(write_report(results, out, top=args.backlog_top))
    if args.require_drew:
        failed = [f"{r['package']} ({r['status']})" for r in results if r["status"] != "drew"]
        missing = len(apps[index - 1::count]) - len(results)
        if failed or missing:
            print("[sweep] FAILED: " + ", ".join(failed + ([f"{missing} not downloaded"] if missing else [])),
                  flush=True)
            return 1
        print(f"[sweep] OK: all {len(results)} apps drew", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
