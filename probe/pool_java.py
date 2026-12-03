#!/usr/bin/env python3
# Drive the frida Java-bridge pool read: spawn the pairip app, load block_exit.js (neutralize exits so the
# app stays alive and its ART threads stay runnable), let the pairip VM decode the string pool, then load
# pool_java.js to reflect every non-null static String field. Group the results per class and write them
# in the Win.apk injector format: "F\x02<class>\x02<field>\x01<b64 utf8>[\x03<field>\x01<b64>...]".
# Usage: pool_java.py <block_exit.js> <pool_java.js> <out.tsv>  (package from $BE_PKG)
import os, sys, time, base64, frida

PKG = os.environ.get("BE_PKG")
HOLD, READ, OUT = sys.argv[1], sys.argv[2], sys.argv[3]
DECODE_WAIT = int(os.environ.get("POOL_DECODE_WAIT", "9"))
READ_WAIT = int(os.environ.get("POOL_READ_WAIT", "160"))

by_class = {}   # class -> list[(field, value)]
done = {"v": False}


def on_read(msg, data):
    if msg.get("type") == "send":
        p = msg.get("payload")
        if isinstance(p, dict) and "pool" in p:
            for c, f, v in p["pool"]:
                by_class.setdefault(c, []).append((f, v))
        else:
            print("[READ]", p, flush=True)
            if isinstance(p, str) and p.startswith("DONE"):
                done["v"] = True
    elif msg.get("type") == "error":
        print("[READ-ERR]", msg.get("stack") or msg.get("description"), flush=True)


def on_hold(msg, data):
    if msg.get("type") == "send":
        print("[HOLD]", msg.get("payload"), flush=True)
    elif msg.get("type") == "error":
        print("[HOLD-ERR]", msg.get("stack") or msg.get("description"), flush=True)


def main():
    dev = frida.get_usb_device(timeout=30)
    print("[frida] device:", dev, flush=True)
    pid = dev.spawn([PKG])
    print("[frida] spawned pid", pid, flush=True)
    sess = dev.attach(pid)
    hold = sess.create_script(open(HOLD, encoding="utf-8").read())
    hold.on("message", on_hold)
    hold.load()
    dev.resume(pid)
    print("[frida] resumed; holding %ds for pool decode" % DECODE_WAIT, flush=True)
    time.sleep(DECODE_WAIT)
    rd = sess.create_script(open(READ, encoding="utf-8").read())
    rd.on("message", on_read)
    rd.load()
    t0 = time.time()
    while not done["v"] and time.time() - t0 < READ_WAIT:
        time.sleep(1)
    print("[frida] read %s after %.0fs" % ("DONE" if done["v"] else "TIMEOUT", time.time() - t0), flush=True)

    nf = 0
    with open(OUT, "w", encoding="utf-8") as o:
        for cn, items in by_class.items():
            parts = []
            for fname, s in items:
                parts.append(fname + "\x01" + base64.b64encode(s.encode("utf-8")).decode("ascii"))
                nf += 1
            o.write("F\x02" + cn + "\x02" + "\x03".join(parts) + "\n")
    print("[POOL] %d classes, %d static String fields -> %s" % (len(by_class), nf, OUT), flush=True)


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        print("[frida] FAILED:", repr(e), flush=True)
        sys.exit(1)
