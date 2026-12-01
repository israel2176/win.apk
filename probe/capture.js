// capture.js -- read-only hunt for itsme's 21-byte integrity value, timed for the ~2s window the
// app is alive on redroid (it passes the integrity scan, reaches WelcomeCarouselActivity, then
// RootedDeviceErrorActivity kills it ~2s in -- the redroid container's root tell, not frida).
// No code hooks (those trip the protector's self-integrity check). We sweep EARLY and FAST, first
// libb714's own decrypted image (where a copied-to-stack constant's source lives, 1.8 MB) and the
// writable ranges (stacks/heap), for the 21-byte window whose polynomial hash == 0x12c87c2e.
const K = 0x1003f, START = 0x9e77e, TARGET = 0x12c87c2e;
let k21 = 1;
for (let i = 0; i < 21; i++) k21 = Math.imul(k21, K) >>> 0;
const startK21 = Math.imul(START, k21) >>> 0;

function hex(a) { return Array.from(a).map(x => ('0' + (x & 0xff).toString(16)).slice(-2)).join(' '); }
let found = 0;

function describe(addr) {
  const m = Process.findModuleByAddress(addr), r = Process.findRangeByAddress(addr);
  let s = r ? (r.base + '+0x' + addr.sub(r.base).toString(16) + ' prot=' + r.protection) : '?';
  if (m) s += ' MODULE=' + m.name + '+0x' + addr.sub(m.base).toString(16);
  return s;
}

function scanRange(base, size, tag) {
  const CH = 1 << 20;
  for (let off = 0; off < size; off += (CH - 21)) {
    const n = Math.min(CH, size - off);
    if (n < 21) break;
    let buf;
    try { buf = new Uint8Array(base.add(off).readByteArray(n)); } catch (e) { continue; }
    let h = 0;
    for (let i = 0; i < 21; i++) h = (Math.imul(h, K) + buf[i]) >>> 0;
    for (let i = 0; ; i++) {
      if (((h + startK21) >>> 0) === TARGET) {
        const at = base.add(off + i);
        found++;
        console.log('[CAP] ##### FOUND #' + found + ' (' + tag + ') at ' + at + ' -- ' + describe(at));
        console.log('[CAP] VALUE(21)= ' + hex(buf.slice(i, i + 21)));
        const lo = Math.max(0, i - 48), hi = Math.min(n, i + 21 + 96);
        console.log('[CAP] CTX(value at +' + (i - lo) + ')= ' + hex(buf.slice(lo, hi)));
      }
      if (i + 21 >= n) break;
      h = (Math.imul(h, K) + buf[i + 21] - Math.imul(buf[i], k21)) >>> 0;
    }
  }
}

function sweep(nth) {
  let b714 = Process.findModuleByName('libb714.so');
  let tag = 'sweep' + nth;
  let n = 0, mib = 0;
  if (b714) { scanRange(b714.base, b714.size, tag + ':libb714'); n++; mib += b714.size / 1048576; }
  // writable ranges (stacks, heap, the protector's staging) -- cap total so a sweep stays < ~1s
  let budget = 220 * 1048576;
  for (const r of Process.enumerateRanges('rw-')) {
    if (budget <= 0) break;
    scanRange(r.base, r.size, tag + ':rw');
    budget -= r.size; n++; mib += r.size / 1048576;
  }
  console.log('[CAP] ' + tag + ': scanned ' + n + ' ranges ~' + (mib | 0) + ' MiB, found so far=' + found +
              ', libb714=' + (b714 ? 'yes' : 'NO'));
}

// Fire fast and early -- the app lives ~2s. First sweep as soon as libb714 is up.
function waitAndSweep() {
  if (Process.findModuleByName('libb714.so')) {
    [0, 300, 700, 1100, 1500, 2000, 2800, 4000].forEach((t, i) => setTimeout(() => sweep(i + 1), t));
  } else { setTimeout(waitAndSweep, 15); }
}
console.log('[CAP] loaded (read-only sweeps); waiting for libb714 ...');
waitAndSweep();
