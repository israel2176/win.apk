#!/usr/bin/env python3
"""Every environment variable the code reads is in windows/README.md's "Environment variables" table.

    env_table_check.py [<repository root>]

The table promises to list every WINAPK_* and MACAPK_* variable the runtime, the launcher and the
framework read (the project has no switches: what the environment carries is plumbing, a test hook
or a log, and the table is where that is checked). This collects the names the sources read and
exits 1, naming each with the place that reads it, when one is missing from the table.

A read is a string literal handed to getenv, _wgetenv, GetEnvironmentVariable, System.getenv or one
of the hosts' own wrappers of those (env_var, cds.cpp's env), in C, C++ and Java under windows/ and
runtime/java. Fetched or generated trees (third_party, a build folder) are not read, nor are the
guest programs of windows/test/guest, whose variables are what their tests of getenv, setenv and
exec set and read back. A name built
at run time, or read through a constant, is not seen: the check finds what is missing, it does not
prove the table complete.

A variable is in the table when a row names it in backticks, in either column (a value after `=`
is left out); `*` there stands for any run of name characters, as in the upstream trace and dump
families (`MACAPK_*_TRACE`).
A row for a variable nothing reads any more is reported too, without failing the check: the code
may read it in a way this does not see.
"""

import os
import re
import sys

READ = re.compile(
    r"(?:\bgetenv|\b_wgetenv|\bGetEnvironmentVariable[AW]?|\bSystem\.getenv|\benv_var|\benv)"
    r"\s*\(\s*L?\"((?:WINAPK|MACAPK)_[A-Z0-9_]+)\"")
NAME = re.compile(r"`((?:WINAPK|MACAPK)_[A-Z0-9_*]+)")
SOURCES = (".c", ".cc", ".cpp", ".h", ".inc", ".java", ".mm")
ROOTS = ("windows", os.path.join("runtime", "java"))
GUEST_PROGRAMS = os.path.join("windows", "test", "guest")
SKIP_DIRS = {"third_party", "thirdparty", "node_modules", "build", ".build", "out"}


def reads(root):
    """name -> the first "file:line" that reads it."""
    found = {}
    for top in ROOTS:
        for folder, dirs, names in os.walk(os.path.join(root, top)):
            dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS and
                             os.path.join(folder, d) != os.path.join(root, GUEST_PROGRAMS))
            for n in sorted(names):
                if not n.endswith(SOURCES):
                    continue
                path = os.path.join(folder, n)
                with open(path, encoding="utf-8", errors="replace") as f:
                    text = f.read()
                for m in READ.finditer(text):
                    where = f"{os.path.relpath(path, root).replace(os.sep, '/')}:{text.count(chr(10), 0, m.start()) + 1}"
                    found.setdefault(m.group(1), where)
    return found


def table(readme):
    """The names and patterns the table's rows carry, in the section's order."""
    names, inside = [], False
    with open(readme, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#"):
                inside = line.strip().lstrip("#").strip() == "Environment variables"
                continue
            if inside and line.startswith("|"):
                names += NAME.findall(line)
    return names


def covers(pattern, name):
    return re.fullmatch(re.escape(pattern).replace(r"\*", "[A-Z0-9_]*"), name) is not None


def main():
    root = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else
                           os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
    readme = os.path.join(root, "windows", "README.md")
    found, listed = reads(root), table(readme)
    if not found or not listed:
        # A check that finds nothing checked nothing: the sources or the table moved.
        print(f"[env-table] {len(found)} variables read, {len(listed)} names in the table: one of them was not found")
        return 1
    missing = sorted(n for n in found if not any(covers(p, n) for p in listed))
    unread = sorted(p for p in listed if "*" not in p and p not in found)
    print(f"[env-table] {len(found)} variables read, {len(listed)} names and families in the table")
    if unread:
        print("[env-table] in the table, with no read this check sees (read through a constant, set only, or gone): " +
              ", ".join(unread))
    if missing:
        print("[env-table] MISSING from windows/README.md, \"Environment variables\":")
        for n in missing:
            print(f"  {n}  ({found[n]})")
        print("[env-table] add a row saying what the code does with each, or take the read out.")
        return 1
    print("[env-table] every variable read is in the table")
    return 0


if __name__ == "__main__":
    sys.exit(main())
