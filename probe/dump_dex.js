'use strict';
// Dump every in-memory DEX in the (already running, pairip-initialized) process.
// pairip method-virtualization comes in two flavours:
//   (a) Weather XL style: the real method bodies live in an in-memory DEX that
//       pairip defines at runtime (InMemoryDexClassLoader); a registry wires the
//       stubs to it. If so, a dumped DEX will contain a REAL MainActivity.onCreate.
//   (b) native VM bytecode: the body is compiled to pairip's own opcodes inside
//       libpairipcore.so; no DEX holds it, only the app's original stub DEX.
// This dumps all DEX images so the host can baksmali them and see which case it is.
var OUT = '/data/local/tmp/dexdump';
var seen = {};
var dumped = 0;

function dumpRange(base, size) {
    // DEX magic: 64 65 78 0a ("dex\n") then a 3-digit version then 00
    var pattern = '64 65 78 0a 3? 3? 3? 00';
    var matches;
    try { matches = Memory.scanSync(base, size, pattern); } catch (e) { return; }
    matches.forEach(function (m) {
        try {
            var p = m.address;
            var fileSize = p.add(0x20).readU32();
            if (fileSize < 0x70 || fileSize > 64 * 1024 * 1024) return;
            // header_size must be 0x70 for a real dex
            var headerSize = p.add(0x24).readU32();
            if (headerSize !== 0x70) return;
            var checksum = p.add(0x8).readU32();
            var key = checksum + ':' + fileSize;
            if (seen[key]) return; seen[key] = 1;
            var bytes = p.readByteArray(fileSize);
            var f = new File(OUT + '/dex_' + dumped + '_' + fileSize + '_' + checksum + '.dex', 'wb');
            f.write(bytes); f.close();
            dumped++;
            send({ ev: 'dex', idx: dumped, size: fileSize, cs: checksum, addr: p.toString() });
        } catch (e) { send({ ev: 'err', where: 'dump', msg: '' + e }); }
    });
}

send({ ev: 'start' });
var ranges = Process.enumerateRanges('r--');
send({ ev: 'ranges', n: ranges.length });
ranges.forEach(function (r) { dumpRange(r.base, r.size); });
send({ ev: 'done', dumped: dumped });
