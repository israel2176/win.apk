// capture.js -- find itsme's 21-byte integrity value WITHOUT touching the protector's code.
// Hooking libb714 trips its self-integrity check (frida's Interceptor patches code bytes), so the
// scan never runs. Instead we only READ memory: sweep every readable range for the 21-byte window
// whose polynomial hash (K=0x1003f, start 0x9e77e) equals the protector's target 0x12c87c2e -- the
// same search Win.apk's WINAPK_HASH_SEARCH=all does, but here on genuine arm64 where the value
// exists. Several sweeps, so we catch it whenever the protector places it during init.
const K = 0x1003f, START = 0x9e77e, TARGET = 0x12c87c2e;
let k21 = 1;
for (let i = 0; i < 21; i++) k21 = Math.imul(k21, K) >>> 0;
const startK21 = Math.imul(START, k21) >>> 0;

function hex(a) { return Array.from(a).map(x => ('0' + (x & 0xff).toString(16)).slice(-2)).join(' '); }

let foundOnce = false;

function describe(addr) {
  const m = Process.findModuleByAddress(addr);
  const r = Process.findRangeByAddress(addr);
  let s = 'range=' + (r ? (r.base + '+0x' + addr.sub(r.base).toString(16) + ' sz=0x' + r.size.toString(16) + ' prot=' + r.protection) : '?');
  if (m) s += ' module=' + m.name + '+0x' + addr.sub(m.base).toString(16);
  return s;
}

function scanRange(base, size, sweep) {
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
        foundOnce = true;
        console.log('[CAP] ##### FOUND value (sweep ' + sweep + ') at ' + at + ' -- ' + describe(at));
        console.log('[CAP] VALUE(21)= ' + hex(buf.slice(i, i + 21)));
        const lo = Math.max(0, i - 48), hi = Math.min(n, i + 21 + 80);
        console.log('[CAP] CONTEXT[' + (i - lo) + ' is value start]= ' + hex(buf.slice(lo, hi)));
      }
      if (i + 21 >= n) break;
      h = (Math.imul(h, K) + buf[i + 21] - Math.imul(buf[i], k21)) >>> 0;
    }
  }
}

function sweep(nth) {
  const ranges = Process.enumerateRanges('r--');
  let total = 0;
  for (const r of ranges) total += r.size;
  console.log('[CAP] sweep ' + nth + ': ' + ranges.length + ' readable ranges, ' + (total / 1048576 | 0) + ' MiB');
  for (const r of ranges) scanRange(r.base, r.size, nth);
  console.log('[CAP] sweep ' + nth + ' done (found=' + foundOnce + ')');
}

// Several sweeps spread over init, so we catch the value whenever it is placed.
[4000, 9000, 15000, 23000, 33000, 45000].forEach((t, idx) => setTimeout(() => sweep(idx + 1), t));
console.log('[CAP] memory-scan script loaded (no code hooks); sweeps scheduled');
