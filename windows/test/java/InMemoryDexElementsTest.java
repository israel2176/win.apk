// InMemoryDexElementsTest -- DEX that native code hands to the runtime through
// DexPathList, as an app protector does it on a device (NetEase's libnesec:
// docs/research/packers.md, "Dynamically loaded DEX"):
//
//   * DexPathList.makeInMemoryDexElements(ByteBuffer[], List) gives one element
//     per buffer, each with a DexFile, and no error;
//   * the elements put into a PathClassLoader's pathList.dexElements (an
//     Element[], as AOSP's field is: the JNI lookup names that type) make their
//     classes load through that loader, defined in it;
//   * the buffer is read when a class is first asked for, not when the elements
//     are made: what its owner writes there afterwards (a protector restoring
//     the method bodies it extracted) is what the class gets;
//   * DexFile.getClassNameList(mCookie), ART's native that native code reaches
//     by name, lists the DexFile's classes;
//   * a loader whose list has no such element still answers
//     ClassNotFoundException.
//   * an InMemoryDexClassLoader, and a DexClassLoader whose converted jar was
//     deleted, load their own classes: from the jar they hold open;
//   * a class of a loader below an InMemoryDexClassLoader calls a static method
//     of an interface that loader has: the call's constant is put right;
//   * a DexFile's cookie goes with the DexFile: a loader nothing refers to is
//     collected with it.
//
// The DEX files are made here: one public class each, extending Object.
// Runs on any JVM:
//
//   javac -cp "<runtime>/lib/android-framework.jar;<runtime>/lib/macapk-loader.jar" -d out windows/test/java/InMemoryDexElementsTest.java
//   java  -cp "<runtime>/lib/android-framework.jar;<runtime>/lib/macapk-loader.jar;out" InMemoryDexElementsTest
//
// Prints ALL PASSED and exits 0 when every check passes.

import dalvik.system.DexFile;
import dalvik.system.InMemoryDexClassLoader;
import dalvik.system.PathClassLoader;

import java.lang.reflect.Array;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.zip.Adler32;

public final class InMemoryDexElementsTest {
    static int failures = 0;

    static void check(String what, boolean ok, Object detail) {
        System.out.println((ok ? "ok   " : "FAIL ") + what + (detail == null ? "" : ": " + detail));
        if (!ok) failures++;
    }

    /** A DEX 035 file defining one public class {@code descriptor} ("La/b/C;") that extends Object. */
    static byte[] dex(String descriptor) throws Exception {
        return dex(descriptor, 0x0001);
    }

    /** The same with the class's access flags given. */
    static byte[] dex(String descriptor, int accessFlags) throws Exception {
        String[] strings = {"Ljava/lang/Object;", descriptor};
        Arrays.sort(strings);  // string_ids are sorted; both are ASCII
        int objectIdx = strings[0].equals("Ljava/lang/Object;") ? 0 : 1;
        int classIdx = 1 - objectIdx;

        final int header = 0x70;
        int stringIds = header;                  // 2 x 4
        int typeIds = stringIds + 2 * 4;         // 2 x 4
        int classDefs = typeIds + 2 * 4;         // 1 x 32
        int data = classDefs + 32;
        // string_data_items: uleb128 length, MUTF-8 bytes, 0
        int[] stringOff = new int[2];
        ByteBuffer body = ByteBuffer.allocate(4096).order(ByteOrder.LITTLE_ENDIAN);
        body.position(data);
        for (int i = 0; i < 2; i++) {
            stringOff[i] = body.position();
            byte[] s = strings[i].getBytes(StandardCharsets.US_ASCII);
            body.put((byte) s.length);  // < 128
            body.put(s);
            body.put((byte) 0);
        }
        while (body.position() % 4 != 0) body.put((byte) 0);
        int mapOff = body.position();
        int[][] map = {
            {0x0000, 1, 0}, {0x0001, 2, stringIds}, {0x0002, 2, typeIds}, {0x0006, 1, classDefs},
            {0x2002, 2, stringOff[0]}, {0x1000, 1, mapOff},
        };
        body.putInt(map.length);
        for (int[] m : map) {
            body.putShort((short) m[0]).putShort((short) 0).putInt(m[1]).putInt(m[2]);
        }
        int fileSize = body.position();

        body.position(stringIds);
        body.putInt(stringOff[0]).putInt(stringOff[1]);
        body.putInt(0).putInt(1);  // type_ids: descriptor string indices, in string order
        body.position(classDefs);
        body.putInt(classIdx).putInt(accessFlags).putInt(objectIdx).putInt(0).putInt(-1).putInt(0).putInt(0).putInt(0);

        body.position(0);
        body.put("dex\n035\0".getBytes(StandardCharsets.US_ASCII));
        body.position(32);
        body.putInt(fileSize).putInt(header).putInt(0x12345678).putInt(0).putInt(0).putInt(mapOff);
        body.putInt(2).putInt(stringIds).putInt(2).putInt(typeIds);
        body.putInt(0).putInt(0).putInt(0).putInt(0).putInt(0).putInt(0);  // proto, field, method ids
        body.putInt(1).putInt(classDefs).putInt(fileSize - data).putInt(data);

        byte[] out = Arrays.copyOf(body.array(), fileSize);
        byte[] sha = MessageDigest.getInstance("SHA-1").digest(Arrays.copyOfRange(out, 32, fileSize));
        System.arraycopy(sha, 0, out, 12, 20);
        Adler32 adler = new Adler32();
        adler.update(out, 12, fileSize - 12);
        ByteBuffer.wrap(out).order(ByteOrder.LITTLE_ENDIAN).putInt(8, (int) adler.getValue());
        return out;
    }

    static ByteBuffer direct(byte[] b, int capacity) {
        ByteBuffer d = ByteBuffer.allocateDirect(capacity);
        d.put(b);
        d.flip();
        return d;
    }

    public static void main(String[] args) throws Exception {
        Class<?> pathListClass = Class.forName("dalvik.system.DexPathList");
        Class<?> elementClass = Class.forName("dalvik.system.DexPathList$Element");
        Method make = pathListClass.getDeclaredMethod("makeInMemoryDexElements", ByteBuffer[].class, List.class);
        make.setAccessible(true);

        // Two DEX files of the same size: the second replaces the first in its buffer later.
        byte[] first = dex("Lwinapk/test/Injected;");
        byte[] second = dex("Lwinapk/test/Restored;");
        check("the two DEX files have one size", first.length == second.length, first.length + " " + second.length);

        ByteBuffer a = direct(first, first.length);
        ByteBuffer b = direct(first, first.length);
        List<Object> suppressed = new ArrayList<>();
        Object elements = make.invoke(null, new ByteBuffer[] {a, b}, suppressed);
        check("makeInMemoryDexElements returns Element[]", elements.getClass() == Array.newInstance(elementClass, 0).getClass(),
              elements.getClass().getName());
        check("one element per buffer", Array.getLength(elements) == 2, Array.getLength(elements));
        check("no suppressed exception", suppressed.isEmpty(), suppressed);
        Field dexFileField = elementClass.getDeclaredField("dexFile");
        dexFileField.setAccessible(true);
        Object dexFile = dexFileField.get(Array.get(elements, 0));
        check("the element has a DexFile", dexFile != null, dexFile);

        // The owner rewrites the second buffer before any class is asked for.
        b.duplicate().put(second);

        PathClassLoader loader = new PathClassLoader("", InMemoryDexElementsTest.class.getClassLoader());
        Field pathListField = Class.forName("dalvik.system.BaseDexClassLoader").getDeclaredField("pathList");
        pathListField.setAccessible(true);
        Object pathList = pathListField.get(loader);
        Field dexElementsField = pathListClass.getDeclaredField("dexElements");
        dexElementsField.setAccessible(true);
        check("pathList.dexElements is an Element[]", dexElementsField.getType().getComponentType() == elementClass,
              dexElementsField.getType().getName());

        try {
            loader.loadClass("winapk.test.Injected");
            check("before the elements are added the class is not found", false, null);
        } catch (ClassNotFoundException expected) {
            check("before the elements are added the class is not found", true, null);
        }

        // What the protector does through JNI: old elements + new, written back.
        Object old = dexElementsField.get(pathList);
        int n = Array.getLength(old), m = Array.getLength(elements);
        Object joined = Array.newInstance(elementClass, n + m);
        for (int i = 0; i < m; i++) Array.set(joined, i, Array.get(elements, i));
        for (int i = 0; i < n; i++) Array.set(joined, m + i, Array.get(old, i));
        dexElementsField.set(pathList, joined);

        Class<?> injected = loader.loadClass("winapk.test.Injected");
        check("a class of the added elements loads", injected.getName().equals("winapk.test.Injected"), injected);
        check("it is defined in the loader whose list holds it", injected.getClassLoader() == loader,
              injected.getClassLoader());
        check("it extends Object", injected.getSuperclass() == Object.class, injected.getSuperclass());
        Class<?> restored = loader.loadClass("winapk.test.Restored");
        check("the class written into a buffer after the elements were made loads", restored.getClassLoader() == loader,
              restored);
        check("loadClass again gives the same class", loader.loadClass("winapk.test.Injected") == injected, null);

        Class<?> dexFileClass = Class.forName("dalvik.system.DexFile");
        Field cookieField = dexFileClass.getDeclaredField("mCookie");
        cookieField.setAccessible(true);
        Object cookie = cookieField.get(dexFile);
        check("mCookie is a long[]", cookie instanceof long[], cookie);
        Method names = dexFileClass.getDeclaredMethod("getClassNameList", Object.class);
        names.setAccessible(true);
        List<String> listed = Arrays.asList((String[]) names.invoke(null, cookie));
        check("getClassNameList(mCookie) lists the classes", listed.contains("winapk.test.Injected")
              && listed.contains("winapk.test.Restored"), listed);
        check("getClassNameList of no cookie is empty", ((String[]) names.invoke(null, (Object) null)).length == 0, null);

        try {
            loader.loadClass("winapk.test.Absent");
            check("a class no element has is not found", false, null);
        } catch (ClassNotFoundException expected) {
            check("a class no element has is not found", true, null);
        }

        // Yango's protector: the elements of an InMemoryDexClassLoader moved into the app loader's list.
        ClassLoader top = InMemoryDexElementsTest.class.getClassLoader();
        // Where the loader keeps its converted classes, as Boot sets it.
        dalvik.system.VMRuntime.setProcessDataDirectory(
                java.nio.file.Files.createTempDirectory("inmemory-dex-test").toString());
        Object moved = dexElementsField.get(pathListField.get(new InMemoryDexClassLoader(
                new ByteBuffer[] {direct(first, first.length), direct(second, second.length)}, top)));
        PathClassLoader app = new PathClassLoader("", top);
        dexElementsField.set(pathListField.get(app), moved);
        for (String name : new String[] {"winapk.test.Injected", "winapk.test.Restored"}) {
            Class<?> c = null;
            try {
                c = app.loadClass(name);
            } catch (ClassNotFoundException missing) {
                // reported below
            }
            check("an InMemoryDexClassLoader's element gives " + name + " to the loader it is moved to",
                  c != null && c.getClassLoader() == app, c);
        }
        dexFile = Array.getLength(moved) == 0 ? null : dexFileField.get(Array.get(moved, 0));
        listed = dexFile == null ? List.of() : java.util.Collections.list(((DexFile) dexFile).entries());
        check("its DexFile lists the classes", listed.contains("winapk.test.Injected")
              && listed.contains("winapk.test.Restored"), listed);

        // A class asked of the InMemoryDexClassLoader itself. Its converted jar is gone from the disk once
        // the loader has opened it, so the class is read from the open file, not by the jar's path.
        InMemoryDexClassLoader inMemory = new InMemoryDexClassLoader(
                new ByteBuffer[] {direct(first, first.length), direct(second, second.length)}, top);
        for (String name : new String[] {"winapk.test.Injected", "winapk.test.Restored"}) {
            Class<?> c = null;
            try {
                c = inMemory.loadClass(name);
            } catch (ClassNotFoundException missing) {
                // reported below
            }
            check("an InMemoryDexClassLoader loads " + name, c != null && c.getClassLoader() == inMemory, c);
        }
        try {
            inMemory.loadClass("winapk.test.Absent");
            check("a class its buffers do not have is not found", false, null);
        } catch (ClassNotFoundException expected) {
            check("a class its buffers do not have is not found", true, null);
        }

        // A DEX file's loader likewise, and after the app deleted the file's converted jar (its own
        // code cache, which it may clear): ART has a loader's dex files mapped from its construction.
        java.io.File dexFilePath = java.io.File.createTempFile("winapk-elements", ".dex");
        java.nio.file.Files.write(dexFilePath.toPath(), first);
        dalvik.system.DexClassLoader fromFile = new dalvik.system.DexClassLoader(dexFilePath.getPath(), null, null, top);
        for (java.net.URL u : fromFile.getURLs()) new java.io.File(u.toURI()).delete();
        Class<?> ofFile = null;
        try {
            ofFile = fromFile.loadClass("winapk.test.Injected");
        } catch (ClassNotFoundException missing) {
            // reported below
        }
        check("a DexClassLoader loads its class with the converted jar deleted",
              ofFile != null && ofFile.getClassLoader() == fromFile, ofFile);

        // A class of a child loader calls a static method of an interface an InMemoryDexClassLoader above
        // it has. Converted apart from the interface, the call carries a Methodref, which HotSpot refuses
        // for an interface; the child reads what the owner is from the jar the parent holds open and
        // puts the tag right. The interface here has no such method, so the call then ends as it does
        // on ART, NoSuchMethodError.
        InMemoryDexClassLoader holder = new InMemoryDexClassLoader(
                direct(dex("Lwinapk/test/Batch;", 0x0601), 512), top);  // public abstract interface
        check("the parent's class is an interface", holder.loadClass("winapk.test.Batch").isInterface(), null);
        java.nio.file.Path work = java.nio.file.Files.createTempDirectory("winapk-elements-call");
        java.nio.file.Files.createDirectories(work.resolve("src"));
        java.nio.file.Files.writeString(work.resolve("src/Batch.java"),
                "package winapk.test; public interface Batch { static String scoped() { return \"scoped\"; } }");
        java.nio.file.Files.writeString(work.resolve("src/Caller.java"),
                "package winapk.test; public class Caller { public static String run() { return Batch.scoped(); } }");
        int rc = javax.tools.ToolProvider.getSystemJavaCompiler().run(null, null, null,
                "-d", work.resolve("out").toString(),
                work.resolve("src/Batch.java").toString(), work.resolve("src/Caller.java").toString());
        check("the caller compiles", rc == 0, null);
        byte[] caller = java.nio.file.Files.readAllBytes(work.resolve("out/winapk/test/Caller.class"));
        for (int i = 1, at = 10, count = (caller[8] & 0xff) << 8 | (caller[9] & 0xff); i < count; i++) {
            int tag = caller[at] & 0xff;
            if (tag == 11) caller[at] = 10;  // InterfaceMethodref -> Methodref, as the converter writes it
            switch (tag) {
                case 1 -> at += 3 + ((caller[at + 1] & 0xff) << 8 | (caller[at + 2] & 0xff));
                case 7, 8, 16, 19, 20 -> at += 3;
                case 15 -> at += 4;
                case 5, 6 -> { at += 9; i++; }
                default -> at += 5;
            }
        }
        java.io.File callerJar = work.resolve("caller.jar").toFile();
        try (java.util.zip.ZipOutputStream z =
                     new java.util.zip.ZipOutputStream(new java.io.FileOutputStream(callerJar))) {
            z.putNextEntry(new java.util.zip.ZipEntry("winapk/test/Caller.class"));
            z.write(caller);
            z.closeEntry();
        }
        try (PathClassLoader child = new PathClassLoader(callerJar.getPath(), holder)) {
            Throwable thrown = null;
            try {
                child.loadClass("winapk.test.Caller").getMethod("run").invoke(null);
            } catch (java.lang.reflect.InvocationTargetException e) {
                thrown = e.getCause();
            }
            check("a call to an interface of an InMemoryDexClassLoader above is linked as an interface's",
                  thrown instanceof NoSuchMethodError, thrown);
        }
        try (var w = java.nio.file.Files.walk(work)) {
            w.sorted(java.util.Comparator.reverseOrder()).forEach(p -> p.toFile().delete());
        }

        // ART frees a DexFile's cookie with the DexFile: a loader nothing refers to goes, with its
        // DexFile and the jar that holds open. One still referred to keeps its cookie.
        Object keptEls = dexElementsField.get(pathListField.get(fromFile));
        Object keptCookie = cookieField.get(dexFileField.get(Array.get(keptEls, 0)));
        Object goneEls = dexElementsField.get(pathListField.get(inMemory));
        Object goneDexFile = dexFileField.get(Array.get(goneEls, 0));
        Object goneCookie = cookieField.get(goneDexFile);
        check("a live DexFile's cookie lists its classes",
              Arrays.asList((String[]) names.invoke(null, goneCookie)).contains("winapk.test.Injected"), null);
        java.lang.ref.WeakReference<Object> goneLoader = new java.lang.ref.WeakReference<>(inMemory);
        java.lang.ref.WeakReference<Object> goneFile = new java.lang.ref.WeakReference<>(goneDexFile);
        inMemory = null;
        goneEls = null;
        goneDexFile = null;
        for (int i = 0; i < 50 && (goneLoader.get() != null || goneFile.get() != null); i++) {
            System.gc();
            Thread.sleep(20);
        }
        check("a loader nothing refers to is collected", goneLoader.get() == null, null);
        check("and its DexFile with it", goneFile.get() == null, null);
        check("whose cookie then names no DexFile", ((String[]) names.invoke(null, goneCookie)).length == 0, null);
        check("a loader still referred to keeps its DexFile's cookie",
              Arrays.asList((String[]) names.invoke(null, keptCookie)).contains("winapk.test.Injected"), fromFile);
        dexFilePath.delete();

        // Every element of a file with DEX code has a DexFile with a cookie, which SecNeo's packer reads
        // through JNI with no null check; a file without (a resource-only split) has none.
        java.io.File apk = java.io.File.createTempFile("winapk-elements", ".apk");
        java.io.File split = java.io.File.createTempFile("winapk-elements", "-split.apk");
        zip(apk, "classes.dex", first);
        zip(split, "resources.arsc", new byte[4]);
        PathClassLoader own = new AppLike(java.util.Arrays.asList(apk.getPath(), split.getPath()), top);
        Object els = dexElementsField.get(pathListField.get(own));
        check("the app loader's elements are its APKs", Array.getLength(els) == 2, Array.getLength(els));
        DexFile base = (DexFile) dexFileField.get(Array.get(els, 0));
        java.lang.reflect.Field mCookie = DexFile.class.getDeclaredField("mCookie");
        mCookie.setAccessible(true);
        check("base.apk's element has a DexFile named after it, with a cookie", base != null
              && apk.getPath().equals(base.getName()) && mCookie.get(base) != null, base);
        check("a split without code has no DexFile", dexFileField.get(Array.get(els, 1)) == null, null);
        apk.delete();
        split.delete();

        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }

    /** A loader made as the app's own is: code paths, its classes elsewhere (AppClassLoader). */
    private static final class AppLike extends PathClassLoader {
        AppLike(List<String> codePaths, ClassLoader parent) { super(new java.net.URL[0], codePaths, parent); }
    }

    private static void zip(java.io.File f, String entry, byte[] bytes) throws java.io.IOException {
        try (java.util.zip.ZipOutputStream z = new java.util.zip.ZipOutputStream(new java.io.FileOutputStream(f))) {
            z.putNextEntry(new java.util.zip.ZipEntry(entry));
            z.write(bytes);
            z.closeEntry();
        }
    }
}
