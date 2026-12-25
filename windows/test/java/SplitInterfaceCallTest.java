// SplitInterfaceCallTest -- a class in one converted file calls a static method of an interface in
// another (Chrome's isolated feature splits, each converted alone, GitHub #492). The converter cannot
// see the interface, so the call carries a Methodref, which HotSpot refuses for an interface
// ("must be InterfaceMethodref constant") and ART does not. dalvik.system.BaseDexClassLoader puts the
// right tag before it defines the class.
//
//   javac -cp "macapk-loader.jar;android-framework.jar" -d out SplitInterfaceCallTest.java
//   java  -cp "macapk-loader.jar;android-framework.jar;out" SplitInterfaceCallTest
import java.io.ByteArrayInputStream;
import java.io.DataInputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

public final class SplitInterfaceCallTest {
    static int failures;

    static void check(String name, boolean ok) {
        System.out.println((ok ? "PASS " : "FAIL ") + name);
        if (!ok) failures++;
    }

    static void jar(Path jar, String entry, byte[] bytes) throws Exception {
        try (ZipOutputStream z = new ZipOutputStream(Files.newOutputStream(jar))) {
            z.putNextEntry(new ZipEntry(entry));
            z.write(bytes);
            z.closeEntry();
        }
    }

    /** The class as the converter writes it when it cannot see the interface: InterfaceMethodref -> Methodref. */
    static byte[] asConverted(byte[] b) throws Exception {
        byte[] out = b.clone();
        DataInputStream in = new DataInputStream(new ByteArrayInputStream(b));
        in.skipBytes(8);
        int count = in.readUnsignedShort();
        for (int i = 1; i < count; i++) {
            int at = b.length - in.available();
            int tag = in.readUnsignedByte();
            switch (tag) {
                case 1 -> in.skipBytes(in.readUnsignedShort());
                case 7, 8, 16, 19, 20 -> in.skipBytes(2);
                case 15 -> in.skipBytes(3);
                case 5, 6 -> { in.skipBytes(8); i++; }
                default -> in.skipBytes(4);
            }
            if (tag == 11) out[at] = 10;
        }
        return out;
    }

    static String call(ClassLoader l) {
        try {
            return (String) l.loadClass("split.Caller").getMethod("run").invoke(null);
        } catch (java.lang.reflect.InvocationTargetException e) {
            return String.valueOf(e.getCause());
        } catch (Exception | LinkageError e) {
            return e.toString();
        }
    }

    public static void main(String[] args) throws Exception {
        Path dir = Files.createTempDirectory("split-interface");
        try {
            Path src = dir.resolve("src"), out = dir.resolve("out");
            Files.createDirectories(src);
            Files.createDirectories(out);
            Files.writeString(src.resolve("Batch.java"),
                    "package base; public interface Batch { static String scoped() { return \"scoped\"; } }");
            Files.writeString(src.resolve("Caller.java"),
                    "package split; public class Caller { public static String run() { return base.Batch.scoped(); } }");
            int rc = javax.tools.ToolProvider.getSystemJavaCompiler().run(null, null, null, "-d", out.toString(),
                    src.resolve("Batch.java").toString(), src.resolve("Caller.java").toString());
            check("the two classes compile", rc == 0);
            Path base = dir.resolve("base.jar"), split = dir.resolve("split.jar");
            jar(base, "base/Batch.class", Files.readAllBytes(out.resolve("base/Batch.class")));
            jar(split, "split/Caller.class", asConverted(Files.readAllBytes(out.resolve("split/Caller.class"))));

            try (java.net.URLClassLoader b = new java.net.URLClassLoader(new java.net.URL[] {base.toUri().toURL()});
                 java.net.URLClassLoader plain =
                         new java.net.URLClassLoader(new java.net.URL[] {split.toUri().toURL()}, b)) {
                check("HotSpot refuses the call as converted", call(plain).contains("InterfaceMethodref"));
            }
            dalvik.system.VMRuntime.setProcessDataDirectory(dir.toString());
            try (dalvik.system.PathClassLoader b = new dalvik.system.PathClassLoader(base.toString(), null);
                 dalvik.system.PathClassLoader s = new dalvik.system.PathClassLoader(split.toString(), b)) {
                String got = call(s);
                System.out.println("  " + got);
                check("a split's own PathClassLoader runs it", "scoped".equals(got));
                check("and defines the class itself", s.loadClass("split.Caller").getClassLoader() == s);
            }
        } finally {
            try (var w = Files.walk(dir)) {
                w.sorted(java.util.Comparator.reverseOrder()).forEach(p -> p.toFile().delete());
            }
        }
        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        if (failures != 0) System.exit(1);
    }
}
