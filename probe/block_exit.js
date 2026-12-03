'use strict';
// frida NATIVE only (no Java bridge -- it is unavailable on redroid x86_64). Hang every process-exit
// path so the pairip license check (no Play Store on redroid) cannot kill the process ~3s after launch.
// The app then stays alive with its string pool already decoded, and the workflow captures it with
// `am dumpheap` (frida-free). Each hooked exit parks its caller thread forever; other threads live on.
function hang() {
  // Park this thread without returning. Loop on a long nanosleep via the libc symbol if present.
  var nanosleep = Module.findExportByName(null, 'nanosleep');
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
  var p = Module.findExportByName(null, name);
  if (!p) { send('NOEXPORT ' + name); return; }
  try {
    Interceptor.replace(p, new NativeCallback(function () { send('BLOCKED ' + name); hang(); }, 'void', []));
    n++;
    send('HOOKED ' + name + ' @ ' + p);
  } catch (e) { send('HOOKFAIL ' + name + ' ' + e); }
});
// Also catch the raw exit_group syscall (SYS_exit_group = 231 on x86_64) via the libc syscall() wrapper.
var sc = Module.findExportByName(null, 'syscall');
if (sc) {
  Interceptor.attach(sc, {
    onEnter: function (args) {
      var nr = args[0].toInt32();
      // x86_64: exit_group=231 exit=60 ; arm64: exit_group=94 exit=93
      if (nr === 231 || nr === 60 || nr === 94 || nr === 93) { send('BLOCKED syscall ' + nr); hang(); }
    }
  });
  n++;
}
send('EXITBLOCK installed=' + n);
