#!/usr/bin/env python3
"""run.py -- runs a dEQP case list (build.sh's deqp.apk) in Win.apk and counts the results.

  run.py <out dir> <deqp.apk> <case list> [--shard I/N] [--every N] [--jobs N] -- <winapk-runtime command>...

<case list> is one of Android's must-pass lists (gles2-master.txt, egl-master.txt), one case per
line. --shard runs the I-th (from 1) of N parts; --every takes one case in N, for a quick look. As
on a device a run takes a batch of cases; a case the process ends or stops in is Crash or Timeout,
and the rest of the batch runs in a new process. Writes <out>/results.txt ("<status> <case>", sorted),
<out>/summary.md and, for the cases that do not pass, their part of dEQP's log in <out>/failed.qpa.
"""
import argparse, collections, concurrent.futures, os, re, shutil, subprocess, sys, time

split = sys.argv.index("--")
runtime = sys.argv[split + 1:]
ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("out")
ap.add_argument("apk")
ap.add_argument("caselist")
ap.add_argument("--shard", default="1/1")
ap.add_argument("--every", type=int, default=1)
ap.add_argument("--jobs", type=int, default=2)
ap.add_argument("--batch", type=int, default=500)
ap.add_argument("--stall", type=int, default=120, help="seconds without a result before a run is ended")
args = ap.parse_args(sys.argv[1:split])

PACKAGE = "com.drawelements.deqp"
# What Android's must-pass runs pass (android/cts/main/mustpass.xml).
CONFIG = ("--deqp-gl-config-name=rgba8888d24s8ms0 --deqp-surface-type=window --deqp-screen-rotation=unspecified "
          "--deqp-watchdog=disable --deqp-log-images=disable --deqp-log-shader-sources=disable")
PASSING = {"Pass", "NotSupported", "QualityWarning", "CompatibilityWarning"}  # what CTS takes as passed


def host_path(path):
    """A path as the runtime takes it: itself, or Wine's Z: drive for it."""
    path = os.path.abspath(path)
    return path if os.name == "nt" else "Z:" + path.replace("/", "\\")


def read_log(path):
    """The finished cases of a .qpa as {case: (status, text)}, and the one it stops in."""
    done, running, text = {}, None, []
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("#beginTestCaseResult "):
                    running, text = line.split()[1], []
                if running:
                    text.append(line)
                if line.startswith(("#endTestCaseResult", "#terminateTestCaseResult")) and running:
                    whole = "".join(text)
                    status = re.search(r'<Result StatusCode="(\w+)"', whole)
                    done[running] = (status.group(1) if status else "Crash", whole)
                    running = None
    except FileNotFoundError:
        pass
    return done, running


def run_batch(worker, number, cases):
    data = os.path.join(args.out, f"data{worker}")
    files = os.path.join(data, "android", "sdcard", "Android", "data", PACKAGE, "files")
    os.makedirs(files, exist_ok=True)
    # Its own copy: an install links the file, and Windows does not rename one another process reads.
    apk = os.path.join(args.out, f"data{worker}.apk")
    if not os.path.exists(apk):
        shutil.copyfile(args.apk, apk)
    results, left, attempt, empty = {}, list(cases), 0, 0
    while left:
        qpa = os.path.join(files, "log.qpa")
        if os.path.exists(qpa):
            os.remove(qpa)
        device = f"/sdcard/Android/data/{PACKAGE}/files"
        with open(os.path.join(files, "cases.txt"), "w", newline="\n") as f:
            f.write("\n".join(left) + "\n")
        with open(os.path.join(files, "cmdline.txt"), "w", newline="\n") as f:
            f.write(f"deqp {CONFIG} --deqp-caselist-file={device}/cases.txt --deqp-log-filename={device}/log.qpa\n")
        log = os.path.join(args.out, "logs", f"batch{number:04}-{attempt}.log")
        with open(log, "wb") as f:
            p = subprocess.Popen(runtime + ["--apk", host_path(apk), "--data", host_path(data)], stdout=f,
                                 stderr=subprocess.STDOUT, env={**os.environ, "WINAPK_HEADLESS": "1"})
            size, since, stalled = -1, time.time(), False
            while p.poll() is None:
                time.sleep(0.2)
                now = os.path.getsize(qpa) if os.path.exists(qpa) else 0
                if now != size:
                    size, since = now, time.time()
                elif time.time() - since > args.stall:
                    stalled = True
                    p.kill()
                    p.wait()
        done, running = read_log(qpa)
        if running:
            done[running] = ("Timeout" if stalled else "Crash", f"#beginTestCaseResult {running}\n# see {log}\n")
        done = {c: r for c, r in done.items() if c in left}
        # Nothing started: once more, then the first case is charged with it, so that the rest still runs, and
        # a batch that never starts is given up.
        empty = 0 if done else empty + 1
        if empty > 1:
            done[left[0]] = ("NotRun", f"#beginTestCaseResult {left[0]}\n# see {log}\n")
            if not results:
                done = {c: ("NotRun", "") for c in left}
        results.update(done)
        left = [c for c in left if c not in done]
        attempt += 1
    return results


part, parts = map(int, args.shard.split("/"))
with open(args.caselist, encoding="utf-8") as f:
    everything = [line.strip() for line in f if line.strip().startswith("dEQP-")]
cases = everything[::args.every][part - 1::parts]
os.makedirs(os.path.join(args.out, "logs"), exist_ok=True)
batches = [cases[i:i + args.batch] for i in range(0, len(cases), args.batch)]
results, started = {}, time.time()


def worker(index):
    mine = {}
    for number in range(index, len(batches), args.jobs):
        mine.update(run_batch(index, number, batches[number]))
        print(f"[deqp] batch {number + 1} of {len(batches)} done at {time.time() - started:.0f} s", flush=True)
    return mine


with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
    for mine in pool.map(worker, range(args.jobs)):
        results.update(mine)
with open(os.path.join(args.out, "results.txt"), "w", newline="\n") as f:
    f.writelines(f"{results[c][0]} {c}\n" for c in sorted(results))
with open(os.path.join(args.out, "failed.qpa"), "w", encoding="utf-8", newline="\n") as f:
    f.writelines(results[c][1] + "\n" for c in sorted(results) if results[c][0] not in PASSING)
for index in range(args.jobs):
    shutil.rmtree(os.path.join(args.out, f"data{index}"), ignore_errors=True)
    if os.path.exists(os.path.join(args.out, f"data{index}.apk")):
        os.remove(os.path.join(args.out, f"data{index}.apk"))
count = collections.Counter(status for status, _ in results.values())
passing = sum(n for status, n in count.items() if status in PASSING)
groups = collections.Counter(".".join(c.split(".")[:4]) for c, r in results.items() if r[0] not in PASSING)
with open(os.path.join(args.out, "summary.md"), "w", encoding="utf-8", newline="\n") as f:
    f.write(f"### dEQP in Win.apk: {os.path.basename(args.caselist)}, part {args.shard}\n\n")
    f.write(f"- {passing} of {len(results)} pass as CTS counts it ({100 * passing / max(1, len(results)):.1f}%), "
            f"in {time.time() - started:.0f} s: " + ", ".join(f"{n} {s}" for s, n in count.most_common()) + "\n")
    f.writelines(f"- {n} in `{g}`\n" for g, n in groups.most_common(30))
print(open(os.path.join(args.out, "summary.md"), encoding="utf-8").read())
