#!/usr/bin/env python3
"""symbols.py -- how many of Android 14's public native symbols Win.apk has.

    symbols.py <winapk-bionic-test.exe> <dir of libc.map.txt, libm.map.txt, libdl.map.txt> [<out dir>]

libc, libm and libdl in the shim. The map files are Bionic's own (android-14.0.0_r1; build.sh puts
them beside the test program). A public symbol is one an app's x86_64 library can import: not in the
LIBC_PRIVATE, LIBC_PLATFORM and LIBC_DEPRECATED versions, and not marked for other architectures, the
platform or an APEX. winapk-bionic-test --names asks the shim and the linker for each. That says the
name is answered, not that the answer is Bionic's: run.py is for that.

    symbols.py --ndk <winapk-runtime.exe | run.log> <ndksymbols/build.sh's out dir> [<out dir>]

The NDK's other libraries (liblog, libandroid, libEGL, libvulkan, libmediandk, ...) in the runtime. The
names are the ones the NDK's own x86_64 stub libraries define at API 34 (<dir>/ndk/<lib>.txt), which
is what an app can link against. Win.apk has no export table per library: every system library is one
handle, answered by the shim and then the host's resolvers in turn (host/guest_libs.cpp,
resolve_system), and only the runtime has them all. So an app asks: <dir>/ndksymbols.apk (ndksymbols/)
dlopens each library and dlsyms each name in winapk-runtime, and logs the ones it is not given. A
run.log in place of the runtime is such a run's log, read again.

    symbols.py --ndk-lists <the NDK sysroot's usr/lib/x86_64-linux-android/34> <dir>

Writes those <lib>.txt files (ndksymbols/build.sh does).

Prints the share for each library; <out dir> gets summary.md and missing.txt. Exits 1 when a name is
missing that is not in missing.txt (ndk_missing.txt for --ndk) beside this file: a change must not
make that list longer.
"""
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ARCHES = {"arm", "arm64", "x86", "x86_64", "riscv64"}
NOT_PUBLIC = {"LIBC_PRIVATE", "LIBC_PLATFORM", "LIBC_DEPRECATED"}
# Counted from Bionic's map files, which the NDK's stubs of them are made from.
BIONIC = ("libc", "libm", "libdl")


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


def exported(path):
    """The names a 64-bit little-endian ELF library defines for others: its dynamic symbol table's."""
    data = open(path, "rb").read()
    if data[:6] != b"\x7fELF\x02\x01":
        raise ValueError(f"{path}: not a 64-bit little-endian ELF file")
    shoff, = struct.unpack_from("<Q", data, 0x28)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x3A)
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shentsize) for i in range(shnum)]
    names = set()
    for _, kind, _, _, offset, size, link, _, _, entsize in sections:
        if kind != 11 or not entsize:  # SHT_DYNSYM
            continue
        strings = sections[link][4]
        for at in range(offset, offset + size, entsize):
            name, info, _, shndx = struct.unpack_from("<IBBH", data, at)
            # Defined here, global or weak: what a library linked against this one can bind to. Not SHN_UNDEF,
            # an import, nor SHN_ABS, a symbol version's own name ("LIBLOG_M"); no section or file symbols.
            if shndx not in (0, 0xFFF1) and info >> 4 in (1, 2) and info & 15 not in (3, 4) and name:
                names.add(data[strings + name:data.index(b"\0", strings + name)].decode("ascii"))
    return names


def ndk_lists(lib_dir, out):
    """<out>/<lib>.txt for every library the NDK has stubs of in lib_dir, but Bionic's three."""
    os.makedirs(out, exist_ok=True)
    for file in sorted(os.listdir(lib_dir)):
        lib, path = file[:-3], os.path.join(lib_dir, file)
        # libc++.so there is a linker script naming libc++_shared.so, which an app brings itself.
        if not file.endswith(".so") or lib in BIONIC or open(path, "rb").read(4) != b"\x7fELF":
            continue
        names = sorted(exported(path))
        with open(os.path.join(out, lib + ".txt"), "w", encoding="utf-8", newline="\n") as f:
            f.write("".join(n + "\n" for n in names))
        print(f"{lib}: {len(names)}")
    return 0


def read_lists(lists):
    """What ndk_lists wrote: {lib: its names}."""
    return {f[:-4]: set(open(os.path.join(lists, f), encoding="utf-8").read().split())
            for f in sorted(os.listdir(lists)) if f.endswith(".txt")}


def probe_answer(log, libraries):
    """The "<lib> <name>" the probe app was not given, from its log lines; None with why when it did not end."""
    lines = [m.group(1).strip() for m in re.finditer(r"NDKSYM: (.*)", log)]
    if "END" not in lines:
        failed = [l for l in lines if l.startswith("FAILED")]
        return None, failed[0] if failed else "the probe app did not reach its end"
    missing = {l.split(" ", 1)[1] for l in lines if l.startswith("MISSING ")}
    for line in lines:
        if line.startswith("NOLIB "):  # dlopen did not know the library: none of its names is there
            lib = line.split()[1][:-3]
            missing |= {f"{lib} {n}" for n in libraries.get(lib, ())}
    asked = [int(l.split()[1]) for l in lines if l.startswith("ASKED ")]
    total = sum(len(names) for names in libraries.values())
    if asked != [total]:
        return None, f"the probe app asked for {asked} names, the lists have {total}: not the same build's"
    return missing, None


def run_probe(runtime, apk, out):
    """The probe app's run in winapk-runtime, headless: its log."""
    scratch = tempfile.mkdtemp()
    if out:
        os.makedirs(out, exist_ok=True)
    path = os.path.join(out or scratch, "run.log")
    # Into a file, as jnicts/run.sh does, not a pipe: a process the runtime started that outlives it would
    # keep a pipe open, and reading it would wait for that process.
    with open(path, "wb") as log:
        try:
            subprocess.run([runtime, "--apk", apk, "--data", os.path.join(scratch, "data")], stdout=log,
                           stderr=subprocess.STDOUT, timeout=300, env=dict(os.environ, WINAPK_HEADLESS="1"))
        except subprocess.TimeoutExpired:
            log.write(b"\n[symbols.py] stopped after 300 s\n")
    text = open(path, encoding="utf-8", errors="replace").read()
    shutil.rmtree(scratch, ignore_errors=True)  # a file of the data directory may still be open on Windows
    return text


def report(title, columns, libraries, missing, known_file, out):
    """The table, and what changed against the list a change must not make longer. Returns the exit code."""
    lines = [f"| Library | {columns[0]} | {columns[1]} | |", "|---|---:|---:|---:|"]
    for lib, names in libraries.items():
        got = len(names) - sum(1 for n in names if f"{lib} {n}" in missing)
        lines.append(f"| `{lib}` | {len(names)} | {got} | {100 * got / max(len(names), 1):.1f}% |")
    known = {l.strip() for l in open(os.path.join(HERE, known_file), encoding="utf-8")
             if l.strip() and not l.startswith("#")}
    new, found = sorted(missing - known), sorted(known - missing)
    text = f"## {title}\n\n" + "\n".join(lines) + "\n"
    if new:
        text += f"\n**{len(new)} missing that were not:** " + ", ".join(f"`{n}`" for n in new) + "\n"
    if found:
        text += f"\n{len(found)} there now, to take out of `{known_file}`: " + ", ".join(f"`{n}`" for n in found) + "\n"
    print(text)
    if out:
        os.makedirs(out, exist_ok=True)
        open(os.path.join(out, "summary.md"), "w", encoding="utf-8").write(text)
        open(os.path.join(out, "missing.txt"), "w", encoding="utf-8", newline="\n").write(
            "".join(f"{lib} {n}\n" for lib, names in libraries.items() for n in sorted(names)
                    if f"{lib} {n}" in missing))
    return 1 if new else 0


def ndk(asked, probe, out):
    libraries = read_lists(os.path.join(probe, "ndk"))
    if asked.lower().endswith(".log"):
        log = open(asked, encoding="utf-8", errors="replace").read()
    else:
        log = run_probe(asked, os.path.join(probe, "ndksymbols.apk"), out)
    missing, why = probe_answer(log, libraries)
    if missing is None:
        text = f"## The NDK's symbols in Win.apk\n\n**Not counted:** {why}.\n"
        print(text + "\n" + "\n".join(log.splitlines()[-60:]))
        if out:
            os.makedirs(out, exist_ok=True)
            open(os.path.join(out, "summary.md"), "w", encoding="utf-8").write(text)
        return 1
    return report("The NDK's symbols in Win.apk", ("The NDK's symbols (x86_64, API 34)", "In Win.apk"),
                  libraries, missing, "ndk_missing.txt", out)


def main():
    if sys.argv[1] == "--ndk-lists":
        return ndk_lists(sys.argv[2], sys.argv[3])
    if sys.argv[1] == "--ndk":
        return ndk(sys.argv[2], sys.argv[3], sys.argv[4] if len(sys.argv) > 4 else None)
    exe, maps = sys.argv[1:3]
    out = sys.argv[3] if len(sys.argv) > 3 else None
    libraries = {lib: public(os.path.join(maps, lib + ".map.txt")) for lib in BIONIC}
    with tempfile.TemporaryDirectory() as scratch:
        names = os.path.join(scratch, "names.txt")
        open(names, "w", encoding="utf-8").write("\n".join(sorted(set().union(*libraries.values()))) + "\n")
        asked = subprocess.run([exe, "--names", names], stdout=subprocess.PIPE, text=True, check=True)
    absent = set(asked.stdout.split())
    missing = {f"{lib} {n}" for lib, names in libraries.items() for n in names & absent}
    return report("Bionic's symbols in the shim", ("Public x86_64 symbols", "In the shim"), libraries, missing,
                  "missing.txt", out)


if __name__ == "__main__":
    sys.exit(main())
