'use strict';
// frida NATIVE only (no Java bridge). Hang every process-exit path so the pairip license check (no Play
// Store on redroid) cannot kill the process ~a few seconds after launch. The app then stays alive with
// its string pool already decoded, and the workflow captures it with `am dumpheap` (frida-free). Each
// hooked exit parks its caller thread forever; other threads live on.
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
function hang() {
  // Park this thread without returning. Loop on a long nanosleep via the libc symbol if present.
  var nanosleep = findExp('nanosleep');
  if (nanosleep) {
    var ts = Memory.alloc(16);
    ts.writeU64(1000000); ts.add(8).writeU64(0);
    var f = new NativeFunction(nanosleep, 'int', ['pointer', 'pointer']);
    while (true) { f(ts, NULL); }
  }
  while (true) {}
}
var n = 0;
['exit', '_exit', '_Exit', 'exit_group', 'abort', 'pthread_exit'].forEach(function (name) {
  var p = findExp(name);
  if (!p) { send('NOEXPORT ' + name); return; }
  try {
    Interceptor.replace(p, new NativeCallback(function () { send('BLOCKED ' + name); hang(); }, 'void', []));
    n++;
    send('HOOKED ' + name + ' @ ' + p);
  } catch (e) { send('HOOKFAIL ' + name + ' ' + e); }
});
// Also catch the raw exit_group syscall via the libc syscall() wrapper (the app may bypass the symbols).
var sc = findExp('syscall');
if (sc) {
  try {
    Interceptor.attach(sc, {
      onEnter: function (args) {
        var nr = args[0].toInt32();
        // x86_64: exit_group=231 exit=60 ; arm64: exit_group=94 exit=93
        if (nr === 231 || nr === 60 || nr === 94 || nr === 93) { send('BLOCKED syscall ' + nr); hang(); }
      }
    });
    n++;
  } catch (e) { send('SYSCALLFAIL ' + e); }
}
send('EXITBLOCK installed=' + n);
