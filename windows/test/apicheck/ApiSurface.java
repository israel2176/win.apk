// ApiSurface.java -- which members of Android's public API would not link in Win.apk (README.md beside
// this file; run.sh calls it). An app is compiled against the SDK's android.jar: every public and
// protected class, method and field there is something its code may name, and on a device each one
// resolves. Here the class of that name is whichever staged jar has it first, and a member it lacks is
// a NoSuchMethodError, NoSuchFieldError or NoClassDefFoundError the moment an app reaches it. This
// resolves the whole API surface against the staged runtime as the JVM would, by name and descriptor,
// up the superclasses and the interfaces, and writes what does not resolve:
//
//   java ApiSurface.java [--jdk <java home>] [--known <missing.txt>] <android.jar> <stage>/lib <out file>
//
// <stage>/lib holds the jars the host gives an app's JVM (host/runtime_main.cpp, jvm_options), taken
// in its order, first jar first, and the classes patched into the JDK (java_base_patch,
// jdk_unsupported_patch), which with the JDK's own come before every jar, as the class loader asks
// its parent first (a class of java.* or of any other package a JDK module has, javax.crypto or
// org.w3c.dom, comes from there or from nowhere). The JDK is the one at --jdk (the stage's jre), else
// the one running this.
//
// The out file, one line each, sorted:
//
//   C owner                      a class nothing has
//   C owner !access              a class that is there but not public (IllegalAccessError)
//   C owner !loads absent        a class whose superclass or interface nothing has; it cannot load
//   S owner !extends super       a class that is not the API's subclass or implementor of super
//   M owner.name(desc)           a method nothing on the way up declares
//   M owner.name(desc) !access   a method found, but less accessible than the API's
//   M owner.name(desc) !static   a method found, static where the API's is not or the other way
//   F owner.name:desc            a field, with the same two notes
//
// The members of a class that is absent or cannot load are not listed: its C line stands for them.
// Synthetic members (bridges, what javac made up) are the stub compiler's, not the API's, and skipped.
//
// With --known the result is compared with that list (blank lines and lines starting with # are
// comments): a line missing now that the list does not have is printed as "NEW" and the exit status is
// 1; a line of the list that resolves now is printed as "newly present" and does not fail, so the
// list may only shrink. Exit status 2: the arguments or a file could not be read.
//
// No library: the class files are read here (names and access flags are all this needs).

import java.io.ByteArrayInputStream;
import java.io.DataInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.PrintWriter;
import java.net.URI;
import java.nio.charset.StandardCharsets;
import java.nio.file.FileSystem;
import java.nio.file.FileSystems;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

public class ApiSurface {
    static final int PUBLIC = 0x0001, PRIVATE = 0x0002, PROTECTED = 0x0004, STATIC = 0x0008, SYNTHETIC = 0x1000;

    /** The class path, in the host's order (scripts/ReflectScan.java has the same list). */
    static final String[] CLASS_PATH = {
        "aosp-app.jar", "aosp-views.jar", "aosp-resources.jar", "aosp-graphics.jar", "android-framework.jar",
        "macapk-loader.jar", "bcprov-jdk18on-1.79.jar",
    };
    /** The classes patched into the JDK's modules: before the JDK's own. */
    static final String[] PATCHES = {"java_base_patch", "jdk_unsupported_patch"};

    static final class Info {
        int access;
        String name, superName;
        final List<String> interfaces = new ArrayList<>();
        final Map<String, Integer> methods = new LinkedHashMap<>();  // name+desc -> access
        final Map<String, Integer> fields = new LinkedHashMap<>();   // name:desc -> access
    }

    /** What resolving needs of a class file: JVMS 4.1 up to the methods, attributes skipped. */
    static Info parse(byte[] bytes) throws IOException {
        DataInputStream in = new DataInputStream(new ByteArrayInputStream(bytes));
        if (in.readInt() != 0xCAFEBABE) throw new IOException("not a class file");
        in.readInt();
        int n = in.readUnsignedShort();
        Object[] pool = new Object[n];
        for (int i = 1; i < n; i++) {
            int tag = in.readUnsignedByte();
            switch (tag) {
                case 1 -> pool[i] = in.readUTF();
                case 7 -> pool[i] = in.readUnsignedShort();  // a class: the index of its name
                case 8, 16, 19, 20 -> in.skipBytes(2);
                case 15 -> in.skipBytes(3);
                case 3, 4, 9, 10, 11, 12, 17, 18 -> in.skipBytes(4);
                case 5, 6 -> { in.skipBytes(8); i++; }  // long and double take two entries
                default -> throw new IOException("constant pool tag " + tag);
            }
        }
        Info c = new Info();
        c.access = in.readUnsignedShort();
        c.name = (String) pool[(Integer) pool[in.readUnsignedShort()]];
        int sup = in.readUnsignedShort();
        c.superName = sup == 0 ? null : (String) pool[(Integer) pool[sup]];
        for (int i = in.readUnsignedShort(); i > 0; i--) {
            c.interfaces.add((String) pool[(Integer) pool[in.readUnsignedShort()]]);
        }
        for (int kind = 0; kind < 2; kind++) {
            for (int i = in.readUnsignedShort(); i > 0; i--) {
                int access = in.readUnsignedShort();
                String name = (String) pool[in.readUnsignedShort()];
                String desc = (String) pool[in.readUnsignedShort()];
                for (int a = in.readUnsignedShort(); a > 0; a--) {
                    in.skipBytes(2);
                    in.skipBytes(in.readInt());
                }
                if (kind == 0) c.fields.put(name + ":" + desc, access);
                else c.methods.put(name + desc, access);
            }
        }
        return c;
    }

    static final List<Path> patches = new ArrayList<>();
    static final List<ZipFile> path = new ArrayList<>();
    static FileSystem jrt;
    static final Map<String, Info> cache = new HashMap<>();
    static final Info ABSENT = new Info();

    /** The staged runtime's class of this name, as an app's class loader finds it; null when none. */
    static Info staged(String name) {
        Info i = cache.get(name);
        if (i == null) {
            try {
                byte[] b = bytes(name);
                i = b == null ? ABSENT : parse(b);
            } catch (IOException e) {
                throw new RuntimeException(name + ": " + e, e);
            }
            cache.put(name, i);
        }
        return i == ABSENT ? null : i;
    }

    static byte[] bytes(String name) throws IOException {
        for (Path d : patches) {
            Path p = d.resolve(name + ".class");
            if (Files.isRegularFile(p)) return Files.readAllBytes(p);
        }
        // The JDK's image by package: /packages/<package>/<module> links to the modules that have it.
        int slash = name.lastIndexOf('/');
        Path pkg = slash < 0 ? null : jrt.getPath("/packages", name.substring(0, slash).replace('/', '.'));
        if (pkg != null && Files.isDirectory(pkg)) {
            List<Path> modules;
            try (var s = Files.list(pkg)) { modules = s.toList(); }
            for (Path m : modules) {
                Path p = jrt.getPath("/modules", m.getFileName().toString(), name + ".class");
                if (Files.isRegularFile(p)) return Files.readAllBytes(p);
            }
            // A package of a JDK module is that module's alone: the class loader sends the name there
            // and never looks on the class path (BuiltinClassLoader.loadClassOrNull), so a jar's
            // javax.crypto or org.w3c.dom class the JDK lacks is a NoClassDefFoundError all the same.
            return null;
        }
        // No class loader defines a class of java.* from the class path ("Prohibited package name").
        if (name.startsWith("java/")) return null;
        for (ZipFile z : path) {
            ZipEntry e = z.getEntry(name + ".class");
            if (e != null) try (InputStream in = z.getInputStream(e)) { return in.readAllBytes(); }
        }
        return null;
    }

    /**
     * Every class and interface above the staged class, itself first, the superclasses before the
     * interfaces (the order JVMS 5.4.3.3 looks a method up in). Returns the name of the first one
     * nothing has, which keeps the class from loading, or null.
     */
    static String above(String name, Set<String> out) {
        String absent = null;
        List<String> interfaces = new ArrayList<>();
        for (String c = name; c != null; ) {
            Info i = staged(c);
            if (i == null) return c;
            out.add(c);
            interfaces.addAll(i.interfaces);
            c = i.superName;
        }
        for (int k = 0; k < interfaces.size(); k++) {
            String c = interfaces.get(k);
            if (out.contains(c)) continue;
            Info i = staged(c);
            if (i == null) {
                if (absent == null) absent = c;
                continue;
            }
            out.add(c);
            interfaces.addAll(i.interfaces);
        }
        return absent;
    }

    /** The note for a member found with this access where the API's has that one; "" when it serves. */
    static String note(int api, int found) {
        if (((api ^ found) & STATIC) != 0) return " !static";
        boolean ok = (found & PUBLIC) != 0 || (api & PUBLIC) == 0 && (found & PROTECTED) != 0;
        return ok ? "" : " !access";
    }

    static boolean api(int access) {
        return (access & (PUBLIC | PROTECTED)) != 0 && (access & SYNTHETIC) == 0;
    }

    static Set<String> scan(ZipFile sdk) throws IOException {
        Set<String> missing = new TreeSet<>();
        int classes = 0, members = 0;
        for (ZipEntry e : Collections.list(sdk.entries())) {
            String n = e.getName();
            if (!n.endsWith(".class") || n.startsWith("META-INF/") || n.endsWith("module-info.class")) continue;
            Info a;
            try (InputStream in = sdk.getInputStream(e)) { a = parse(in.readAllBytes()); }
            // A protected nested class is public in its own class file; the rest is not API.
            if ((a.access & PUBLIC) == 0 || (a.access & SYNTHETIC) != 0) continue;
            classes++;
            Info s = staged(a.name);
            if (s == null) { missing.add("C " + a.name); continue; }
            if ((s.access & PUBLIC) == 0) { missing.add("C " + a.name + " !access"); continue; }
            Set<String> up = new LinkedHashSet<>();
            String absent = above(a.name, up);
            if (absent != null) { missing.add("C " + a.name + " !loads " + absent); continue; }
            List<String> supers = new ArrayList<>(a.interfaces);
            if (a.superName != null) supers.add(0, a.superName);
            for (String i : supers) if (!up.contains(i)) missing.add("S " + a.name + " !extends " + i);
            for (Map.Entry<String, Integer> m : a.methods.entrySet()) {
                String key = m.getKey();
                if (!api(m.getValue()) || key.startsWith("<clinit>")) continue;
                members++;
                // A constructor is the class's own; nothing above stands in for it.
                Integer found = null;
                for (String c : key.startsWith("<init>") ? List.of(a.name) : up) {
                    found = staged(c).methods.get(key);
                    if (found != null) break;
                }
                String note = found == null ? "" : note(m.getValue(), found);
                if (found == null || !note.isEmpty()) missing.add("M " + a.name + "." + key + note);
            }
            for (Map.Entry<String, Integer> f : a.fields.entrySet()) {
                if (!api(f.getValue())) continue;
                members++;
                Integer found = null;
                for (String c : up) {
                    found = staged(c).fields.get(f.getKey());
                    if (found != null) break;
                }
                String note = found == null ? "" : note(f.getValue(), found);
                if (found == null || !note.isEmpty()) missing.add("F " + a.name + "." + f.getKey() + note);
            }
        }
        System.out.println("[apicheck] " + classes + " classes and " + members + " methods and fields of the API: "
                + missing.size() + " do not resolve");
        return missing;
    }

    static void usage() {
        System.err.println("usage: java ApiSurface.java [--jdk <java home>] [--known <missing.txt>]"
                + " <android.jar> <staged runtime>/lib <out file>");
        System.exit(2);
    }

    public static void main(String[] args) throws IOException {
        String jdk = null, known = null;
        int k = 0;
        for (; k + 1 < args.length && args[k].startsWith("--"); k += 2) {
            if (args[k].equals("--jdk")) jdk = args[k + 1];
            else if (args[k].equals("--known")) known = args[k + 1];
            else usage();
        }
        if (args.length - k != 3) usage();
        Path lib = Path.of(args[k + 1]);
        Set<String> missing;
        try {
            for (String p : PATCHES) if (Files.isDirectory(lib.resolve(p))) patches.add(lib.resolve(p));
            for (String j : CLASS_PATH) path.add(new ZipFile(lib.resolve(j).toFile()));
            // Another JDK's image is read with that JDK's own reader (its lib/jrt-fs.jar).
            jrt = jdk == null ? FileSystems.getFileSystem(URI.create("jrt:/"))
                              : FileSystems.newFileSystem(URI.create("jrt:/"), Map.of("java.home", jdk));
            System.out.println("[apicheck] the JDK's classes from "
                    + (jdk == null ? System.getProperty("java.home") : jdk)
                    + (patches.isEmpty() ? "" : ", patched by " + patches));
            try (ZipFile sdk = new ZipFile(args[k])) { missing = scan(sdk); }
        } catch (IOException | RuntimeException e) {
            System.err.println("[apicheck] " + e);
            System.exit(2);
            return;
        }
        try (PrintWriter out = new PrintWriter(Files.newBufferedWriter(Path.of(args[k + 2]), StandardCharsets.UTF_8))) {
            // '\n' on Windows too: the list is a checked-in file.
            for (String m : missing) out.print(m + "\n");
        }
        if (known == null) return;
        Set<String> list = new TreeSet<>();
        try {
            for (String line : Files.readAllLines(Path.of(known), StandardCharsets.UTF_8)) {
                line = line.strip();
                if (!line.isEmpty() && !line.startsWith("#")) list.add(line);
            }
        } catch (IOException e) {
            // Not status 1, which says a member was lost.
            System.err.println("[apicheck] " + e);
            System.exit(2);
        }
        int fresh = 0, gone = 0;
        for (String m : missing) if (!list.contains(m)) { System.out.println("NEW " + m); fresh++; }
        for (String m : list) if (!missing.contains(m)) { System.out.println("newly present " + m); gone++; }
        System.out.println("[apicheck] against " + known + " (" + list.size() + " lines): " + fresh + " new, "
                + gone + " newly present");
        if (fresh != 0) {
            System.out.println("[apicheck] FAILED: the API members marked NEW resolved when the list was written and no"
                    + " longer do");
            System.exit(1);
        }
    }
}
