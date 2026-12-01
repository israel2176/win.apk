// capture.js -- hook libb714's 21-byte-window scan loop (libb714+0x6802c) and, on the iteration
// whose window hashes to the protector's target 0x12c87c2e, dump the value and its surroundings.
// The scan reads [x20], stepping x20 by 1 each iteration; on a genuine arm64 device the match is
// found, so this fires once. We compute the same polynomial hash the loop does to catch the match
// regardless of the obfuscated control flow.
const K = 0x1003f, START = 0x9e77e, TARGET = 0x12c87c2e;
let k21 = 1;
for (let i = 0; i < 21; i++) k21 = Math.imul(k21, K) >>> 0;

function hashMatch(a) {
  let h = 0;
  for (let i = 0; i < 21; i++) h = (Math.imul(h, K) + a[i]) >>> 0;
  return ((h + Math.imul(START, k21)) >>> 0) === TARGET;
}

function hex(a) {
  return Array.from(a).map(x => ('0' + (x & 0xff).toString(16)).slice(-2)).join(' ');
}

let done = false;
let hits = 0;

function hook(m) {
  const addr = m.base.add(0x6802c);
  console.log('[CAP] libb714 base=' + m.base + ' size=' + m.size + ' hooking +0x6802c at ' + addr);
  Interceptor.attach(addr, function () {
    hits++;
    if (done) return;
    const x20 = this.context.x20;
    let a;
    try { a = new Uint8Array(x20.readByteArray(21)); } catch (e) { return; }
    if (hashMatch(a)) {
      done = true;
      console.log('[CAP] ===== FOUND the 21-byte value (hash 0x12c87c2e) after ' + hits + ' iterations =====');
      console.log('[CAP] x20=' + x20 + ' sp=' + this.context.sp + ' lr=' + this.context.lr);
      console.log('[CAP] VALUE(21)= ' + hex(a));
      try {
        const before = new Uint8Array(x20.sub(48).readByteArray(48));
        const after = new Uint8Array(x20.add(21).readByteArray(64));
        console.log('[CAP] BEFORE(48)= ' + hex(before));
        console.log('[CAP] AFTER(64)=  ' + hex(after));
      } catch (e) { console.log('[CAP] context read partial: ' + e); }
      const r = Process.findRangeByAddress(x20);
      console.log('[CAP] x20 range=' + JSON.stringify(r));
      const mod = Process.findModuleByAddress(x20);
      console.log('[CAP] x20 module=' + JSON.stringify(mod));
      const lrmod = Process.findModuleByAddress(this.context.lr);
      console.log('[CAP] lr module=' + JSON.stringify(lrmod) + (lrmod ? ' (+0x' + this.context.lr.sub(lrmod.base).toString(16) + ')' : ''));
      // where x20 sits relative to sp -- tells us if it is this frame's or a caller's
      const sp = this.context.sp;
      try { console.log('[CAP] x20 - sp = 0x' + x20.sub(sp).toString(16)); } catch (e) {}
    }
  });
}

function waitLib() {
  const m = Process.findModuleByName('libb714.so');
  if (m) { hook(m); return; }
  setTimeout(waitLib, 20);
}
console.log('[CAP] script loaded; waiting for libb714.so ...');
waitLib();
