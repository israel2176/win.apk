#!/usr/bin/env bash
# selftest.sh -- ApiSurface.java and run.sh on an API and a stage made up here:
#
#   windows/test/apicheck/selftest.sh [work dir]
#
# A small "android.jar" and a lib folder of small jars under the staged names, compiled with javac,
# with one case of every line ApiSurface writes and of every way a member is found (the class's own,
# a superclass in a later jar, an interface, a class the JDK has, one patched into it), then the list's
# rules: the first run writes it, the same stage passes, a member lost fails, one gained is reported.
# Needs only a JDK 21 (javac, jar, java). Prints "ALL PASSED" and exits 0, or says what differs.
set -euo pipefail

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
WORK="${1:-$(mktemp -d)}"
rm -rf "$WORK/selftest"
mkdir -p "$WORK/selftest"
W="$(cd -- "$WORK/selftest" && pwd)"
BIN="${JAVA_HOME:+$JAVA_HOME/bin/}"

# src <root> <class file path> : a source file from stdin.
src() { mkdir -p "$(dirname "$1/$2")"; cat > "$1/$2"; }

# --- the API: what an app is compiled against -------------------------------------------------
src "$W/api" android/t/Base.java <<'EOF'
package android.t;
public class Base { public void inherited() {} public int baseField; }
EOF
src "$W/api" android/t/Iface.java <<'EOF'
package android.t;
public interface Iface { void viaInterface(); int CONST = 1; }
EOF
src "$W/api" android/t/Thing.java <<'EOF'
package android.t;
public class Thing extends Base implements Iface {
    public Thing() {}
    public Thing(int a) {}
    private Thing(String hidden) {}
    public void present() {}
    public void viaInterface() {}
    public void gone(int a) {}
    public String wrongReturn() { return null; }
    public void narrowed() {}
    protected void widened() {}
    public static void wasStatic() {}
    public int field;
    public long goneField;
    public int retyped;
    void packagePrivate() {}
    private void hidden() {}
    protected static class Nested { protected Nested() {} }
}
EOF
src "$W/api" android/t/Shadowed.java <<'EOF'
package android.t;
public class Shadowed { public void onlyInLaterJar() {} }
EOF
src "$W/api" android/t/Absent.java <<'EOF'
package android.t;
public class Absent { public void never() {} }
EOF
src "$W/api" android/t/NotPublic.java <<'EOF'
package android.t;
public class NotPublic { public void m() {} }
EOF
src "$W/api" android/t/Orphan.java <<'EOF'
package android.t;
public class Orphan { public void m() {} }
EOF
src "$W/api" android/t/Reparented.java <<'EOF'
package android.t;
public class Reparented extends Base implements Iface { public void viaInterface() {} }
EOF
src "$W/api" android/t/Internal.java <<'EOF'
package android.t;
class Internal { public void notApi() {} }
EOF
# java.*: one the JDK has (with a member it lacks), one only the patch folder has, one nothing has.
src "$W/api-jdk" java/util/Objects.java <<'EOF'
package java.util;
public final class Objects {
    private Objects() {}
    public static boolean isNull(Object o) { return false; }
    public static boolean onlyOnAndroid(Object o) { return false; }
}
EOF
src "$W/api-jdk" java/util/Patched.java <<'EOF'
package java.util;
public class Patched { public void here() {} public void notHere() {} }
EOF
src "$W/api-jdk" java/util/NoSuch.java <<'EOF'
package java.util;
public class NoSuch {}
EOF
# A package of a JDK module other than java.*: a class the JDK lacks there is no jar's to give.
src "$W/api-jdk" javax/crypto/OnlyInJar.java <<'EOF'
package javax.crypto;
public class OnlyInJar {}
EOF

# --- the stage ----------------------------------------------------------------------------------
# aosp-app.jar, first: Thing (abstract, so that viaInterface is found in its interface alone), and a
# Shadowed without the method.
src "$W/first" android/t/Thing.java <<'EOF'
package android.t;
public abstract class Thing extends Base implements Iface {
    public Thing() {}
    public void present() {}
    public int wrongReturn() { return 0; }
    void narrowed() {}
    public void widened() {}
    public void wasStatic() {}
    public int field;
    public long retyped;
    protected static class Nested { private Nested() {} }
}
EOF
src "$W/first" android/t/Shadowed.java <<'EOF'
package android.t;
public class Shadowed {}
EOF
src "$W/first" android/t/Reparented.java <<'EOF'
package android.t;
public class Reparented { public void viaInterface() {} }
EOF
# android-framework.jar, later: what Thing stands on, the Shadowed that is never loaded, the rest.
src "$W/later" android/t/Base.java <<'EOF'
package android.t;
public class Base { public void inherited() {} public int baseField; }
EOF
src "$W/later" android/t/Iface.java <<'EOF'
package android.t;
public interface Iface { void viaInterface(); int CONST = 1; }
EOF
src "$W/later" android/t/Shadowed.java <<'EOF'
package android.t;
public class Shadowed { public void onlyInLaterJar() {} }
EOF
src "$W/later" android/t/NotPublic.java <<'EOF'
package android.t;
class NotPublic { public void m() {} }
EOF
src "$W/later" android/t/Gone.java <<'EOF'
package android.t;
public class Gone {}
EOF
src "$W/later" android/t/Orphan.java <<'EOF'
package android.t;
public class Orphan extends Gone { public void m() {} }
EOF
# A java.* class in a jar of the class path is as good as absent: no class loader defines it.
src "$W/later-jdk" java/util/NoSuch.java <<'EOF'
package java.util;
public class NoSuch {}
EOF
src "$W/later-jdk" javax/crypto/OnlyInJar.java <<'EOF'
package javax.crypto;
public class OnlyInJar {}
EOF
src "$W/patch" java/util/Patched.java <<'EOF'
package java.util;
public class Patched { public void here() {} }
EOF

compile() {  # compile <src root> <out dir> [javac options...]
    local root="$1" out="$2"
    shift 2
    mkdir -p "$out"
    find "$root" -name '*.java' | sort > "$out.txt"
    "${BIN}javac" -nowarn -d "$out" "$@" @"$out.txt"
}
compile "$W/api" "$W/api.classes"
compile "$W/api-jdk" "$W/api.classes" --patch-module "java.base=$W/api-jdk"
compile "$W/later" "$W/later.classes"
compile "$W/later-jdk" "$W/later.classes" --patch-module "java.base=$W/later-jdk"
compile "$W/first" "$W/first.classes" -cp "$W/later.classes"
rm "$W/first.classes/android/t/Base.class" "$W/first.classes/android/t/Iface.class" 2> /dev/null || true
# Orphan's superclass is in no jar: the class cannot load.
rm "$W/later.classes/android/t/Gone.class"
mkdir -p "$W/stage/lib" "$W/empty"
compile "$W/patch" "$W/stage/lib/java_base_patch" --patch-module "java.base=$W/patch"
rm -f "$W/stage/lib/java_base_patch.txt"
"${BIN}jar" cf "$W/android.jar" -C "$W/api.classes" .
"${BIN}jar" cf "$W/stage/lib/aosp-app.jar" -C "$W/first.classes" .
"${BIN}jar" cf "$W/stage/lib/android-framework.jar" -C "$W/later.classes" .
for j in aosp-views aosp-resources aosp-graphics macapk-loader bcprov-jdk18on-1.79; do
    "${BIN}jar" cf "$W/stage/lib/$j.jar" -C "$W/empty" .
done

cat > "$W/expected.txt" <<'EOF'
C android/t/Absent
C android/t/NotPublic !access
C android/t/Orphan !loads android/t/Gone
C java/util/NoSuch
C javax/crypto/OnlyInJar
F android/t/Thing.goneField:J
F android/t/Thing.retyped:I
M android/t/Shadowed.onlyInLaterJar()V
M android/t/Thing$Nested.<init>()V !access
M android/t/Thing.<init>(I)V
M android/t/Thing.gone(I)V
M android/t/Thing.narrowed()V !access
M android/t/Thing.wasStatic()V !static
M android/t/Thing.wrongReturn()Ljava/lang/String;
M java/util/Objects.onlyOnAndroid(Ljava/lang/Object;)Z
M java/util/Patched.notHere()V
S android/t/Reparented !extends android/t/Base
S android/t/Reparented !extends android/t/Iface
EOF

fail() { echo "[selftest] FAILED: $*" >&2; exit 1; }
# The tool's own copy of the folder, so that the list it writes is not the repository's.
mkdir -p "$W/tool"
cp "$HERE/ApiSurface.java" "$HERE/run.sh" "$W/tool/"
run() { status=0; bash "$W/tool/run.sh" "$W/android.jar" "$W/stage" "$W/out" > "$W/run.log" 2>&1 || status=$?; }

run
[[ $status -eq 0 ]] || { cat "$W/run.log" >&2; fail "the first run, which writes the list, exited $status"; }
diff -u "$W/expected.txt" "$W/out/missing.txt" || fail "the lines written are not the expected ones"
[[ -f "$W/tool/missing.txt" ]] || fail "the first run did not write missing.txt"
grep -v '^#' "$W/tool/missing.txt" | diff -u "$W/expected.txt" - || fail "missing.txt as seeded"

run
[[ $status -eq 0 ]] || { cat "$W/run.log" >&2; fail "the same stage against its own list exited $status"; }
grep -q ': 0 new, 0 newly present' "$W/run.log" || fail "the same stage against its own list: $(tail -n 1 "$W/run.log")"

# A member the list does not have: the gate fails and names it. One the list has that resolves now:
# reported, no failure.
cp "$W/tool/missing.txt" "$W/seeded.txt"
grep -v -F 'M android/t/Thing.gone(I)V' "$W/seeded.txt" > "$W/tool/missing.txt"
run
[[ $status -eq 1 ]] || { cat "$W/run.log" >&2; fail "a member missing beyond the list exited $status, not 1"; }
grep -q -x -F 'NEW M android/t/Thing.gone(I)V' "$W/run.log" || fail "the member beyond the list is not named"
grep -q -F 'M android/t/Thing.gone(I)V' "$W/out/summary.md" || fail "summary.md does not name it"

{ cat "$W/seeded.txt"; printf 'M android/t/Thing.present()V\r\n\n# a comment\n'; } > "$W/tool/missing.txt"
run
[[ $status -eq 0 ]] || { cat "$W/run.log" >&2; fail "a member of the list that resolves now exited $status"; }
grep -q -x -F 'newly present M android/t/Thing.present()V' "$W/out/apicheck.txt" ||
    fail "the member gained is not reported"
grep -q ': 0 new, 1 newly present' "$W/run.log" || fail "counts: $(tail -n 1 "$W/run.log")"

status=0
bash "$W/tool/run.sh" "$W/android.jar" "$W/empty" "$W/out" > "$W/run.log" 2>&1 || status=$?
[[ $status -eq 2 ]] || { cat "$W/run.log" >&2; fail "a stage with no jars exited $status, not 2"; }

echo "[selftest] ALL PASSED"
