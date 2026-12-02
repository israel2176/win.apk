'use strict';
// Issue #229: dump the in-memory image of every native library the app loaded from its own
// lib dir (libgdx.so ...), so the code the pairip startup VM decrypts in place can be compared
// with the file. Read-only: no hooks, no writes. Each readable range of the module is sent
// with its offset from the module base.
var n = 0;
Process.enumerateModules().forEach(function (m) {
  if (m.path.indexOf('com.exovoid.weather.app') < 0) return;
  send({ t: 'mod', name: m.name, base: m.base.toString(), size: m.size, path: m.path });
  m.enumerateRanges('r--').forEach(function (r) {
    var buf;
    try { buf = r.base.readByteArray(r.size); } catch (e) {
      send({ t: 'skip', name: m.name, off: r.base.sub(m.base).toInt32(), why: '' + e });
      return;
    }
    send({ t: 'range', name: m.name, off: r.base.sub(m.base).toInt32(), size: r.size, prot: r.protection }, buf);
    n++;
  });
});
send({ t: 'done', n: n });
