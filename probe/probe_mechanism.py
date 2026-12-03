#!/usr/bin/env python3
"""Attach to the running, pairip-initialized app and run dump_dex.js to dump every
in-memory DEX to /data/local/tmp/dexdump. Frida 16.x (attach only, no Java bridge)."""
import argparse, subprocess, sys, time

def resolve_pid(dev, pkg, serial=None):
    try:
        return dev.get_process(pkg).pid
    except Exception:
        pass
    cmd = ["adb"] + (["-s", serial] if serial else []) + ["shell", "pidof", pkg]
    out = subprocess.run(cmd, capture_output=True, text=True, timeout=5).stdout.strip()
    if out:
        return int(out.split()[0])
    raise RuntimeError("process %s not running" % pkg)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-p", "--package", required=True)
    ap.add_argument("-s", "--script", default="dump_dex.js")
    ap.add_argument("--wait", type=float, default=3.0)
    a = ap.parse_args()

    import frida
    if int(frida.__version__.split(".")[0]) >= 17:
        sys.exit("need frida 16.x")
    dev = frida.get_usb_device(timeout=10)
    pid = resolve_pid(dev, a.package, dev.id)
    print("attach pid", pid)
    sess = dev.attach(pid)
    if a.wait > 0:
        time.sleep(a.wait)
    done = {"v": False, "n": 0}

    def on_message(msg, data):
        if msg.get("type") == "send":
            p = msg["payload"]
            print("MSG", p)
            if isinstance(p, dict) and p.get("ev") == "done":
                done["v"] = True; done["n"] = p.get("dumped", 0)
        else:
            print("ERR", msg)

    script = sess.create_script(open(a.script).read())
    script.on("message", on_message)
    script.load()
    t = time.time()
    while time.time() - t < 180 and not done["v"]:
        time.sleep(0.5)
    sess.detach()
    print("DUMPED", done["n"])
    sys.exit(0 if done["v"] else 2)

if __name__ == "__main__":
    main()
