#!/usr/bin/env python3
# Attach to the running (exit-blocked) Weather XL process and save every in-memory DEX to <outdir>,
# with index.tsv (file, address, size, backing file). Issue #229.
# Usage: dex_dump.py <pid> <dex_dump.js> <outdir>
import sys, os, time, hashlib, frida

pid, js, outdir = int(sys.argv[1]), sys.argv[2], sys.argv[3]
os.makedirs(outdir, exist_ok=True)
done = []
index = open(os.path.join(outdir, "index.tsv"), "w")


def on_message(msg, data):
    if msg.get("type") != "send":
        print("[JS]", msg, flush=True)
        return
    m = msg["payload"]
    if m.get("t") == "dex" and data:
        h = hashlib.sha256(data).hexdigest()[:16]
        name = "%s_%s.dex" % (m["a"], h)
        open(os.path.join(outdir, name), "wb").write(data)
        index.write("%s\t%s\t%d\t%s\t%s\n" % (name, m["a"], m["size"], m.get("file", ""), hashlib.sha256(data).hexdigest()))
        index.flush()
        print("[dex]", name, m["size"], m.get("file", ""), flush=True)
    elif m.get("t") == "done":
        done.append(m["n"])
        print("[dex] done", m["n"], flush=True)
    else:
        print("[dex]", m, flush=True)


dev = frida.get_usb_device(timeout=30)
s = dev.attach(pid)
sc = s.create_script(open(js).read())
sc.on("message", on_message)
sc.load()
for _ in range(300):
    if done:
        break
    time.sleep(1)
index.close()
print("[dex] finished", done, flush=True)
