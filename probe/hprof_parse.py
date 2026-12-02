#!/usr/bin/env python3
# Parse an Android `am dumpheap` HPROF and emit every non-null static String field as the Win.apk pairip
# injector reads it: "F\x02<class>\x02<field>\x01<base64 utf8 value>[\x03...]" per class. Issue #229.
# Usage: hprof_parse.py <in.hprof> <out.tsv>
import sys, struct, base64

TY_OBJECT, TY_BOOL, TY_CHAR, TY_FLOAT, TY_DOUBLE, TY_BYTE, TY_SHORT, TY_INT, TY_LONG = 2, 4, 5, 6, 7, 8, 9, 10, 11


def main():
    data = open(sys.argv[1], "rb").read()
    out = open(sys.argv[2], "w", encoding="utf-8")
    # Header: null-terminated version string, u32 idsize, u64 timestamp
    z = data.index(b"\x00")
    p = z + 1
    (idsize,) = struct.unpack_from(">I", data, p); p += 4
    p += 8
    n = len(data)

    def rid(off):
        if idsize == 8:
            return struct.unpack_from(">Q", data, off)[0], off + 8
        return struct.unpack_from(">I", data, off)[0], off + 4

    tysize = {TY_OBJECT: idsize, TY_BOOL: 1, TY_CHAR: 2, TY_FLOAT: 4, TY_DOUBLE: 8,
              TY_BYTE: 1, TY_SHORT: 2, TY_INT: 4, TY_LONG: 8}

    strings = {}                 # id -> utf8 name (class/field names)
    class_name_id = {}           # classObjId -> classNameStringId
    static_obj = []              # (classObjId, fieldName, valueObjId)
    instances = {}               # objId -> (classObjId, bytes)
    prim_arrays = {}             # objId -> (elemType, raw bytes, count)
    class_instfields = {}        # classObjId -> [(fieldName, type)]

    def heap_dump(off, end):
        while off < end:
            sub = data[off]; off += 1
            if sub == 0xFF:      # ROOT UNKNOWN
                _, off = rid(off)
            elif sub in (0x01,):  # ROOT JNI GLOBAL: id + id
                _, off = rid(off); _, off = rid(off)
            elif sub in (0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f, 0x90):
                # Various ROOT records: id + (0..2) u32s. Handle each by its trailing length.
                _, off = rid(off)
                extra = {0x02: 8, 0x03: 8, 0x04: 4, 0x05: 0, 0x06: 4, 0x07: 0, 0x08: 8,
                         0x89: 0, 0x8a: 0, 0x8b: 0, 0x8c: 0, 0x8d: 0, 0x8e: 8, 0x8f: 0, 0x90: 0}.get(sub, 0)
                off += extra
            elif sub == 0xFE:    # HEAP DUMP INFO: u32 + id
                off += 4; _, off = rid(off)
            elif sub == 0x20:    # CLASS DUMP
                cid, off = rid(off)
                off += 4                                   # stack serial
                _, off = rid(off)                          # super
                _, off = rid(off)                          # loader
                _, off = rid(off)                          # signer
                _, off = rid(off)                          # domain
                _, off = rid(off); _, off = rid(off)       # reserved x2
                off += 4                                   # instance size
                (cpool,) = struct.unpack_from(">H", data, off); off += 2
                for _ in range(cpool):
                    off += 2                               # index
                    t = data[off]; off += 1
                    off += tysize.get(t, idsize)
                (nstat,) = struct.unpack_from(">H", data, off); off += 2
                for _ in range(nstat):
                    nameid, off = rid(off)
                    t = data[off]; off += 1
                    if t == TY_OBJECT:
                        val, off = rid(off)
                        if val != 0:
                            static_obj.append((cid, strings.get(nameid, "?"), val))
                    else:
                        off += tysize.get(t, idsize)
                (ninst,) = struct.unpack_from(">H", data, off); off += 2
                flds = []
                for _ in range(ninst):
                    nameid, off = rid(off)
                    t = data[off]; off += 1
                    flds.append((strings.get(nameid, "?"), t))
                class_instfields[cid] = flds
            elif sub == 0x21:    # INSTANCE DUMP
                oid, off = rid(off)
                off += 4                                   # stack
                cid, off = rid(off)
                (nb,) = struct.unpack_from(">I", data, off); off += 4
                instances[oid] = (cid, data[off:off + nb])
                off += nb
            elif sub == 0x22:    # OBJECT ARRAY DUMP
                _, off = rid(off); off += 4
                (cnt,) = struct.unpack_from(">I", data, off); off += 4
                _, off = rid(off)
                off += cnt * idsize
            elif sub == 0x23:    # PRIMITIVE ARRAY DUMP
                oid, off = rid(off); off += 4
                (cnt,) = struct.unpack_from(">I", data, off); off += 4
                t = data[off]; off += 1
                sz = tysize.get(t, 1)
                prim_arrays[oid] = (t, data[off:off + cnt * sz], cnt)
                off += cnt * sz
            else:
                raise RuntimeError("unknown heap subrecord 0x%02x at %d" % (sub, off - 1))
        return off

    while p < n:
        tag = data[p]; p += 1
        p += 4                                              # time
        (ln,) = struct.unpack_from(">I", data, p); p += 4
        body = p
        if tag == 0x01:                                     # STRING IN UTF8
            sid, q = rid(body)
            strings[sid] = data[q:body + ln].decode("utf-8", "replace")
        elif tag == 0x02:                                   # LOAD CLASS
            q = body + 4
            cid, q = rid(q)
            q += 4
            nameid, q = rid(q)
            class_name_id[cid] = nameid
        elif tag in (0x0C, 0x1C):                            # HEAP DUMP / SEGMENT
            heap_dump(body, body + ln)
        p = body + ln

    # java.lang.String layout: find value(object) + optional coder(byte)/count(int) by field name.
    def class_name(cid):
        nid = class_name_id.get(cid)
        return strings.get(nid, "") if nid else ""

    # Build a per-class instance-field decoder offset map for String.
    def decode_string(oid):
        inst = instances.get(oid)
        if not inst:
            return None
        cid, raw = inst
        # Walk the field layout for this class (String has no significant super fields).
        flds = class_instfields.get(cid)
        if not flds:
            return None
        off = 0
        value_id = None
        coder = None
        count = None
        for fname, t in flds:
            if t == TY_OBJECT:
                v = struct.unpack_from(">Q" if idsize == 8 else ">I", raw, off)[0]
                if fname == "value":
                    value_id = v
                off += idsize
            else:
                sz = tysize.get(t, 4)
                if fname == "coder" and t == TY_BYTE:
                    coder = raw[off]
                if fname == "count" and t == TY_INT:
                    count = struct.unpack_from(">i", raw, off)[0]
                off += sz
        if value_id is None:
            return None
        arr = prim_arrays.get(value_id)
        if not arr:
            return None
        et, b, cnt = arr
        if et == TY_CHAR:                     # char[] value (UTF-16BE in hprof), length = count or cnt
            m = count if count is not None else cnt
            return b[:m * 2].decode("utf-16-be", "replace")
        if et == TY_BYTE:                      # compact strings: coder 0=LATIN1, 1=UTF16LE
            if coder == 1:
                return b.decode("utf-16-le", "replace")
            return b.decode("latin-1", "replace")
        return None

    # Emit, grouped by class.
    by_class = {}
    for cid, fname, vid in static_obj:
        cn = class_name(cid)
        if not cn:
            continue
        s = decode_string(vid)
        if s is None:
            continue
        by_class.setdefault(cn, []).append((fname, s))

    nfields = 0
    for cn, items in by_class.items():
        parts = []
        for fname, s in items:
            parts.append(fname + "\x01" + base64.b64encode(s.encode("utf-8")).decode("ascii"))
            nfields += 1
        out.write("F\x02" + cn + "\x02" + "\x03".join(parts) + "\n")
    out.close()
    print("hprof_parse: %d classes, %d static String fields -> %s" % (len(by_class), nfields, sys.argv[2]))


if __name__ == "__main__":
    main()
