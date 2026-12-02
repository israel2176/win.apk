#!/usr/bin/env python3
# pool_cap.py -- ATTACH (not spawn) to an already-running Weather XL on redroid and run pool_capture.js.
# Late attach is deliberate: the pairip VM decodes the string pool during startup; by attaching only
# after the app is fully up, frida's ptrace never touches the decode, so the protector's anti-debug
# does not trip and the pool is already populated and stable to read. Writes every captured line to the
# output path given as argv[2] (default /tmp/pool.tsv), so the workflow can commit it.
import sys, time, frida

PKG = "com.exovoid.weather.app"
SCRIPT = sys.argv[1] if len(sys.argv) > 1 else "pool_capture.js"
OUT = sys.argv[2] if len(sys.argv) > 2 else "/tmp/pool.tsv"
WAIT = int(sys.argv[3]) if len(sys.argv) > 3 else 180
PID_ARG = int(sys.argv[4]) if len(sys.argv) > 4 and sys.argv[4].isdigit() else 0  # attach by pid (reliable)

out = open(OUT, "w", encoding="utf-8")
done = {"v": False}


def on_message(msg, data):
    if msg.get("type") == "send":
        p = msg.get("payload")
        if isinstance(p, str):
            if p.startswith("F\u0002"):
                out.write(p + "\n")
            else:
                print("[CAP]", p, flush=True)
            if p.startswith("DONE"):
                done["v"] = True
    elif msg.get("type") == "error":
        print("[JS-ERR]", msg.get("stack") or msg.get("description"), flush=True)
    else:
        print("[MSG]", msg, flush=True)


def main():
    dev = frida.get_usb_device(timeout=30)
    print("[frida] device:", dev, flush=True)
    # Attach by PID (reliable: Android truncates the process name, so get_process(package) misses). The
    # pairip license check exits the process ~3s after launch (no Play Store on redroid), so we attach
    # fast and the script installs exit hooks before then.
    pid = PID_ARG
    if not pid:
        for _ in range(300):  # fallback: match by name substring
            try:
                for p in dev.enumerate_processes():
                    if "weather" in p.name.lower() or p.name == PKG:
                        pid = p.pid
                        break
                if pid:
                    break
            except Exception:
                pass
            time.sleep(0.1)
    if not pid:
        print("[frida] FAILED: process not found", flush=True)
        sys.exit(2)
    print("[frida] attaching to pid", pid, flush=True)
    session = dev.attach(pid)
    code = open(SCRIPT, "r", encoding="utf-8").read()
    script = session.create_script(code)
    script.on("message", on_message)
    script.load()
    print("[frida] script loaded; capturing", flush=True)
    t0 = time.time()
    while time.time() - t0 < WAIT and not done["v"]:
        time.sleep(0.5)
    out.flush()
    out.close()
    print("[frida] done (%.0fs), out=%s" % (time.time() - t0, OUT), flush=True)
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
