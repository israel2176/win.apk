// capture.js -- expose read-only RPC so the Python side can read itsme's memory and scan it for the
// 21-byte integrity value. No code hooks (those trip the protector's self-integrity check); only
// memory reads, which are harmless. The scan itself runs in Python (robust; a heavy JS scan inside
// the agent stalled before).
rpc.exports = {
  findlib: function (name) {
    const m = Process.findModuleByName(name);
    return m ? { base: m.base.toString(), size: m.size } : null;
  },
  ranges: function (prot) {
    return Process.enumerateRanges(prot).map(function (r) {
      return { base: r.base.toString(), size: r.size, prot: r.protection };
    });
  },
  readmem: function (addrStr, size) {
    try { return new NativePointer(addrStr).readByteArray(size); } catch (e) { return null; }
  },
  describe: function (addrStr) {
    const a = new NativePointer(addrStr);
    const m = Process.findModuleByAddress(a), r = Process.findRangeByAddress(a);
    return {
      module: m ? (m.name + '+0x' + a.sub(m.base).toString(16)) : null,
      range: r ? { base: r.base.toString(), size: r.size, prot: r.protection } : null,
    };
  },
};
console.log('[CAP] rpc ready (findlib/ranges/readmem/describe)');
