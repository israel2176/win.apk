#!/usr/bin/env python3
# frida_cap.py -- spawn itsme under frida (so the hook is in place before the protector's
# anti-debug runs), inject capture.js, resume, and print everything the script logs. Output goes
# to stdout, which the workflow copies to the live channel.
import sys, time, frida

PKG = "be.bmid.itsme"
SCRIPT = sys.argv[1] if len(sys.argv) > 1 else "capture.js"
WAIT = int(sys.argv[2]) if len(sys.argv) > 2 else 45


def on_message(msg, data):
    if msg.get("type") == "send":
        print("[SEND]", msg.get("payload"), flush=True)
    elif msg.get("type") == "error":
        print("[ERR]", msg.get("stack") or msg.get("description"), flush=True)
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
    # Mirror the script's console.log to our stdout.
    try:
        script.set_log_handler(lambda level, text: print("[JS]", text, flush=True))
    except Exception:
        pass
    script.load()
    print("[frida] script loaded; resuming", flush=True)
    dev.resume(pid)
    t0 = time.time()
    while time.time() - t0 < WAIT:
        time.sleep(2)
    print("[frida] done waiting (%ds)" % WAIT, flush=True)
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
