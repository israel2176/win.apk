'use strict';
// Weather XL / pairip string-pool capture (issue #229). On redroid x86_64 the genuine pairip VM decodes
// a per-build string pool into static String fields at startup (confirmed: "FirebaseApp initialization
// successful"). But redroid has no Play Store, so pairip's license check (com.pairip.licensecheck
// .LicenseActivity) exits the process ~3s after launch -- before a leisurely capture. We ATTACH LATE
// (the decode already happened with no debugger, so the protector's anti-debug never tripped), then as
// our very first act HOOK every process-exit path so the license check cannot kill the process, and
// only then dump every non-null static String field of the app's classes.
send('DIAG arch=' + Process.arch + ' javaType=' + (typeof Java) +
     ' javaAvail=' + (typeof Java !== 'undefined' ? Java.available : 'n/a'));
var tries = 0;
function waitJava() {
  if (typeof Java === 'undefined' || !Java.available) {
    if (++tries % 40 === 0) send('WAITJAVA tries=' + tries + ' javaType=' + (typeof Java));
    if (tries < 600) setTimeout(waitJava, 50);
    else send('WAITJAVA GIVEUP javaType=' + (typeof Java));
    return;
  }
  send('JAVA READY after ' + tries + ' tries');
  Java.perform(main);
}
function main() {
  // 1) Keep the process alive: neutralize the license-check exit paths (the pool is already decoded).
  function noop(clazz, method, argsig) {
    try {
      var m = Java.use(clazz)[method];
      if (argsig) {
        m.overload.apply(m, argsig).implementation = function () { send('BLOCKED ' + clazz + '.' + method); };
      } else {
        m.implementation = function () { send('BLOCKED ' + clazz + '.' + method); };
      }
    } catch (e) { send('HOOKMISS ' + clazz + '.' + method + ' ' + e); }
  }
  noop('java.lang.System', 'exit', ['int']);
  noop('java.lang.Runtime', 'exit', ['int']);
  noop('java.lang.Runtime', 'halt', ['int']);
  noop('android.os.Process', 'killProcess', ['int']);
  try {
    var Proc = Java.use('android.os.Process');
    if (Proc.sendSignal) Proc.sendSignal.implementation = function () { send('BLOCKED Process.sendSignal'); };
  } catch (e) {}
  send('EXIT HOOKS INSTALLED');

  // 2) Capture after a short delay so the pool decode has fully settled.
  var Base64 = Java.use('android.util.Base64');
  var JString = Java.use('java.lang.String');
  var Clazz = Java.use('java.lang.Class');
  var Modifier = Java.use('java.lang.reflect.Modifier');
  var loader = Java.classFactory.loader;

  function b64(s) {
    var bytes = JString.$new(s).getBytes('UTF-8');
    return Base64.encodeToString(bytes, 2); // NO_WRAP
  }
  var skip = /^(\[|android\.|androidx\.|java\.|javax\.|kotlin\.|kotlinx\.|dalvik\.|sun\.|jdk\.|org\.intellij|org\.jetbrains|org\.json\.|com\.android\.|org\.chromium\.|com\.google\.android\.(gms|material|datatransport|play|libraries)\.)/;

  function doCapture() {
    Java.perform(function () {
      var names = Java.enumerateLoadedClassesSync();
      send('TOTAL ' + names.length);
      var seen = 0, cls_hit = 0, fields = 0;
      for (var k = 0; k < names.length; k++) {
        var name = names[k];
        if ((k % 1000) === 0) send('PROGRESS ' + k + '/' + names.length + ' fields=' + fields);
        if (skip.test(name)) continue;
        try {
          var c = Clazz.forName(name, false, loader);
          var declared = c.getDeclaredFields();
          var parts = [];
          for (var i = 0; i < declared.length; i++) {
            var f = declared[i];
            if (!Modifier.isStatic(f.getModifiers())) continue;
            if (f.getType().getName() !== 'java.lang.String') continue;
            try {
              f.setAccessible(true);
              var v = f.get(null);
              if (v === null) continue;
              parts.push(f.getName() + '\u0001' + b64(v.toString()));
            } catch (e1) {}
          }
          if (parts.length) { send('F\u0002' + name + '\u0002' + parts.join('\u0003')); cls_hit++; fields += parts.length; }
        } catch (e) {}
        seen++;
      }
      send('DONE scanned=' + seen + ' classes_with_strings=' + cls_hit + ' fields=' + fields);
    });
  }
  setTimeout(doCapture, 5000);
}
waitJava();

