#!/usr/bin/env python3
"""Classify the dumped in-memory DEX set. No external deps (pure byte scan).

Verdict logic:
  - An in-memory DEX that is NOT one of the app's own classesN.dex and that holds
    real app classes (e.g. Lcom/circuit/...;) is the Weather-XL/#229 signal:
    pairip defined the real method bodies as a runtime DEX -> capturable & injectable.
  - If the only DEX images are the app's original (stub) dexes, the bodies live in
    pairip's native VM bytecode -> the #229 approach does NOT transfer.
"""
import glob, os, re, struct, sys

def dex_checksum(b):
    # adler32 checksum field is at 0x8; use it as identity
    return struct.unpack_from("<I", b, 0x8)[0] if len(b) >= 0xc else 0

def orig_checksums(apk):
    import zipfile
    out = {}
    with zipfile.ZipFile(apk) as z:
        for n in z.namelist():
            if re.fullmatch(r"classes\d*\.dex", os.path.basename(n)):
                b = z.read(n); out[dex_checksum(b)] = (n, len(b))
    return out

TYPE_RE = re.compile(rb"L[A-Za-z0-9/_$]+;")

def scan(path):
    b = open(path, "rb").read()
    cs = dex_checksum(b)
    types = set(TYPE_RE.findall(b))
    app = sorted(t for t in types if t.startswith(b"Lcom/circuit"))
    return {
        "path": os.path.basename(path), "size": len(b), "cs": cs,
        "ntypes": len(types), "n_circuit": len(app),
        "mainactivity": b"Lcom/circuit/ui/MainActivity;" in b,
        "vmrunner": (b"VMRunner" in b) or (b"vmrunnerlogger" in b),
        "activity_oncreate": b"Landroid/app/Activity;" in b and b"onCreate" in b,
        "sample": [t.decode("latin1") for t in app[:8]],
    }

def main():
    dump_dir, apk = sys.argv[1], sys.argv[2]
    orig = orig_checksums(apk) if os.path.exists(apk) else {}
    print("original apk dexes:", {hex(k): v for k, v in orig.items()})
    rows = [scan(p) for p in sorted(glob.glob(os.path.join(dump_dir, "*.dex")))]
    new_app_dex = []
    print("\n=== dumped DEX images ===")
    for r in rows:
        is_orig = r["cs"] in orig
        tag = "ORIG" if is_orig else "NEW"
        print(f"{tag} {r['path']} size={r['size']} types={r['ntypes']} "
              f"circuit={r['n_circuit']} main={r['mainactivity']} "
              f"vmrunner={r['vmrunner']} actOnCreate={r['activity_oncreate']}")
        if r["sample"]:
            print("     circuit sample:", r["sample"])
        if (not is_orig) and r["n_circuit"] > 0:
            new_app_dex.append(r)
    print("\n=== VERDICT ===")
    if new_app_dex:
        print("IN-MEMORY APP DEX FOUND (not in the stock apk). pairip defined real")
        print("app code as a runtime DEX -> Weather-XL / #229 style: CAPTURABLE.")
        for r in new_app_dex:
            print(f"  -> {r['path']}: {r['n_circuit']} circuit classes, "
                  f"actOnCreate={r['activity_oncreate']}")
    else:
        print("NO in-memory app DEX beyond the stock (stub) dexes. The real method")
        print("bodies are NOT in any DEX -> pairip NATIVE VM bytecode. #229 does NOT")
        print("transfer; this needs pairip-VM-bytecode translation (much harder).")

if __name__ == "__main__":
    main()
