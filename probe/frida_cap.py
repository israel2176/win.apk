#!/usr/bin/env python3
# frida_cap.py -- spawn itsme under frida (inject before the protector's anti-debug), then READ its
# memory via RPC (no code hooks) and scan for the 21-byte window whose polynomial hash equals the
# protector's target 0x12c87c2e. The app lives ~2-7s on redroid (passes integrity, then
# RootedDeviceError kills it), so we read libb714 and the writable ranges as fast as we can.
import sys, time, frida

PKG = "be.bmid.itsme"
SCRIPT = sys.argv[1] if len(sys.argv) > 1 else "capture.js"

K = 0x1003F; START = 0x9E77E; TARGET = 0x12C87C2E; MASK = 0xFFFFFFFF
k21 = 1
for _ in range(21):
    k21 = (k21 * K) & MASK
WANT = (TARGET - (START * k21)) & MASK  # rolling hash h of a 21-byte window must equal WANT


def scan(buf, base):
    """Yield (offset, 21-byte value) for each window whose hash matches."""
    n = len(buf)
    if n < 21:
        return
    h = 0
    for i in range(21):
        h = (h * K + buf[i]) & MASK
    i = 0
    while True:
        if h == WANT:
            yield (i, bytes(buf[i:i + 21]))
        if i + 21 >= n:
            break
        h = (h * K + buf[i + 21] - buf[i] * k21) & MASK
        i += 1


def main():
    dev = frida.get_usb_device(timeout=30)
    print("[frida] device:", dev, flush=True)
    code = open(SCRIPT, "r", encoding="utf-8").read()
    pid = dev.spawn([PKG])
    print("[frida] spawned", PKG, "pid", pid, flush=True)
    session = dev.attach(pid)
    script = session.create_script(code)
    script.on("message", lambda m, d: print("[JS-ERR]", m.get("stack") or m, flush=True)
              if m.get("type") == "error" else None)
    script.load()
    rpc = script.exports_sync
    dev.resume(pid)
    print("[frida] resumed; polling for libb714 ...", flush=True)

    lib = None
    t0 = time.time()
    while time.time() - t0 < 12:
        try:
            lib = rpc.findlib("libb714.so")
        except Exception as e:
            print("[frida] findlib err (app gone?):", e, flush=True)
            break
        if lib:
            break
        time.sleep(0.1)
    if not lib:
        print("[frida] libb714 never appeared", flush=True)
        return
    print("[frida] libb714 base=%s size=%d (after %.1fs)" % (lib["base"], lib["size"], time.time() - t0), flush=True)

    hits = 0

    def read_and_scan(base_s, size, tag):
        nonlocal hits
        base = int(base_s, 16)
        off = 0
        CH = 1 << 20
        while off < size:
            n = min(CH, size - off)
            try:
                data = rpc.readmem(hex(base + off), n)
            except Exception as e:
                print("[frida] read err %s@%x: %s" % (tag, base + off, e), flush=True)
                return
            if data:
                for (i, val) in scan(data, base + off):
                    hits += 1
                    at = base + off + i
                    print("[CAP] ##### FOUND #%d (%s) at 0x%x" % (hits, tag, at), flush=True)
                    print("[CAP] VALUE(21)= " + val.hex(" "), flush=True)
                    try:
                        d = rpc.describe(hex(at))
                        print("[CAP] where:", d, flush=True)
                        ctxp = rpc.readmem(hex(at - 48), 48 + 21 + 96)
                        if ctxp:
                            print("[CAP] CTX(value at +48)= " + bytes(ctxp).hex(" "), flush=True)
                    except Exception:
                        pass
            off += n - 20  # overlap so a window across chunk boundary is not missed

    # The value is a transient STACK value (not in libb714's static image), and the app lives only a
    # few seconds. So sweep the stack-sized writable ranges first, repeatedly, as fast as we can --
    # catch the window while the integrity scan is on a thread's stack. Then libb714 / big ranges.
    def stack_ranges():
        try:
            rs = rpc.ranges("rw-")
        except Exception:
            return None  # app gone
        # thread stacks are rw anonymous, ~64 KiB .. 16 MiB; skip the big heaps for speed
        return [r for r in rs if 0x10000 <= r["size"] <= 16 * 1024 * 1024]

    sweeps = 0
    t_start = time.time()
    while time.time() - t_start < 8 and hits == 0:
        rs = stack_ranges()
        if rs is None:
            print("[frida] app gone after %d sweeps" % sweeps, flush=True)
            break
        sweeps += 1
        for r in rs:
            read_and_scan(r["base"], r["size"], "stack")
            if hits:
                break
        if sweeps == 1:
            print("[frida] stack sweep: %d ranges" % len(rs), flush=True)
    print("[frida] stack sweeps=%d hits=%d" % (sweeps, hits), flush=True)
    # If still nothing, scan libb714 and the big ranges once (in case it is persistent somewhere).
    if hits == 0:
        read_and_scan(lib["base"], lib["size"], "libb714")
        try:
            big = sorted(rpc.ranges("rw-"), key=lambda r: r["size"])
        except Exception:
            big = []
        budget = 150 * 1024 * 1024
        for r in big:
            if budget <= 0:
                break
            read_and_scan(r["base"], r["size"], "rw-big")
            budget -= r["size"]
    print("[frida] scan done, total hits=%d" % hits, flush=True)


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        print("[frida] FAILED:", repr(e), flush=True)
        sys.exit(1)
