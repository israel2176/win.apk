#!/usr/bin/env python3
# Spawn Weather XL under frida (NATIVE hooks only -- the Java bridge is dead on redroid x86_64), install
# block_exit.js to hang every process-exit path, resume, and stay attached so the hooks persist. Writes
# the pid to /tmp/wpid so the workflow can `am dumpheap` the (now un-killable) live process. Issue #229.
import os, sys, time, frida

PKG = os.environ.get("BE_PKG", "com.exovoid.weather.app")
SCRIPT = sys.argv[1] if len(sys.argv) > 1 else "block_exit.js"
WAIT = int(sys.argv[2]) if len(sys.argv) > 2 else 120


def on_message(msg, data):
    if msg.get("type") == "send":
        print("[BE]", msg.get("payload"), flush=True)
    elif msg.get("type") == "error":
        print("[JS-ERR]", msg.get("stack") or msg.get("description"), flush=True)


def main():
    dev = frida.get_usb_device(timeout=30)
    print("[frida] device:", dev, flush=True)
    pid = dev.spawn([PKG])
    print("[frida] spawned pid", pid, flush=True)
    open("/tmp/wpid", "w").write(str(pid))
    session = dev.attach(pid)
    script = session.create_script(open(SCRIPT, "r", encoding="utf-8").read())
    script.on("message", on_message)
    script.load()
    dev.resume(pid)
    print("[frida] resumed; exit hooks live, holding", flush=True)
    time.sleep(WAIT)
    print("[frida] done", flush=True)


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        print("[frida] FAILED:", repr(e), flush=True)
        sys.exit(1)
