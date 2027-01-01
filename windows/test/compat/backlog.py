#!/usr/bin/env python3
"""The sweep's backlog: what the logs of every app say is missing or broken,
ranked by the number of apps it shows in.

    backlog.py <report dir> [--top 25]

The sweep's report (sweep.py) ranks what each run's own analysis found. This
reads the logs again, all of them together -- <report dir>/logs/<package>.log,
a first try kept as <package>.1.log, and the screens past the first of
sweep.py --screens, <package>.screens/*.log -- and makes three lists:

    stubs            what the app reached that Windows has no implementation
                     of: the first-call lines ("not implemented on Windows
                     yet") and the counts of the summary a run prints at exit
                     (host/stub_hits.h), and the names of "stubbed imports"
                     lines, which a library was bound to without calling yet.
                     Ranked by the apps that called a stub, then by the apps
                     that only import it, then by calls.
    crashes          one signature per way a run broke. Java: the innermost
                     cause of an uncaught exception (FATAL EXCEPTION) or of a
                     lifecycle callback that threw, with the first framework
                     frame of its stack (android.*, com.macapk.*, ...), so
                     the same break in two apps is one line; "(app code)"
                     where no frame is the framework's. Native: the fault and
                     the library it was in, from the runtime's "crash:" lines
                     (host/crash_report.cpp), an abort's first frames and
                     HotSpot's fatal error header.
    not implemented  what the framework itself said it does not do: an
                     UnsupportedOperationException (or a message that says
                     "not implemented", "not supported") thrown from the
                     framework's code, and log lines that say so.

An app counts once per line however many of its runs show it. Writes
backlog.json (every row) and backlog.md (the first --top of each list), which
sweep.py puts at the end of report.md, and so in the job's summary.
"""

import argparse
import collections
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

# The time sweep.py puts in front of each log line.
STAMP_RE = re.compile(r"^ *\d+\.\d{3} ")
# host/host_natives.cpp and host/guest_libs.cpp, at a stub's first call.
NATIVE_STUB_RE = re.compile(r"native not implemented on Windows yet, returning 0: (\S+)")
GUEST_STUB_RE = re.compile(
    r"guest (?:called a system function|uses a system variable) not implemented on Windows yet, [^:]*: (\S+)")
# host/stub_hits.h, at exit: "[win.apk]   12x native method <name>".
SUMMARY_RE = re.compile(r"^\[win\.apk\]\s+(\d+)x (native method|system function) (\S+)")
# "[win.apk] stubbed imports: libfoo.so: a, b, c", the names on the line or one per line after it
# ("[win.apk]   <name>"), a count and the library wherever the line has them.
IMPORTS_RE = re.compile(r"^\[win\.apk\] stubbed imports\b(.*)$")
IMPORT_ITEM_RE = re.compile(r"^\[win\.apk\]\s{2,}(?:\d+x )?([A-Za-z_][\w$.@]*)$")
IMPORT_NAME_RE = re.compile(r"^[A-Za-z_][\w$.@]*$")

# host/crash_report.cpp. "<lib>+0x<offset>" is where; "?" when no module holds the address.
FAULT_RE = re.compile(r"^\[win\.apk\] crash: (?:unhandled )?([a-z][a-z -]*?)(?: \(0x[0-9a-f]+\))?"
                      r"(?: (?:reading|writing|executing) 0x[0-9a-f]+)? at (\S+)")
FATAL_RE = re.compile(r"^\[win\.apk\] crash: (.*?)(?:, after ([a-z][a-z -]*?) at (\S+).*?)?; the process ends$")
ABORT_RE = re.compile(r"^\[win\.apk\] abort\(\):")
ABORT_FRAME_RE = re.compile(r"^\[win\.apk\]\s+#\d+ (\S+)")
# HotSpot's own report: "#  EXCEPTION_ACCESS_VIOLATION (0xc0000005) at pc=...", "# C  [libfoo.so+0x1234]".
HS_ERROR_RE = re.compile(r"^#\s+(EXCEPTION_\w+|SIG[A-Z]+|Internal Error|Out of Memory Error)\b")
HS_FRAME_RE = re.compile(r"^# [A-Za-z]\s+\[([^\]+]+)")

THREW_RE = re.compile(r"threw ([\w.$]+)(?::\s*(.*?))?(?: -- continuing)?$")
UNSUPPORTED_EXC = ("UnsupportedOperationException", "NotImplementedError")
UNSUPPORTED_WORDS = re.compile(r"\bnot (?:yet )?(?:implemented|supported)\b|\bunimplemented\b|\bunsupported\b", re.I)
# A log line that says so itself, outside a stack trace.
UNSUPPORTED_LINE = re.compile(r"\bnot (?:yet )?implemented\b|\bunimplemented\b|UnsupportedOperationException", re.I)
# What differs between two runs of the same line: addresses, identity hash codes.
VOLATILE = [(re.compile(r"0x[0-9a-fA-F]+"), "0x#"), (re.compile(r"@[0-9a-f]{5,8}\b"), "@#")]


def _crawl():
    # Not at import: screens_crawl imports sweep, which imports this.
    sys.path.insert(0, HERE)
    import screens_crawl
    return screens_crawl


def _plain(text):
    for pattern, to in VOLATILE:
        text = pattern.sub(to, text)
    return text.strip()[:200]


def _module(where):
    """'libfoo.so' of 'libfoo.so+0x1234 (sym+0x8)'."""
    return where.split("+", 1)[0].rstrip(",;") or "?"


def extract(text):
    """What one run's log says: {"stubs": {name: [kind, calls]}, "imports": {name}, "crashes": {signature: line},
    "not_implemented": {message: line}}. calls is 0 for a stub only named by its first-call line."""
    crawl = _crawl()
    lines = [STAMP_RE.sub("", line) for line in text.splitlines()]
    stubs, imports = {}, set()
    crashes, unsupported = collections.OrderedDict(), collections.OrderedDict()
    listing = False  # inside a "stubbed imports" list, one name per line
    hs_error = None
    for i, raw in enumerate(lines):
        line = raw.strip()
        m = IMPORT_ITEM_RE.match(line) if listing else None
        if m:
            imports.add(m.group(1))
            continue
        listing = False
        m = IMPORTS_RE.match(line)
        if m:
            rest = re.sub(r"\.\.\. and \d+ more", "", m.group(1))
            names = [n for n in re.split(r"[,\s]+", rest.rsplit(":", 1)[-1]) if n] if ":" in rest else []
            names = [n for n in names if IMPORT_NAME_RE.match(n) and not n.endswith(".so")]
            imports.update(names)
            listing = not names
            continue
        m = SUMMARY_RE.match(line)
        if m:
            kind, calls = stubs.get(m.group(3), (m.group(2), 0))
            stubs[m.group(3)] = (m.group(2), max(calls, int(m.group(1))))
            continue
        m = NATIVE_STUB_RE.search(line)
        if m:
            stubs.setdefault(m.group(1), ("native method", 0))
            continue
        m = GUEST_STUB_RE.search(line)
        if m:
            stubs.setdefault(m.group(1), ("system function", 0))
            continue
        m = FAULT_RE.match(line)
        if m:
            crashes.setdefault(f"{m.group(1)} in {_module(m.group(2))}", line)
            continue
        m = FATAL_RE.match(line)
        if m:
            # "<who>, after <fault> at <where>": the fault has its own line above; alone, who ended the process.
            if not m.group(2):
                crashes.setdefault(_plain(m.group(1)), line)
            continue
        if ABORT_RE.match(line):
            frames = []
            for after in lines[i + 1:i + 33]:
                fm = ABORT_FRAME_RE.match(after.strip())
                if not fm:
                    break
                frames.append(_module(fm.group(1)))
            # The first frames are the runtime's own handler; the app's library is who called abort().
            who = next((f for f in frames if f.endswith(".so")), frames[0] if frames else "?")
            crashes.setdefault(f"abort() in {who}", line)
            continue
        m = HS_ERROR_RE.match(line)
        if m:
            hs_error = m.group(1)
            frame = next((fm.group(1) for fm in map(HS_FRAME_RE.match, (l.strip() for l in lines[i + 1:i + 12]))
                          if fm), None)
            crashes.setdefault(f"{hs_error} in {frame or '?'} (HotSpot)", line)
            continue
        m = THREW_RE.search(line)
        if m and m.group(1).endswith(UNSUPPORTED_EXC):
            # With a stack under it the trace below names it, with where it was thrown.
            if not (i + 1 < len(lines) and crawl.AT_RE.match(lines[i + 1])) and not (
                    i + 2 < len(lines) and crawl.AT_RE.match(lines[i + 2])):
                unsupported.setdefault(_plain(f"{m.group(1)}: {m.group(2) or ''}".rstrip(": ")), line)
            continue
        # The stubs' own lines are the first list, the summary's heading among them.
        if (UNSUPPORTED_LINE.search(line) and "not implemented on Windows yet" not in line
                and not crawl.AT_RE.match(raw)):
            head = crawl.HEAD_RE.match(crawl.PREFIX_RE.sub("", line))
            if not (head and crawl.is_exception_name(head.group(1))):
                unsupported.setdefault(_plain(line), line)
    for t in crawl.parse_traces(lines):
        root = t["blocks"][-1]
        frames = root["frames"] or t["blocks"][0]["frames"]
        framework = next((f for f in frames if f.startswith(crawl.FRAMEWORK)), None)
        head = f"{root['exception']}: {root['message']}".rstrip(": ")
        if t["fatal"] or t["lifecycle"]:
            crashes.setdefault(f"{root['exception']} at {framework or '(app code)'}", _plain(head))
        # Thrown by the framework: an app's own unsupported operation (an immutable list) is the app's.
        origin = next((f for f in frames if not f.startswith(crawl.NEUTRAL)), None)
        if origin and origin.startswith(crawl.FRAMEWORK) and (
                root["exception"].endswith(UNSUPPORTED_EXC) or UNSUPPORTED_WORDS.search(root["message"])):
            unsupported.setdefault(f"{_plain(head)} at {origin}", _plain(head))
    return {"stubs": stubs, "imports": imports, "crashes": crashes, "not_implemented": unsupported}


def collect(logs):
    """{package: [log paths]} of a report's logs directory."""
    apps = collections.defaultdict(list)
    for name in sorted(os.listdir(logs)) if os.path.isdir(logs) else []:
        path = os.path.join(logs, name)
        if os.path.isdir(path) and name.endswith(".screens"):
            apps[name[:-8]] += [os.path.join(path, f) for f in sorted(os.listdir(path)) if f.endswith(".log")]
        elif name.endswith(".log"):
            pkg = name[:-4]
            apps[pkg[:-2] if pkg.endswith(".1") else pkg].append(path)  # <package>.1.log: the first of two tries
    return dict(apps)


def aggregate(apps, read=None):
    """The three ranked lists over {package: [log paths]}; read(path) gives a log's text."""
    if not read:
        def read(path):
            with open(path, encoding="utf-8", errors="replace") as f:
                return f.read()
    stubs, crashes, unsupported = {}, {}, {}
    logs = 0
    for pkg in sorted(apps):
        called, imported = {}, set()
        seen = {"crashes": {}, "not_implemented": {}}
        for path in apps[pkg]:
            logs += 1
            found = extract(read(path))
            for name, (kind, calls) in found["stubs"].items():
                # Each run counts its own calls; a run that was killed has only the first-call line.
                called[name] = (kind, called.get(name, (kind, 0))[1] + max(calls, 1))
            imported |= found["imports"]
            for key in seen:
                for sig, line in found[key].items():
                    seen[key].setdefault(sig, (os.path.basename(path), line))
        for name, (kind, calls) in called.items():
            row = stubs.setdefault(name, {"kind": kind, "name": name, "apps": [], "imported_by": [], "calls": 0})
            row["apps"].append(pkg)
            row["calls"] += calls
        for name in imported - set(called):
            row = stubs.setdefault(name, {"kind": "system function", "name": name, "apps": [], "imported_by": [],
                                          "calls": 0})
            row["imported_by"].append(pkg)
        for key, table in (("crashes", crashes), ("not_implemented", unsupported)):
            for sig, (log, line) in seen[key].items():
                row = table.setdefault(sig, {"signature": sig, "apps": [], "example": {"app": pkg, "log": log,
                                                                                    "line": line}})
                row["apps"].append(pkg)

    def ranked(rows, name):
        return sorted(rows, key=lambda r: (-len(r["apps"]), -len(r.get("imported_by", ())), -r.get("calls", 0),
                                           r[name]))

    return {"apps": len(apps), "logs": logs, "stubs": ranked(stubs.values(), "name"),
            "crashes": ranked(crashes.values(), "signature"),
            "not_implemented": ranked(unsupported.values(), "signature")}


def _cell(text):
    return text.replace("|", "/").replace("`", "'")


def markdown(backlog, top=25):
    """The first `top` rows of each list, as the section report.md ends with."""
    lines = ["## Backlog", "",
             f"What {backlog['logs']} logs of {backlog['apps']} apps say is missing or broken, by the number of apps "
             f"(the first {top} of each list; backlog.json has every row)."]

    def names(apps):
        return ", ".join(apps[:3]) + (f" and {len(apps) - 3} more" if len(apps) > 3 else "")

    lines += ["", "### Stubs reached", "", "| Apps that called it | Apps that only import it | Calls | Kind | Name |",
              "|---:|---:|---:|---|---|"]
    lines += [f"| {len(r['apps'])} | {len(r['imported_by'])} | {r['calls'] or ''} | {r['kind']} | "
              f"`{_cell(r['name'])}` |" for r in backlog["stubs"][:top]]
    for title, key in (("Crash signatures", "crashes"), ("Not implemented, as the framework says itself",
                                                           "not_implemented")):
        lines += ["", f"### {title}", "", "| Apps | Signature | In | Example |", "|---:|---|---|---|"]
        lines += [f"| {len(r['apps'])} | `{_cell(r['signature'])}` | {names(r['apps'])} | "
                  f"{_cell(r['example']['line'])} ({r['example']['log']}) |" for r in backlog[key][:top]]
    return "\n".join(lines)


def write(out, top=25):
    """backlog.json and backlog.md of the report directory `out`, from its logs; the markdown."""
    backlog = aggregate(collect(os.path.join(out, "logs")))
    with open(os.path.join(out, "backlog.json"), "w", encoding="utf-8") as f:
        json.dump(backlog, f, indent=2)
    text = markdown(backlog, top)
    with open(os.path.join(out, "backlog.md"), "w", encoding="utf-8") as f:
        f.write(text + "\n")
    return text


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("out", help="a sweep's report directory (its logs/ is read)")
    ap.add_argument("--top", type=int, default=25, help="rows of each list in backlog.md")
    args = ap.parse_args()
    print(write(os.path.abspath(args.out), args.top))
    return 0


if __name__ == "__main__":
    sys.exit(main())
