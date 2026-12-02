#!/usr/bin/env python3
# Attach to the running (exit-blocked) Weather XL process and save the in-memory image of each
# app native library as <outdir>/<name>.img (ranges placed at their offset from the module base,
# gaps zero) plus index.tsv. Issue #229.
# Usage: lib_dump.py <pid> <lib_dump.js> <outdir>
import sys, os, time, frida

pid, js, outdir = int(sys.argv[1]), sys.argv[2], sys.argv[3]
os.makedirs(outdir, exist_ok=True)
images, done = {}, []
index = open(os.path.join(outdir, "index.tsv"), "w")


def on_message(msg, data):
    if msg.get("type") != "send":
        print("[JS]", msg, flush=True)
        return
    m = msg["payload"]
    if m.get("t") == "mod":
        images[m["name"]] = bytearray(m["size"])
        index.write("mod\t%s\t%s\t%d\t%s\n" % (m["name"], m["base"], m["size"], m["path"]))
    elif m.get("t") == "range" and data:
        img = images[m["name"]]
        end = m["off"] + len(data)
        if end > len(img):
            img.extend(b"\0" * (end - len(img)))
        img[m["off"]:end] = data
        index.write("range\t%s\t0x%x\t%d\t%s\n" % (m["name"], m["off"], m["size"], m["prot"]))
    elif m.get("t") == "imp":
        index.write("imp\t%s\t0x%x\t%s\t0x%x\t%s\n" % (m["name"], m["off"], m["target"], m["toff"], m["sym"]))
    elif m.get("t") == "done":
        done.append(m["n"])
    else:
        print("[lib]", m, flush=True)
    index.flush()


dev = frida.get_usb_device(timeout=30)
s = dev.attach(pid)
sc = s.create_script(open(js).read())
sc.on("message", on_message)
sc.load()
for _ in range(300):
    if done:
        break
    time.sleep(1)
for name, img in images.items():
    open(os.path.join(outdir, name + ".img"), "wb").write(img)
    print("[lib]", name, len(img), flush=True)
index.close()
print("[lib] finished", done, flush=True)
