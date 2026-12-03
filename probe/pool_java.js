'use strict';
// Read every non-null static String field of the app's (non-framework) classes via frida's Java bridge.
// This captures pairip's decoded string pool WITHOUT `am dumpheap` (which returned 0 bytes here: the app
// is release/non-debuggable and dies during the cooperative ART dump) and WITHOUT racing the app's death
// -- the block_exit hooks hold the app alive while we reflect its fields. Values go out in batches; the
// Python driver groups them per class into the injector format.
Java.perform(function () {
  var Modifier = Java.use('java.lang.reflect.Modifier');
  // Skip framework/stdlib namespaces that never hold the app's pairip pool (saves Java.use churn).
  var skip = /^(java\.|javax\.|sun\.|jdk\.|dalvik\.|libcore\.|android\.|androidx\.|kotlin\.|kotlinx\.|org\.jetbrains\.|org\.intellij\.|com\.android\.|\[)/;
  var names = [];
  try { names = Java.enumerateLoadedClassesSync(); }
  catch (e) {
    try { Java.enumerateLoadedClasses({ onMatch: function (n) { names.push(n); }, onComplete: function () {} }); }
    catch (e2) { send('ENUMFAIL ' + e2); }
  }
  send('CLASSES ' + names.length);
  var batch = [], got = 0, scanned = 0;
  for (var k = 0; k < names.length; k++) {
    var name = names[k];
    if (skip.test(name)) continue;
    var jc;
    try { jc = Java.use(name).class; } catch (e) { continue; }
    scanned++;
    var fields;
    try { fields = jc.getDeclaredFields(); } catch (e) { continue; }
    for (var i = 0; i < fields.length; i++) {
      var fld = fields[i];
      try {
        if (!Modifier.isStatic(fld.getModifiers())) continue;
        if (('' + fld.getType().getName()) !== 'java.lang.String') continue;
        fld.setAccessible(true);
        var v = fld.get(null);
        if (v === null) continue;
        batch.push([name, '' + fld.getName(), '' + v]);
        got++;
        if (batch.length >= 250) { send({ pool: batch }); batch = []; }
      } catch (e) {}
    }
    if ((k & 1023) === 0) send('PROGRESS k=' + k + ' scanned=' + scanned + ' got=' + got);
  }
  if (batch.length) send({ pool: batch });
  send('DONE scanned=' + scanned + ' got=' + got);
});
