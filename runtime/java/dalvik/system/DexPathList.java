// dalvik.system.DexPathList -- ART's internal list of dex/native-lib elements
// that backs a BaseDexClassLoader (the `pathList` field). It is package-private
// in AOSP, but a number of plugin/hotfix frameworks (Tinker, RePlugin, etc.)
// reach it BY REFLECTION: they read BaseDexClassLoader.pathList, then mutate its
// `dexElements` / `nativeLibraryDirectories` arrays to inject patched code. A
// missing class makes those `Class.forName("dalvik.system.DexPathList")` /
// field-type lookups fail.
//
// AOSP shape we mirror (the fields the reflection-based hotfix tools name):
//   Object[] dexElements
//   List<File> nativeLibraryDirectories
//   plus String findLibrary(String) / getDexPaths() helpers.
//
// Mac.apk does not route real class loading through this object (BaseDexClassLoader
// is a URLClassLoader, so the live element list lives in URLClassLoader's
// internal ucp). This class therefore exists primarily so the TYPE resolves and
// the named fields are present for reflective probes; mutating its arrays does
// NOT redirect Mac.apk's loading (the hotfix would not take effect, but the
// reflective access succeeds instead of crashing the app at startup).
package dalvik.system;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

public final class DexPathList {

    /** AOSP field name. Reflective hotfix tools index/replace this array. We
     *  start it empty (our real loading is URLClassLoader-backed). */
    Element[] dexElements = new Element[0];

    /** AOSP field name (list of dirs searched for native libs). */
    List<File> nativeLibraryDirectories = new ArrayList<>();

    /** The librarySearchPath the loader was created with: what findLibrary
     *  searches. Not the list above, which is only there to be read. */
    private NativeLibraryPath nativeLibraries = new NativeLibraryPath(null);

    /** AOSP's Element: a code path, and the DexFile opened from it. The
     *  elements the loader was created with are what its URL class path already
     *  holds, their DexFile only the name and cookie ({@link #makeElement}); an
     *  element whose DexFile defines classes -- one that makeInMemoryDexElements
     *  made, or that a protector or hot-fix put into this list -- is searched by
     *  {@link #findClass}. */
    static class Element {
        final File path;
        final DexFile dexFile;

        Element(File path) { this(null, path); }

        /** AOSP: an element for an opened DexFile, and the zip it came from (or null). */
        public Element(DexFile dexFile, File dexZipPath) {
            this.dexFile = dexFile;
            this.path = dexZipPath;
        }

        /** AOSP: an element for an opened DexFile alone. */
        public Element(DexFile dexFile) { this(dexFile, null); }

        /** AOSP: the class from this element's DexFile, defined in {@code definingContext}; null when it has none. */
        public Class<?> findClass(String name, ClassLoader definingContext, List<Throwable> suppressed) {
            return dexFile != null ? dexFile.loadClassBinaryName(name, definingContext, suppressed) : null;
        }

        @Override public String toString() {
            if (dexFile == null) return "dex file \"" + path + "\"";
            return path == null ? dexFile.toString() : "zip file \"" + path + "\"";
        }
    }

    /** AOSP (API 27+, the path InMemoryDexClassLoader takes): one element per
     *  DEX buffer. Protectors call it themselves and put the elements into the
     *  app loader's {@code pathList.dexElements} (NetEase's libnesec, through JNI);
     *  {@link #findClass} then finds their classes. The buffers are converted
     *  together, as ART puts them in one class table. A buffer that does not
     *  convert is an IOException in {@code suppressedExceptions}, as ART's. */
    static Element[] makeInMemoryDexElements(java.nio.ByteBuffer[] dexFiles, List<java.io.IOException> suppressedExceptions) {
        if (dexFiles == null || dexFiles.length == 0) return new Element[0];
        DexFile dex;
        try {
            dex = new DexFile(dexFiles, null, null);
        } catch (java.io.IOException e) {
            System.err.println("[macapk] makeInMemoryDexElements: " + e);
            if (suppressedExceptions != null) suppressedExceptions.add(e);
            return new Element[0];
        }
        Element[] out = new Element[dexFiles.length];
        for (int i = 0; i < out.length; i++) out[i] = new Element(dex);
        System.err.println("[macapk] makeInMemoryDexElements: " + dexFiles.length + " buffer(s) -> " + dex);
        return out;
    }

    /** AOSP: the first element's class of this name. Only the elements whose
     *  DexFile defines classes are asked: the others are this loader's own URL class
     *  path, which BaseDexClassLoader searched before calling here. */
    public Class<?> findClass(String name, List<Throwable> suppressed) {
        Element[] els = dexElements;
        java.util.Set<DexFile> asked = null;
        for (Element e : els) {
            if (e == null || e.dexFile == null || !e.dexFile.definesClasses()) continue;
            if (els.length > 1) {
                if (asked == null) asked = java.util.Collections.newSetFromMap(new java.util.IdentityHashMap<>());
                if (!asked.add(e.dexFile)) continue;
            }
            Class<?> c = e.findClass(name, definingContext, suppressed);
            if (c != null) return c;
        }
        return null;
    }

    /** Whether any element's DexFile defines classes (else findClass has nothing to ask). */
    boolean hasDexFiles() {
        for (Element e : dexElements) {
            if (e != null && e.dexFile != null && e.dexFile.definesClasses()) return true;
        }
        return false;
    }

    /** AOSP: the loader this list defines its classes in. */
    private ClassLoader definingContext;

    DexPathList() {}

    DexPathList(ClassLoader definingContext, String dexPath,
                String librarySearchPath, File optimizedDirectory) {
        this.definingContext = definingContext;
        nativeLibraries = new NativeLibraryPath(librarySearchPath);
        nativeLibraryDirectories.addAll(nativeLibraries.directories());
        if (dexPath != null && !dexPath.isEmpty()) {
            List<Element> els = new ArrayList<>();
            for (String p : NativeLibraryPath.splitPathList(dexPath)) {
                if (!p.isEmpty()) els.add(makeElement(new File(p)));
            }
            dexElements = els.toArray(new Element[0]);
        }
    }

    /** AOSP's makeDexElements for one code path: a file with DEX code gets a
     *  DexFile, which native code reads the cookie of with no null check
     *  (SecNeo's libDexHelper, through JNI); one without (a resource-only
     *  split) or that is missing has none. */
    private static Element makeElement(File path) {
        return new Element(hasDexCode(path) ? DexFile.ofCodePath(path) : null, path);
    }

    private static boolean hasDexCode(File path) {
        if (path.getName().endsWith(".dex")) return path.isFile();
        if (!path.isFile()) return false;
        try (java.util.zip.ZipFile z = new java.util.zip.ZipFile(path)) {
            return z.getEntry("classes.dex") != null;
        } catch (java.io.IOException notAZip) {
            return false;
        }
    }

    /** AOSP: every element of a list has its DexFile, so elements moved into
     *  another loader's list bring their classes along (Yango's protector: the
     *  elements of an InMemoryDexClassLoader put into the app loader's). For a
     *  loader whose code paths were converted: {@code urls} are its jars. */
    void openDexFiles(java.net.URL[] urls) {
        List<Element> els = new ArrayList<>();
        for (java.net.URL u : urls) {
            if (u == null || !"file".equals(u.getProtocol())) continue;
            File jar;
            try {
                jar = new File(u.toURI());
            } catch (java.net.URISyntaxException | IllegalArgumentException e) {
                jar = new File(u.getPath());
            }
            els.add(new Element(DexFile.ofConvertedJar(jar, u), jar));
        }
        dexElements = els.toArray(new Element[0]);
    }

    /** AOSP DexPathList.addDexPath: append one element. */
    synchronized void addDexPath(String p) {
        Element[] n = java.util.Arrays.copyOf(dexElements, dexElements.length + 1);
        n[dexElements.length] = makeElement(new File(p));
        dexElements = n;
    }

    /** AOSP: lib<libraryName>.so of the first native-library directory that
     *  has it, or null. Only the loader's own librarySearchPath is searched
     *  here (NativeLibraryPath); the app's lib dir, which AOSP's list also
     *  holds, is AppClassLoader.findLibrary's, and BaseDexClassLoader.findLibrary
     *  asks both. */
    public String findLibrary(String libraryName) {
        File f = findLibraryFile(libraryName);
        return f == null ? null : f.getPath();
    }

    /** The same as a file the host can open: a library of a "<zip>!/<dir>"
     *  entry is copied out of the zip. */
    File findLibraryFile(String libraryName) {
        return nativeLibraries.find(libraryName);
    }

    /** AOSP: the configured dex code paths, joined. */
    public String getDexPaths() {
        StringBuilder sb = new StringBuilder();
        for (Object e : dexElements) {
            if (sb.length() > 0) sb.append(File.pathSeparator);
            sb.append(e);
        }
        return sb.toString();
    }

    @Override
    public String toString() {
        return "DexPathList[" + getDexPaths() + ",nativeLibraryDirectories="
                + nativeLibraryDirectories + "]";
    }
}
