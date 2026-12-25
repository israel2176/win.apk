#!/usr/bin/env python3
"""symbols.py -- how many of Android 14's public libc, libm and libdl functions the shim has.

    symbols.py <winapk-bionic-test.exe> <dir of libc.map.txt, libm.map.txt, libdl.map.txt> [<out dir>]

The map files are Bionic's own (android-14.0.0_r1; build.sh puts them beside the test program). A
public symbol is one an app's x86_64 library can import: not in the LIBC_PRIVATE, LIBC_PLATFORM and
LIBC_DEPRECATED versions, and not marked for other architectures, the platform or an APEX.
winapk-bionic-test --names asks the shim and the linker for each. That says the name is answered,
not that the answer is Bionic's: run.py is for that.

Prints the share for each library; <out dir> gets summary.md and missing.txt. Exits 1 when a name is
missing that is not in missing.txt beside this file: a change must not make that list longer.
"""
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ARCHES = {"arm", "arm64", "x86", "x86_64", "riscv64"}
NOT_PUBLIC = {"LIBC_PRIVATE", "LIBC_PLATFORM", "LIBC_DEPRECATED"}


def public(path):
    """The public x86_64 symbols of a map file."""
    names, version, in_global, version_tags = set(), None, False, set()
    for line in open(path, encoding="utf-8"):
        code, _, comment = line.partition("#")
        code, tags = code.strip(), set(comment.split())
        opened = re.match(r"(\w+)\s*\{", code)
        if opened:
            version, in_global, version_tags = opened.group(1), True, tags
        elif code == "global:":
            in_global = True
        elif code == "local:":
            in_global = False
        elif code.startswith("}"):
            version = None
        elif version and in_global and code.endswith(";") and version not in NOT_PUBLIC:
            tags |= version_tags
            arches = tags & ARCHES
            if (not arches or "x86_64" in arches) and not tags & {"platform-only", "apex", "systemapi"}:
                names.add(code[:-1].strip())
    return names


def main():
    exe, maps = sys.argv[1:3]
    out = sys.argv[3] if len(sys.argv) > 3 else None
    libraries = {lib: public(os.path.join(maps, lib + ".map.txt")) for lib in ("libc", "libm", "libdl")}
    with tempfile.TemporaryDirectory() as scratch:
        names = os.path.join(scratch, "names.txt")
        open(names, "w", encoding="utf-8").write("\n".join(sorted(set().union(*libraries.values()))) + "\n")
        asked = subprocess.run([exe, "--names", names], stdout=subprocess.PIPE, text=True, check=True)
    absent = set(asked.stdout.split())
    lines = ["| Library | Public x86_64 symbols | In the shim | |", "|---|---:|---:|---:|"]
    missing = []
    for lib, names in libraries.items():
        lost = sorted(names & absent)
        missing += [f"{lib} {n}" for n in lost]
        got = len(names) - len(lost)
        lines.append(f"| `{lib}` | {len(names)} | {got} | {100 * got / len(names):.1f}% |")
    known = {l.strip() for l in open(os.path.join(HERE, "missing.txt"), encoding="utf-8") if l.strip()}
    new, found = sorted(set(missing) - known), sorted(known - set(missing))
    text = "## Bionic's symbols in the shim\n\n" + "\n".join(lines) + "\n"
    if new:
        text += f"\n**{len(new)} missing that were not:** " + ", ".join(f"`{n}`" for n in new) + "\n"
    if found:
        text += f"\n{len(found)} there now, to take out of `missing.txt`: " + ", ".join(f"`{n}`" for n in found) + "\n"
    print(text)
    if out:
        os.makedirs(out, exist_ok=True)
        open(os.path.join(out, "summary.md"), "w", encoding="utf-8").write(text)
        open(os.path.join(out, "missing.txt"), "w", encoding="utf-8", newline="\n").write("\n".join(missing) + "\n")
    return 1 if new else 0


if __name__ == "__main__":
    sys.exit(main())
