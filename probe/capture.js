// capture.js -- hardware breakpoints (no code modification) on BOTH the scan loop (0x6802c) and the
// match branch (0x6734c). The scan-loop BP fires on any iteration it is armed for, so even a slight
// race is OK; on the first hit we dump the whole region the scan reads upward (x20..+4KB) and find
// the value offline. We also log every exception type, in case a hardware-breakpoint hit is reported
// as something other than 'breakpoint'.
'use strict';
const OFF_SCAN = 0x6802c;   // add x20,#1 -- the scan step (loops many times)
const OFF_MATCH = 0x6734c;  // b.eq target -- the found handler (fires once)
let base = null, dumped = false, excN = 0;

function hex(ab) { return Array.from(new Uint8Array(ab)).map(x => ('0' + x.toString(16)).slice(-2)).join(' '); }

function dumpRegion(ctx, why) {
  if (dumped) return true;
  const x20 = ctx.x20, pc = ctx.pc;
  send({ cap: 'HIT', why: why, pc: pc.toString(), pcOff: base ? ('0x' + pc.sub(base).toString(16)) : '?',
         x20: x20.toString(), sp: ctx.sp.toString() });
  try {
    dumped = true;
    // the scan reads 21-byte windows UPWARD from x20; dump a big slice so the value is inside it
    send({ cap: 'REGION', from: x20.toString(), hex: hex(x20.readByteArray(4096)) });
    send({ cap: 'BEFORE', hex: hex(x20.sub(64).readByteArray(64)) });
  } catch (e) { send({ cap: 'dumperr', e: String(e) }); dumped = false; }
  const m = Process.findModuleByAddress(x20), r = Process.findRangeByAddress(x20);
  send({ cap: 'WHERE', module: m ? (m.name + '+0x' + x20.sub(m.base).toString(16)) : null,
         range: r ? (r.base.toString() + ' sz=0x' + r.size.toString(16) + ' ' + r.protection) : null });
  try { send({ cap: 'X20SP', v: '0x' + x20.sub(ctx.sp).toString(16) }); } catch (e) {}
  return true;
}

Process.setExceptionHandler(function (details) {
  excN++;
  const pc = details.context.pc;
  const off = base ? pc.sub(base) : ptr(0);
  if (excN <= 8) send({ cap: 'EXC', n: excN, type: String(details.type), pcOff: base ? ('0x' + off.toString(16)) : '?' });
  // a hit at (or just after) the scan step or the match branch
  const o = base ? off.toUInt32() : 0xffffffff;
  if (o === OFF_SCAN || o === OFF_SCAN + 4 || o === OFF_MATCH || o === OFF_MATCH + 4) {
    return dumpRegion(details.context, 'off=0x' + o.toString(16));
  }
  // any breakpoint/single-step while libb714 is up -- still worth dumping once
  const t = String(details.type);
  if ((t.indexOf('break') >= 0 || t.indexOf('single') >= 0) && base && Process.findModuleByAddress(pc) &&
      Process.findModuleByAddress(pc).name === 'libb714.so') {
    return dumpRegion(details.context, 'type=' + t + ' off=0x' + o.toString(16));
  }
  return false;
});

let firstArm = true;
function arm() {
  const threads = Process.enumerateThreads();
  if (firstArm) send({ cap: 'ARM-THREADS', n: threads.length, hasSetHwBp: threads.length ? typeof threads[0].setHardwareBreakpoint : 'none' });
  let ok = 0, err = null;
  for (const th of threads) {
    try { th.setHardwareBreakpoint(0, base.add(OFF_SCAN)); th.setHardwareBreakpoint(1, base.add(OFF_MATCH)); ok++; }
    catch (e) { err = String(e); }
  }
  if (firstArm) send({ cap: 'ARM', ok: ok, err: err, scan: base.add(OFF_SCAN).toString(), match: base.add(OFF_MATCH).toString() });
  firstArm = false;
}

function waitLib() {
  const m = Process.findModuleByName('libb714.so');
  if (m) {
    base = m.base;
    send({ cap: 'LIB', base: base.toString(), size: m.size });
    arm();
    let n = 0;
    const iv = setInterval(function () { n++; if (dumped || n > 120) { clearInterval(iv); return; } arm(); }, 25);
  } else { setTimeout(waitLib, 5); }
}
send({ cap: 'LOADED' });
waitLib();
