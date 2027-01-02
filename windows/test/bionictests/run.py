#!/usr/bin/env python3
"""run.py -- runs Bionic's own tests (build.sh's bionic-tests) through the shim, one process per suite.

  run.py <out dir> <bionic-tests> <android root> -- <command that answers --exec>...

A test that fails there is run again in a process of its own, as Android's runner runs every one: some
leave a signal blocked or a handler set for the next. One that passes only alone is PASS in results.txt and
listed in <out>/alone.txt and the summary, so that state the shim leaks between tests is seen. A suite's process
that ends or hangs in a test marks that test CRASH or TIMEOUT and the rest of the suite runs in a new process. Death tests need fork() and are left out. Writes <out>/results.txt,
one "<STATE> <suite>.<test>" line per test, sorted.
"""
import concurrent.futures, os, re, subprocess, sys

out, program, root = sys.argv[1:4]
runner = sys.argv[sys.argv.index("--") + 1:]
TIMEOUT = int(os.environ.get("BIONIC_TEST_TIMEOUT", "90"))
JOBS = int(os.environ.get("BIONIC_TEST_JOBS", str(os.cpu_count() or 4)))


def run(args, timeout):
    cmd = runner + ["--exec", "--android-root", root, "--", program, "bionic-tests"] + args
    try:
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
        return p.stdout.decode("utf-8", "replace"), False
    except subprocess.TimeoutExpired as e:
        return (e.stdout or b"").decode("utf-8", "replace"), True


def list_tests():
    text, _ = run(["--gtest_list_tests"], 120)
    tests, suite = {}, None
    for line in text.splitlines():
        if re.match(r"^[A-Za-z0-9_/]+\.", line):
            suite = line.split()[0].rstrip(".")
            tests[suite] = []
        elif suite and line.startswith("  "):
            tests[suite].append(line.split()[0])
    return tests


def run_suite(suite, names):
    results, log = {}, []
    left = [f"{suite}.{n}" for n in names if not n.startswith("DISABLED_")]
    while left:
        text, timed_out = run(["--gtest_filter=" + ":".join(left), "--gtest_color=no"], TIMEOUT)
        log.append(text)
        running = None
        for line in text.splitlines():
            m = re.match(r"^\[\s+(RUN|OK|FAILED|SKIPPED)\s+\] ([^ ,]+)", line)
            if not m or m.group(2) not in left:
                continue
            if m.group(1) == "RUN":
                running = m.group(2)
            else:
                results[m.group(2)] = {"OK": "PASS", "FAILED": "FAIL", "SKIPPED": "SKIP"}[m.group(1)]
                running = None
        if running:
            results[running] = "TIMEOUT" if timed_out else "CRASH"
        before = len(left)
        left = [t for t in left if t not in results]
        if len(left) == before:  # the process ended before any test started
            for t in left:
                results[t] = "NOTRUN"
            break
    return suite, results, "\n".join(log)


os.makedirs(os.path.join(out, "logs"), exist_ok=True)
# The tests' temporary files go where a device keeps them. <android root> is a Windows path; the
# directory is made through the host's own tools when this runs elsewhere (Wine: Z:\\...).
tmp = os.path.join(root[2:].replace("\\", "/") if os.name != "nt" and root[1:2] == ":" else root, "data", "local", "tmp")
os.makedirs(tmp, exist_ok=True)
# The file many tests read. An app may not on a device (SELinux), so Win.apk makes none.
proc = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(tmp))), "proc")
os.makedirs(proc, exist_ok=True)
with open(os.path.join(proc, "version"), "w", encoding="utf-8") as f:
    f.write("Linux version 5.15.0 (winapk) #1 SMP PREEMPT\n")
tests = {s: n for s, n in list_tests().items() if "DeathTest" not in s}
if os.environ.get("BIONIC_TEST_SUITES"):  # a regular expression: only these suites (no pass.txt check)
    tests = {s: n for s, n in tests.items() if re.fullmatch(os.environ["BIONIC_TEST_SUITES"], s)}
if not tests:
    sys.exit("no tests listed")
allres = {}
with concurrent.futures.ThreadPoolExecutor(JOBS) as pool:
    for done in concurrent.futures.as_completed([pool.submit(run_suite, s, n) for s, n in tests.items()]):
        suite, results, log = done.result()
        allres.update(results)
        with open(os.path.join(out, "logs", suite.replace("/", "_") + ".log"), "w", encoding="utf-8", errors="replace") as f:
            f.write(log)
failed = [t for t in sorted(allres) if allres[t] == "FAIL"]
alone_only = []  # failed after the tests before them in their suite's process, passed in a process of their own
with concurrent.futures.ThreadPoolExecutor(JOBS) as pool:
    alone = pool.map(lambda t: run(["--gtest_filter=" + t, "--gtest_color=no"], TIMEOUT)[0], failed)
    for t, text in zip(failed, alone):
        if re.search(r"^\[\s+OK\s+\] ", text, re.M):
            allres[t] = "PASS"
            alone_only.append(t)
with open(os.path.join(out, "alone.txt"), "w", encoding="utf-8", errors="replace") as f:
    f.writelines(t + "\n" for t in alone_only)
with open(os.path.join(out, "results.txt"), "w", encoding="utf-8", errors="replace") as f:
    for t in sorted(allres):
        f.write(f"{allres[t]} {t}\n")
count = {}
for s in allres.values():
    count[s] = count.get(s, 0) + 1
passed = {t for t, s in allres.items() if s == "PASS"}
summary = [f"SUMMARY bionic tests: {len(allres)} run, " + ", ".join(f"{count[k]} {k}" for k in sorted(count))]
if alone_only:
    summary.append(f"SUMMARY bionic tests: {len(alone_only)} passed only in a process of their own (alone.txt)")
lost = []
expected = os.path.join(os.path.dirname(os.path.abspath(__file__)), "pass.txt")
if os.path.exists(expected) and not os.environ.get("BIONIC_TEST_SUITES"):
    want = {line.strip() for line in open(expected, encoding="utf-8") if line.strip() and not line.startswith("#")}
    lost = sorted(want - passed)
    summary.append(f"SUMMARY bionic tests: {len(want)} expected to pass, {len(lost)} no longer do, "
                   f"{len(passed - want)} newly pass")
    with open(os.path.join(out, "lost.txt"), "w", encoding="utf-8", errors="replace") as f:
        f.writelines(f"{allres.get(t, 'GONE')} {t}\n" for t in lost)
with open(os.path.join(out, "summary.md"), "w", encoding="utf-8", errors="replace") as f:
    f.write("### Bionic's own tests through the shim\n\n" + "\n".join("- " + l for l in summary) + "\n")
    if alone_only:
        f.write("\nPassed only in a process of their own (failed after the tests before them):\n\n"
                + "\n".join(f"- `{t}`" for t in alone_only[:100]) + "\n")
    if lost:
        f.write("\nNo longer passing:\n\n" + "\n".join(f"- `{t}` ({allres.get(t, 'GONE')})" for t in lost[:100]) + "\n")
print("\n".join(summary))
sys.exit(1 if lost else 0)
