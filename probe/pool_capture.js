'use strict';
// Weather XL / pairip string-pool capture (issue #229). The genuine pairip startup VM decodes a
// per-build string pool into static String fields during Application init. On Win.apk that VM
// false-detonates, so the fields stay null (FirebaseInitProvider NPE on a null pool string). Here we
// run on redroid x86_64 (same libpairipcore, the VM decodes correctly), ATTACH LATE -- after the app is
// fully up and the pool already decoded, so frida's ptrace never touched the decode -- and dump every
// non-null static String field of the app's own classes, in a format the Win.apk injector replays.
//
// Output: many send() lines. "F\x02<class>\x02<field>\x01<base64(utf8 value)>[\x03 more]". A leading
// TOTAL/ DONE frames the run. Framework classes are skipped (their constants are the same everywhere).
Java.perform(function () {
  var Base64 = Java.use('android.util.Base64');
  var JString = Java.use('java.lang.String');
  var Clazz = Java.use('java.lang.Class');
  var Modifier = Java.use('java.lang.reflect.Modifier');
  var loader = Java.classFactory.loader;

  function b64(s) {
    var bytes = JString.$new(s).getBytes('UTF-8');
    return Base64.encodeToString(bytes, 2); // NO_WRAP
  }
  // Skip the platform/library classes whose static strings are identical on every device; keep the
  // app's own and bundled-SDK classes (obfuscated short names, com.exovoid.*, com.mbridge.*, ...).
  var skip = /^(\[|android\.|androidx\.|java\.|javax\.|kotlin\.|kotlinx\.|dalvik\.|sun\.|jdk\.|org\.intellij|org\.jetbrains|org\.json\.|com\.android\.|org\.chromium\.|com\.google\.android\.(gms|material|datatransport|play|libraries)\.)/;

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
        var tn = f.getType().getName();
        if (tn !== 'java.lang.String') continue;
        try {
          f.setAccessible(true);
          var v = f.get(null);
          if (v === null) continue;
          parts.push(f.getName() + '\u0001' + b64(v.toString()));
        } catch (e1) {}
      }
      if (parts.length) {
        send('F\u0002' + name + '\u0002' + parts.join('\u0003'));
        cls_hit++;
        fields += parts.length;
      }
    } catch (e) {}
    seen++;
  }
  send('DONE scanned=' + seen + ' classes_with_strings=' + cls_hit + ' fields=' + fields);
});
