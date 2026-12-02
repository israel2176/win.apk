#!/usr/bin/env python3
# Issue #229, second capture: pairip's startup VM also sets static java.lang.reflect.Method "registry"
# fields that protected methods invoke (e.g. MainActivity.onCreate -> Cen.JtEj.eWrqonjBe). Win.apk
# cannot run that program, so it must know each field's TARGET. From an `am dumpheap` HPROF this emits,
# per non-null static Method/Constructor field:
#   M <holder> <field> <kind> <declaringClass> <dexMethodIndex> <accessFlags> <loaderClass> <loaderId>
# one line per class loader with its class count
#   L <loaderClass> <loaderId> <n> classes
# and every class defined by a loader other than the boot loader and the biggest (the app's) loader
#   C <className> <loaderClass> <loaderId>
# (the loader shows whether a target lives in the APK's dex or in a dex the VM defined at runtime).
# Usage: hprof_methods.py <in.hprof> <out.tsv>
import sys, struct

TY_OBJECT, TY_BOOL, TY_CHAR, TY_FLOAT, TY_DOUBLE, TY_BYTE, TY_SHORT, TY_INT, TY_LONG = 2, 4, 5, 6, 7, 8, 9, 10, 11


def main():
    data = open(sys.argv[1], "rb").read()
    z = data.index(b"\x00")
    p = z + 1
    (idsize,) = struct.unpack_from(">I", data, p)
    p += 12
    n = len(data)
    idfmt = ">Q" if idsize == 8 else ">I"

    def rid(off):
        return struct.unpack_from(idfmt, data, off)[0], off + idsize

    tysize = {TY_OBJECT: idsize, TY_BOOL: 1, TY_CHAR: 2, TY_FLOAT: 4, TY_DOUBLE: 8,
              TY_BYTE: 1, TY_SHORT: 2, TY_INT: 4, TY_LONG: 8}
    strings, class_name_id, super_of, loader_of, instfields = {}, {}, {}, {}, {}
    static_obj = []
    all_inst = {}

    def heap_dump(off, end):
        while off < end:
            sub = data[off]
            off += 1
            if sub == 0xFF:
                _, off = rid(off)
            elif sub == 0x01:
                _, off = rid(off)
                _, off = rid(off)
            elif sub in (0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f, 0x90):
                _, off = rid(off)
                off += {0x02: 8, 0x03: 8, 0x04: 4, 0x06: 4, 0x08: 8, 0x8e: 8}.get(sub, 0)
            elif sub == 0xFE:
                off += 4
                _, off = rid(off)
            elif sub == 0x20:
                cid, off = rid(off)
                off += 4
                sup, off = rid(off)
                ldr, off = rid(off)
                super_of[cid] = sup
                loader_of[cid] = ldr
                for _ in range(4):
                    _, off = rid(off)
                off += 4
                (cp,) = struct.unpack_from(">H", data, off)
                off += 2
                for _ in range(cp):
                    off += 2
                    t = data[off]
                    off += 1
                    off += tysize.get(t, idsize)
                (ns,) = struct.unpack_from(">H", data, off)
                off += 2
                for _ in range(ns):
                    nameid, off = rid(off)
                    t = data[off]
                    off += 1
                    if t == TY_OBJECT:
                        v, off = rid(off)
                        if v:
                            static_obj.append((cid, strings.get(nameid, "?"), v))
                    else:
                        off += tysize.get(t, idsize)
                (ni,) = struct.unpack_from(">H", data, off)
                off += 2
                fl = []
                for _ in range(ni):
                    nameid, off = rid(off)
                    t = data[off]
                    off += 1
                    fl.append((strings.get(nameid, "?"), t))
                instfields[cid] = fl
            elif sub == 0x21:
                oid, off = rid(off)
                off += 4
                cid, off = rid(off)
                (nb,) = struct.unpack_from(">I", data, off)
                off += 4
                all_inst[oid] = (cid, off, nb)
                off += nb
            elif sub == 0x22:
                _, off = rid(off)
                off += 4
                (cnt,) = struct.unpack_from(">I", data, off)
                off += 4
                _, off = rid(off)
                off += cnt * idsize
            elif sub == 0x23:
                _, off = rid(off)
                off += 4
                (cnt,) = struct.unpack_from(">I", data, off)
                off += 4
                t = data[off]
                off += 1
                off += cnt * tysize.get(t, 1)
            else:
                raise RuntimeError("unknown heap subrecord 0x%02x at %d" % (sub, off - 1))

    while p < n:
        tag = data[p]
        p += 5
        (ln,) = struct.unpack_from(">I", data, p)
        p += 4
        body = p
        if tag == 0x01:
            sid, q = rid(body)
            strings[sid] = data[q:body + ln].decode("utf-8", "replace")
        elif tag == 0x02:
            q = body + 4
            cid, q = rid(q)
            q += 4
            nid, q = rid(q)
            class_name_id[cid] = nid
        elif tag in (0x0C, 0x1C):
            heap_dump(body, body + ln)
        p = body + ln

    def cname(cid):
        nid = class_name_id.get(cid)
        return strings.get(nid, "") if nid else ""

    def fields_of(oid):
        """All instance field values of an object, walking its class chain (this class first)."""
        cid, off, nb = all_inst[oid]
        out = {}
        c = cid
        while c:
            for fname, t in instfields.get(c, []):
                sz = tysize.get(t, idsize)
                raw = data[off:off + sz]
                if t == TY_OBJECT:
                    v = struct.unpack(idfmt, raw)[0]
                elif t == TY_INT:
                    v = struct.unpack(">i", raw)[0]
                elif t == TY_LONG:
                    v = struct.unpack(">q", raw)[0]
                elif t in (TY_BOOL, TY_BYTE):
                    v = raw[0]
                elif t in (TY_CHAR, TY_SHORT):
                    v = struct.unpack(">H", raw)[0]
                else:
                    v = raw.hex()
                out.setdefault(fname, v)
                off += sz
            c = super_of.get(c, 0)
        return out

    def loader_desc(ldr):
        if not ldr:
            return "boot", 0
        if ldr in all_inst:
            return cname(all_inst[ldr][0]), ldr
        return "?", ldr

    out = open(sys.argv[2], "w", encoding="utf-8")
    nm = 0
    for holder, fname, vid in static_obj:
        if vid not in all_inst:
            continue
        k = cname(all_inst[vid][0])
        if k not in ("java.lang.reflect.Method", "java.lang.reflect.Constructor"):
            continue
        f = fields_of(vid)
        dc = f.get("declaringClass", 0)
        lname, lid = loader_desc(loader_of.get(dc, 0))
        out.write("M\t%s\t%s\t%s\t%s\t%d\t0x%x\t%s\t0x%x\n" % (
            cname(holder), fname, k.rsplit(".", 1)[1], cname(dc), f.get("dexMethodIndex", -1),
            f.get("accessFlags", 0) & 0xffffffff, lname, lid))
        nm += 1
    loaders = {}
    for cid, ldr in loader_of.items():
        if not ldr:
            continue
        loaders.setdefault(loader_desc(ldr), []).append(cname(cid))
    for (lname, lid), names in sorted(loaders.items(), key=lambda kv: -len(kv[1])):
        out.write("L\t%s\t0x%x\t%d classes\n" % (lname, lid, len(names)))
    if loaders:
        main_key = max(loaders, key=lambda k: len(loaders[k]))
        for key, names in loaders.items():
            if key == main_key:
                continue
            for nme in sorted(names):
                out.write("C\t%s\t%s\t0x%x\n" % (nme, key[0], key[1]))
    out.close()
    print("hprof_methods: %d static Method fields, %d loaders -> %s" % (nm, len(loaders), sys.argv[2]))


if __name__ == "__main__":
    main()
