// PairipRegistryHeuristicTest -- checks ClassFileRewriter.collectPairipRegistryWirings
// only wires an extracted "$NNN" sibling when its first parameter is the class
// itself (the moved method body, receiver-first), and SKIPS a "$NNN" whose first
// parameter is the superclass -- pairip's checkcast+invokespecial super call-site
// helper. Wiring that helper ran only super.onCreate() and dropped the app's own
// body (Weather XL, issue #229).
//
//   javac -cp <runtime>/lib/macapk-loader.jar -d out windows/test/java/PairipRegistryHeuristicTest.java
//   java  -cp "<runtime>/lib/macapk-loader.jar;out" PairipRegistryHeuristicTest
//
// Exits 0 when every check passes, 1 otherwise.

import com.macapk.loader.ClassFileRewriter;
import com.macapk.loader.ClassFileRewriter.PairipWiring;

import java.io.InputStream;
import java.io.ByteArrayOutputStream;
import java.util.List;

public final class PairipRegistryHeuristicTest {

    static int failures = 0;

    static void check(boolean ok, String what) {
        System.out.println((ok ? "ok   " : "FAIL ") + what);
        if (!ok) failures++;
    }

    static byte[] classBytes(String binaryName) throws Exception {
        try (InputStream in = PairipRegistryHeuristicTest.class.getClassLoader()
                .getResourceAsStream(binaryName.replace('.', '/') + ".class")) {
            if (in == null) throw new IllegalStateException("no bytes for " + binaryName);
            ByteArrayOutputStream bos = new ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            int n;
            while ((n = in.read(buf)) > 0) bos.write(buf, 0, n);
            return bos.toByteArray();
        }
    }

    public static void main(String[] args) throws Exception {
        // A protected method whose only extracted sibling takes the class itself
        // first == the real moved body: it MUST be wired.
        List<PairipWiring> self = ClassFileRewriter.collectPairipRegistryWirings(
                classBytes("SelfBodyClass"), "SelfBodyClass");
        check(self.size() == 1, "self-body: exactly one wiring (got " + self.size() + ")");
        if (self.size() == 1) {
            check("foo$1".equals(self.get(0).extractedMethod),
                  "self-body: wired to foo$1 (got " + self.get(0).extractedMethod + ")");
        }

        // A protected method whose only extracted sibling takes the SUPERCLASS
        // first == a super call-site helper: it must NOT be wired (defer to the VM).
        List<PairipWiring> sup = ClassFileRewriter.collectPairipRegistryWirings(
                classBytes("SuperHelperClass"), "SuperHelperClass");
        check(sup.isEmpty(), "super-helper: no wiring (got " + sup.size() + ")");

        System.out.println(failures == 0 ? "ALL PASSED" : (failures + " FAILED"));
        System.exit(failures == 0 ? 0 : 1);
    }
}

// --- crafted pairip-shaped inputs (receiver-first static siblings) --------------

class RegBase {}

class RegHolder {  // the obfuscated registry: Method fields set at runtime
    static java.lang.reflect.Method f;
}

// foo() has the pairip indirection shape (getstatic Method field + Method.invoke);
// its extracted sibling foo$1 takes the class itself first -> the real body.
class SelfBodyClass extends RegBase {
    void foo() {
        try { RegHolder.f.invoke(this, new Object[0]); } catch (Throwable t) { /* unused */ }
    }
    static void foo$1(SelfBodyClass self) { /* moved body */ }
}

// bar() has the same indirection shape, but its only extracted sibling bar$1 takes
// the SUPERCLASS first -> a super call-site helper, not the moved body.
class SuperHelperClass extends RegBase {
    void bar() {
        try { RegHolder.f.invoke(this, new Object[0]); } catch (Throwable t) { /* unused */ }
    }
    static void bar$1(RegBase sup) { /* super call-site helper */ }
}
