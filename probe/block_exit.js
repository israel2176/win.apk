'use strict';
// frida NATIVE only. NEUTRALIZE every process-exit path so the pairip license check (no Play Store on
// redroid) cannot kill the process a few seconds after launch -- WITHOUT parking any thread. Parking a
// thread (the old approach) can hold an ART lock and deadlock `am dumpheap` on its GC safepoint; here we
// just make exit/kill return harmlessly, so all threads stay runnable and the heap dump succeeds. The
// app then stays alive with its string pool already decoded, captured with `am dumpheap` (frida-free).
// Export resolver compatible across frida versions: frida 17 removed Module.findExportByName(null, ...).
function findExp(name) {
  try { if (typeof Module.findExportByName === 'function') { var p = Module.findExportByName(null, name); if (p) return p; } } catch (e) {}
  try { if (typeof Module.getGlobalExportByName === 'function') return Module.getGlobalExportByName(name); } catch (e) {}
  try { if (typeof Process.findGlobalExportByName === 'function') return Process.findGlobalExportByName(name); } catch (e) {}
  try {
    if (typeof Process.getModuleByName === 'function') {
      var m = Process.getModuleByName('libc.so');
      if (m) return (typeof m.findExportByName === 'function') ? m.findExportByName(name) : m.getExportByName(name);
    }
  } catch (e) {}
  return null;
}
function fatal(sig) { return sig === 6 || sig === 9 || sig === 15; }
var n = 0;
// Exit functions: replace with a no-op that returns immediately (thread continues, no park, no lock held).
['exit', '_exit', '_Exit', 'exit_group', 'abort', 'pthread_exit'].forEach(function (name) {
  var p = findExp(name);
  if (!p) { send('NOEXPORT ' + name); return; }
  try {
    Interceptor.replace(p, new NativeCallback(function () { send('NEUTRALIZED ' + name); }, 'void', []));
    n++; send('HOOKED ' + name + ' @ ' + p);
  } catch (e) { send('HOOKFAIL ' + name + ' ' + e); }
});
// kill-family: rewrite fatal self-signals (SIGABRT=6, SIGKILL=9, SIGTERM=15) to signal 0 (a harmless
// existence check) via Interceptor.attach -- no recursion, non-fatal signals pass through untouched.
// kill(pid,sig): sig is arg1 ; tgkill(tgid,tid,sig): sig is arg2 ; killpg(pgrp,sig): sig is arg1.
[['kill', 1], ['tgkill', 2], ['killpg', 1]].forEach(function (kv) {
  var name = kv[0], sigIdx = kv[1];
  var p = findExp(name);
  if (!p) { send('NOEXPORT ' + name); return; }
  try {
    Interceptor.attach(p, {
      onEnter: function (args) {
        var sig = args[sigIdx].toInt32();
        if (fatal(sig)) { send('DEFANGED ' + name + ' sig=' + sig); args[sigIdx] = ptr(0); }
      }
    });
    n++; send('HOOKED ' + name + ' @ ' + p);
  } catch (e) { send('HOOKFAIL ' + name + ' ' + e); }
});
// raw syscall() wrapper: turn an exit syscall into getpid, and a fatal-kill syscall's signal arg to 0.
// arm64: exit_group=94 exit=93 kill=129 tgkill=131 getpid=172 ; x86_64: 231/60 kill=62 tgkill=234 getpid=39
var sc = findExp('syscall');
if (sc) {
  try {
    Interceptor.attach(sc, {
      onEnter: function (args) {
        var nr = args[0].toInt32();
        if (nr === 231 || nr === 60 || nr === 94 || nr === 93) { send('NEUTRALIZED syscall exit ' + nr); args[0] = ptr(nr >= 93 ? 172 : 39); return; }
        if (nr === 129 || nr === 62) { if (fatal(args[2].toInt32())) { send('DEFANGED syscall kill'); args[2] = ptr(0); } }       // kill(pid,sig)
        if (nr === 131 || nr === 234) { if (fatal(args[3].toInt32())) { send('DEFANGED syscall tgkill'); args[3] = ptr(0); } }    // tgkill(tgid,tid,sig)
      }
    });
    n++;
  } catch (e) { send('SYSCALLFAIL ' + e); }
}
var mypid = 0;
try { var gp = findExp('getpid'); if (gp) mypid = new NativeFunction(gp, 'int', [])(); } catch (e) {}
send('EXITBLOCK installed=' + n + ' mypid=' + mypid);
