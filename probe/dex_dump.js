'use strict';
// Issue #229: find every DEX image in the live process's memory (anonymous or file-backed) and stream
// it back, so a dex the pairip startup VM decrypts and defines at runtime can be loaded on Win.apk.
// Read-only: no hooks, no writes.
var seen = {};
var count = 0;
Process.enumerateRanges({ protection: 'r--', coalesce: false }).forEach(function (r) {
  var hits;
  try { hits = Memory.scanSync(r.base, r.size, '64 65 78 0a 30 33 ?? 00'); } catch (e) { return; }
  hits.forEach(function (h) {
    var a = h.address;
    if (seen[a]) return;
    seen[a] = 1;
    var size, hdr;
    try { size = a.add(0x20).readU32(); hdr = a.add(0x24).readU32(); } catch (e) { return; }
    if (hdr !== 0x70 || size < 0x70 || size > 64 * 1024 * 1024) return;
    var buf;
    try { buf = a.readByteArray(size); } catch (e) {
      send({ t: 'skip', a: a.toString(), size: size, why: '' + e });
      return;
    }
    send({ t: 'dex', a: a.toString(), size: size, file: r.file ? r.file.path : '' }, buf);
    count++;
  });
});
send({ t: 'done', n: count });
