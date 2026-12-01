#!/usr/bin/env python3
# frida_cap.py -- spawn itsme under frida, inject capture.js (which arms a HARDWARE breakpoint at
# the integrity-scan match), resume, and print every message the script sends. Hardware breakpoints
# do not modify code, so the protector's self-integrity check does not trip; when the breakpoint
# fires the process is paused, so the transient stack value is stable to read before the app is
# killed (~2s on redroid).
import sys, time, frida

PKG = "be.bmid.itsme"
SCRIPT = sys.argv[1] if len(sys.argv) > 1 else "capture.js"
WAIT = int(sys.argv[2]) if len(sys.argv) > 2 else 20


def on_message(msg, data):
    if msg.get("type") == "send":
        print("[CAP]", msg.get("payload"), flush=True)
    elif msg.get("type") == "error":
        print("[JS-ERR]", msg.get("stack") or msg.get("description"), flush=True)
    else:
        print("[MSG]", msg, flush=True)


def main():
    dev = frida.get_usb_device(timeout=30)
    print("[frida] device:", dev, flush=True)
    code = open(SCRIPT, "r", encoding="utf-8").read()
    pid = dev.spawn([PKG])
    print("[frida] spawned", PKG, "pid", pid, flush=True)
    session = dev.attach(pid)
    script = session.create_script(code)
    script.on("message", on_message)
    script.load()
    dev.resume(pid)
    print("[frida] resumed", flush=True)
    t0 = time.time()
    while time.time() - t0 < WAIT:
        time.sleep(0.5)
    print("[frida] done (%ds)" % WAIT, flush=True)
    try:
        session.detach()
    except Exception:
        pass


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        print("[frida] FAILED:", repr(e), flush=True)
        sys.exit(1)
