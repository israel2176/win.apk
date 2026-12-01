// capture.js -- catch the transient 21-byte value with a HARDWARE breakpoint at the match branch
// (libb714+0x6734c). Hardware breakpoints use the CPU's debug registers and do NOT modify code, so
// the protector's self-integrity check does not trip (unlike frida's software Interceptor, which
// patches bytes). When it fires the process is stopped at the breakpoint, so the value on the stack
// (x20) is stable to read -- and we are paused before RootedDeviceError kills the app ~2s in.
'use strict';
const OFF_MATCH = 0x6734c;
const OFF_SCAN = 0x6802c;
let armed = false, fired = false;

function hex(ab) {
  const a = new Uint8Array(ab);
  return Array.from(a).map(x => ('0' + x.toString(16)).slice(-2)).join(' ');
}

function report(ctx, tag) {
  if (fired) return;
  fired = true;
  const x20 = ctx.x20;
  send({ cap: 'HIT', tag: tag, x20: x20.toString(), sp: ctx.sp.toString(), lr: ctx.lr.toString() });
  try { send({ cap: 'VALUE', hex: hex(x20.readByteArray(21)) }); } catch (e) { send({ cap: 'valerr', e: String(e) }); }
  try { send({ cap: 'BEFORE', hex: hex(x20.sub(48).readByteArray(48)) }); } catch (e) {}
  try { send({ cap: 'AFTER', hex: hex(x20.add(21).readByteArray(96)) }); } catch (e) {}
  const m = Process.findModuleByAddress(x20), r = Process.findRangeByAddress(x20);
  send({ cap: 'WHERE', module: m ? (m.name + '+0x' + x20.sub(m.base).toString(16)) : null,
         range: r ? (r.base.toString() + ' sz=0x' + r.size.toString(16) + ' ' + r.protection) : null,
         x20_minus_sp: (() => { try { return '0x' + x20.sub(ctx.sp).toString(16); } catch (e) { return '?'; } })() });
  const lm = Process.findModuleByAddress(ctx.lr);
  send({ cap: 'LR', module: lm ? (lm.name + '+0x' + ctx.lr.sub(lm.base).toString(16)) : null });
}

Process.setExceptionHandler(function (details) {
  const t = String(details.type);
  if (t.indexOf('break') >= 0 || t.indexOf('single') >= 0) {
    report(details.context, 'hwbp:' + t);
    return true;
  }
  return false;
});

let firstArm = true;
function arm(base) {
  const addr = base.add(OFF_MATCH);
  let threads;
  try { threads = Process.enumerateThreads(); }
  catch (e) { if (firstArm) send({ cap: 'ARM-ERR', stage: 'enumerateThreads', e: String(e) }); return; }
  if (firstArm) send({ cap: 'ARM-THREADS', n: threads.length, matchAddr: addr.toString(),
                       sample: threads.length ? Object.keys(threads[0]).join(',') : '',
                       hasSetHwBp: threads.length ? (typeof threads[0].setHardwareBreakpoint) : 'none' });
  let ok = 0, lastErr = null;
  for (const th of threads) {
    try { th.setHardwareBreakpoint(0, addr); ok++; }
    catch (e) { lastErr = String(e); }
  }
  if (firstArm) send({ cap: 'ARM', base: base.toString(), armedOk: ok, err: lastErr });
  firstArm = false;
  armed = ok > 0;
}

function waitLib() {
  const m = Process.findModuleByName('libb714.so');
  if (m) {
    send({ cap: 'LIB', base: m.base.toString(), size: m.size });
    arm(m.base);
    // re-arm periodically to cover threads created after libb714 loads (the scan may run on one)
    let n = 0;
    const iv = setInterval(function () { n++; if (fired || n > 60) { clearInterval(iv); return; } arm(m.base); }, 60);
  } else { setTimeout(waitLib, 10); }
}
send({ cap: 'LOADED' });
waitLib();
