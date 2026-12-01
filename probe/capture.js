// capture.js -- capture itsme's integrity-scan value using the protector's OWN comparison, not a
// re-implemented hash. Confirmed by disassembly of libb714:
//   0x68cdc  mov x2, x20          ; x20 = window pointer (callee-saved, preserved across the call)
//   0x68ce0  mov w4, #0x15 (21)   ; length
//   0x68ce4  blr x9               ; hash(window=x2, len=21) -> w0
//   0x68ce8  w8 = 0x12c87c2e      ; the target hash
//   0x68cf0  cmp w0, w8
//   0x68cf4  b.eq 0x6734c         ; on match, branch here -- x20 still points at the 21-byte value
// So: a light hook on 0x68cf0 confirms the scan runs (and prints the target), and a hook on the
// match target 0x6734c fires once, where x20 is the found window.
function hex(a) { return Array.from(a).map(x => ('0' + (x & 0xff).toString(16)).slice(-2)).join(' '); }

let firstCmp = false, matched = false, cmpN = 0, firstScan = false;

function dumpWindow(tag, ctx) {
  const x20 = ctx.x20;
  console.log('[CAP] ' + tag + ' x20=' + x20 + ' sp=' + ctx.sp + ' lr=' + ctx.lr);
  try {
    console.log('[CAP] WINDOW(21)= ' + hex(new Uint8Array(x20.readByteArray(21))));
    console.log('[CAP] BEFORE(48)= ' + hex(new Uint8Array(x20.sub(48).readByteArray(48))));
    console.log('[CAP] AFTER(80)=  ' + hex(new Uint8Array(x20.add(21).readByteArray(80))));
  } catch (e) { console.log('[CAP] window read fail: ' + e); }
  console.log('[CAP] x20 range=' + JSON.stringify(Process.findRangeByAddress(x20)));
  console.log('[CAP] x20 module=' + JSON.stringify(Process.findModuleByAddress(x20)));
  const lrmod = Process.findModuleByAddress(ctx.lr);
  console.log('[CAP] lr module=' + JSON.stringify(lrmod) + (lrmod ? ' +0x' + ctx.lr.sub(lrmod.base).toString(16) : ''));
  try { console.log('[CAP] x20 - sp = 0x' + x20.sub(ctx.sp).toString(16)); } catch (e) {}
}

function hook(m) {
  const base = m.base;
  console.log('[CAP] libb714 base=' + base + ' size=' + m.size);
  // confirm the scan runs under frida, and confirm the target constant
  Interceptor.attach(base.add(0x68cf0), function () {
    cmpN++;
    if (!firstCmp) {
      firstCmp = true;
      console.log('[CAP] scan running. first cmp: w0=0x' + this.context.x0.toUInt32().toString(16) +
                  ' w8(target)=0x' + this.context.x8.toUInt32().toString(16));
    }
  });
  // the scan step -- first-hit region dump, so even if no match we see what the scan reads
  Interceptor.attach(base.add(0x6802c), function () {
    if (firstScan) return; firstScan = true;
    const x20 = this.context.x20;
    console.log('[CAP] first scan step x20=' + x20 + ' sp=' + this.context.sp +
                ' range=' + JSON.stringify(Process.findRangeByAddress(x20)));
    try { console.log('[CAP] SCAN_REGION@x20(256)= ' + hex(new Uint8Array(x20.readByteArray(256)))); }
    catch (e) { console.log('[CAP] region read fail: ' + e); }
  });
  // the match: fires once, x20 = the found 21-byte window
  Interceptor.attach(base.add(0x6734c), function () {
    if (matched) return; matched = true;
    console.log('[CAP] ##### MATCH (hash == 0x12c87c2e) after ' + cmpN + ' compares #####');
    dumpWindow('MATCH', this.context);
  });
}

function waitLib() {
  const m = Process.findModuleByName('libb714.so');
  if (m) { hook(m); return; }
  setTimeout(waitLib, 20);
}
console.log('[CAP] waiting for libb714.so ...');
waitLib();
