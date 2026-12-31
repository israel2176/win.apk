// dalvik.system.BaseDexClassLoader -- in AOSP this is the common superclass of
// PathClassLoader (the app's own loader) and DexClassLoader, sitting between
// java.lang.ClassLoader and those subclasses. Apps + the NDK GameActivity SDK
// (SmashHit) reference it by name and sometimes cast getClassLoader() to it to
// read findLibrary()/getLdLibraryPath(). A missing class threw
// NoClassDefFoundError during onCreate.
//
// Mac.apk's real loader is a URLClassLoader chain, so we slot BaseDexClassLoader
// in as a URLClassLoader subclass; AppClassLoader (our PathClassLoader analogue)
// and DexClassLoader both extend it, so getClassLoader() IS-A BaseDexClassLoader
// and the casts succeed.
package dalvik.system;

import java.io.File;
import java.net.MalformedURLException;
import java.net.URL;
import java.net.URLClassLoader;

public class BaseDexClassLoader extends URLClassLoader {
    // Parallel-capable. ART never serializes a whole class loader: classes load
    // under per-class locks. On HotSpot, a loader that does not register gets
    // getClassLoadingLock(name) == the loader itself, so every thread loading
    // ANY class waits on one lock (JFR on WhatsApp: 718 waits, the UI thread
    // up to 695 ms). Each class up the chain to URLClassLoader must register.
    static { ClassLoader.registerAsParallelCapable(); }

    /** AOSP: {@code private final DexPathList pathList}. Native code and
     *  hotfix/safe-mode SDKs name it directly (JNI GetFieldID with
     *  "Ldalvik/system/DexPathList;", or reflection): ByteDance's SafeModeSdk
     *  LoaderNativeBridge.getSafeModeClassNative died with NoSuchFieldError
     *  here (issue #105). Real loading stays URLClassLoader-backed; see
     *  DexPathList for what the object does and does not mirror. */
    private final DexPathList pathList;

    private static String urlsToDexPath(URL[] urls) {
        StringBuilder sb = new StringBuilder();
        if (urls != null) for (URL u : urls) {
            if (u == null || !"file".equals(u.getProtocol())) continue;
            if (sb.length() > 0) sb.append(File.pathSeparator);
            sb.append(u.getPath());
        }
        return sb.toString();
    }

    /** AOSP signature. dexPath is a colon-separated list of code paths;
     *  optimizedDirectory is ignored; librarySearchPath is where findLibrary
     *  looks first (DexPathList, NativeLibraryPath). */
    public BaseDexClassLoader(String dexPath, File optimizedDirectory,
                              String librarySearchPath, ClassLoader parent) {
        super(buildUrls(dexPath), parent);
        pathList = new DexPathList(this, dexPath, librarySearchPath, optimizedDirectory);
        // ART searches a loader's JNI libraries in path-sorted order; see
        // ArtJniLibraryOrder. Before anything can load through this loader.
        ArtJniLibraryOrder.apply(this);
    }

    /** The app's own loader (AppClassLoader): {@code urls} are its converted
     *  classes, {@code codePaths} the installed APKs as the device names them,
     *  which its elements are (LoadedApk.makePaths: base first, then the splits). */
    protected BaseDexClassLoader(URL[] urls, java.util.List<String> codePaths, ClassLoader parent) {
        super(urls, parent);
        pathList = new DexPathList(this, null, null, null);
        for (String p : codePaths) pathList.addDexPath(p);
        ArtJniLibraryOrder.apply(this);
    }

    /** Internal constructor used by subclasses that already have URL[] form
     *  (the no-dex DexClassLoader path). */
    protected BaseDexClassLoader(URL[] urls, ClassLoader parent) {
        super(urls, parent);
        pathList = new DexPathList(this, urlsToDexPath(urls), null, null);
        ArtJniLibraryOrder.apply(this);
    }

    /** The same for a subclass that converts its dex itself and was given a
     *  librarySearchPath (DexClassLoader, InMemoryDexClassLoader). */
    protected BaseDexClassLoader(URL[] urls, String librarySearchPath, ClassLoader parent) {
        super(urls, parent);
        pathList = new DexPathList(this, null, librarySearchPath, null);
        pathList.openDexFiles(urls);
        for (DexPathList.Element e : pathList.dexElements) holdJar(e.dexFile);
        ArtJniLibraryOrder.apply(this);
    }

    /** The JVM resolves a class reference through this one-argument form
     *  (SystemDictionary calls ClassLoader.loadClass(String)); delegation
     *  from a child loader comes through loadClass(String, boolean) instead,
     *  so only a lookup that failed everywhere, asked for by the JVM or by
     *  code, reaches the catch: there, a catch type the JVM is resolving
     *  during exception dispatch gets a placeholder that never matches, ART's
     *  rule for a catch clause whose class does not exist. Anything else stays
     *  not found. See UnresolvedCatchTypes. */
    @Override
    public Class<?> loadClass(String name) throws ClassNotFoundException {
        try {
            return loadClass(name, false);
        } catch (ClassNotFoundException notFound) {
            Class<?> placeholder = UnresolvedCatchTypes.placeholderFor(this, binaryName(name));
            if (placeholder != null) return placeholder;
            throw notFound;
        }
    }

    /** ART accepts a SLASH-separated class name here; HotSpot does not. On a
     *  device, BaseDexClassLoader.findClass reaches DexFile_defineClassNative
     *  (art/runtime/native/dalvik_system_DexFile.cc:490), which looks the name
     *  up through DotToDescriptor (art/libdexfile/dex/descriptors_names.cc:196)
     *  -- "replace '.' with '/', wrap in L...;" -- so "a/b/C" and "a.b.C" name
     *  the same class. HotSpot's URLClassLoader finds the ".class" entry for a
     *  slash name (it only rewrites dots) and then refuses it in defineClass
     *  with NoClassDefFoundError("IllegalName: a/b/C").
     *
     *  Real code relies on the ART spelling. The Firebase C++ SDK caches its
     *  Java helpers as embedded DEX files, opens them with
     *  new DexClassLoader(...) and calls loadClass with the JNI name it was
     *  given (firebase-cpp-sdk app/src/util_android.cc, FindClassInFiles:
     *  "jstring class_name_object = env->NewStringUTF(class_name)" on the
     *  non-desktop path; only the desktop path replaces the separator).
     *  Measured on Temple Run 2: Remote Config's
     *  com/google/firebase/remoteconfig/internal/cpp/JniConfigUpdateListener
     *  was found in the converted jar and then rejected, so
     *  FirebaseRemoteConfig was never created and the game's boot threw a
     *  NullReferenceException (v1.0.1635). AppClassLoader has done the same
     *  normalisation in its own override for a long time; this puts it where
     *  every DexClassLoader / PathClassLoader inherits it. A binary name never
     *  contains '/', so no name that worked before can change meaning. */
    @Override
    protected Class<?> loadClass(String name, boolean resolve) throws ClassNotFoundException {
        String bn = binaryName(name);
        if (bn != null && bn.length() > 1 && bn.charAt(0) == '[') {
            Class<?> a = bootClasspathArray(bn);
            if (a != null) return a;
        }
        return super.loadClass(bn, resolve);
    }

    /** The class-file bytes this loader defined {@code binaryName} from (or
     *  bytes with the same methods and exception tables), or null: what
     *  UnresolvedCatchTypes reads a method's exception table from. Only asked
     *  after a failed lookup. This loader's converted jars, then the DEX files
     *  that defined classes into it (DexFile.loadClass). AppClassLoader adds
     *  classes.jar, its lazy DEX source and its define-time rewrites. */
    protected byte[] macapkClassBytes(String binaryName) {
        String slash = binaryName.replace('.', '/');
        for (DexFile d : dexFileSources) {
            byte[] b = d.macapkClassBytes(slash);
            if (b != null) return b;
        }
        URL u = findResource(slash + ".class");
        if (u == null) return null;
        byte[] held = heldClassBytes(u, slash);
        if (held != null) return held;
        try (java.io.InputStream in = u.openStream()) {
            return in.readAllBytes();
        } catch (java.io.IOException e) {
            return null;
        }
    }

    /** Defines UnresolvedCatchTypes' placeholder class under this loader's
     *  per-class lock; a class another thread defined first wins. */
    final Class<?> macapkDefinePlaceholder(String binaryName, byte[] bytes) {
        synchronized (getClassLoadingLock(binaryName)) {
            Class<?> c = findLoadedClass(binaryName);
            if (c != null) return c;
            return defineClass(binaryName, bytes, 0, bytes.length);
        }
    }

    /** The DexFiles that defined classes into this loader (defineClassFromDexFile),
     *  for {@link #macapkClassBytes}. A handful per app: one per DEX file or
     *  buffer, however many classes each defines. */
    private final java.util.Set<DexFile> dexFileSources =
            java.util.Collections.newSetFromMap(new java.util.concurrent.ConcurrentHashMap<>());


    /** ART answers loadClass("[B") and HotSpot does not. Every ART loader chain
     *  ends at java.lang.BootClassLoader, whose findClass is
     *  {@code return Class.classForName(name, false, null);}
     *  (libcore ojluni/src/main/java/java/lang/ClassLoader.java, class
     *  BootClassLoader), and Class_classForName turns the binary name into a
     *  descriptor (DotToDescriptor) and calls ClassLinker::FindClass, which builds
     *  array classes (art/runtime/native/java_lang_Class.cc: "This is especially
     *  handy for array types"). So on a device {@code loader.loadClass("[B")}
     *  returns byte[].class for any app loader, through the parent delegation in
     *  ClassLoader.loadClass. HotSpot's ClassLoader.loadClass only ever loads
     *  class FILES, so the same call threw ClassNotFoundException.
     *
     *  Real code relies on it: Chromium's jni_zero resolves every class through
     *  {@code g_class_loader->loadClass(env, j_class_name)} (third_party/jni_zero/
     *  jni_zero.cc DefaultClassResolver, chosen precisely because FindClass on a
     *  native thread sees only the boot loader), and its array helpers ask for
     *  "[B". Measured on Reddit 2026.21.0: Cronet's ThreadPoolForeg thread hit
     *  "jni_zero.cc:38 Failed to find class [B" and the CHECK aborted the process
     *  (Trace/BPT trap) shortly after the first screen.
     *
     *  The answer mirrors the BOOT class path only, as ART's does: a primitive
     *  element, or an element the boot class path holds (here: the loader that
     *  defined the framework, i.e. JDK + android.*). An array of an APP class is
     *  NOT answered here -- ART's BootClassLoader cannot see app classes either,
     *  and the app's own DexPathList holds no array classes -- so it keeps its
     *  old ClassNotFoundException. An element that THIS loader resolves to a
     *  different class (an app's child-first copy of a class our framework jar
     *  also carries, e.g. the GMS family) is rejected for the same reason: on a
     *  device that class is not on the boot class path at all. */
    private Class<?> bootClasspathArray(String bn) {
        int dims = 0;
        while (dims < bn.length() && bn.charAt(dims) == '[') dims++;
        String elem = bn.substring(dims);
        ClassLoader boot = BaseDexClassLoader.class.getClassLoader();
        try {
            if (elem.length() == 1) {
                // "BCDFIJSZ"; Class.forName validates the descriptor itself.
                return Class.forName(bn, false, boot);
            }
            if (elem.length() > 2 && elem.charAt(0) == 'L'
                    && elem.charAt(elem.length() - 1) == ';') {
                String elemName = elem.substring(1, elem.length() - 1);
                Class<?> bootElem = Class.forName(elemName, false, boot);
                Class<?> mine = loadClass(elemName, false);
                if (mine != bootElem) return null;
                return Class.forName(bn, false, boot);
            }
        } catch (ClassNotFoundException | LinkageError notOnBootClasspath) {
            // ART: BootClassLoader.findClass threw; ClassLoader.loadClass then asks
            // this loader's own findClass, which cannot define an array class.
        }
        return null;
    }

    @Override
    protected Class<?> findClass(String name) throws ClassNotFoundException {
        String bn = binaryName(name);
        String slash = bn.replace('.', '/');
        URL u = findResource(slash + ".class");
        if (u != null) {
            byte[] raw = heldClassBytes(u, slash);
            if (raw == null) {
                try (java.io.InputStream in = openTracked(u)) {
                    raw = in.readAllBytes();
                } catch (java.io.IOException e) {
                    // The class is on the class path and its jar cannot be opened by path (removed since
                    // the loader opened it): URLClassLoader.findClass below reads it from the open file.
                }
            }
            if (raw != null) {
                byte[] b = fixInterfaceMethodrefs(raw);
                return defineClass(bn, b, 0, b.length);
            }
        }
        try {
            return super.findClass(bn);
        } catch (ClassNotFoundException notOnUrls) {
            // ART's findClass is pathList.findClass: elements put into
            // pathList.dexElements after the loader was made (a protector's
            // makeInMemoryDexElements, a hot-fix's DexClassLoader elements)
            // define their classes here.
            if (pathList == null || !pathList.hasDexFiles()) throw notOnUrls;
            Class<?> c = pathList.findClass(bn, null);
            if (c == null) throw notOnUrls;
            return c;
        }
    }

    /** The DexFiles over this loader's own converted jars, by the jar's URL. Each holds its jar open, as
     *  ART keeps a loader's dex files mapped: the one of an in-memory dex, or of a conversion that
     *  dropped a class, is unlinked once it is open ({@link #macapkOpenNow}), and a jar: URL of it,
     *  which opens the file again by path, then reads nothing. A class's bytes are read from here. Not
     *  from pathList's elements, which are the app's to move and replace. */
    private final java.util.concurrent.ConcurrentHashMap<String, DexFile> heldJars =
            new java.util.concurrent.ConcurrentHashMap<>();

    private void holdJar(DexFile d) {
        String jar = d == null ? null : d.macapkJarUrl();
        if (jar != null) heldJars.put(jar, d);
    }

    /** The bytes of class file {@code slashName} at {@code u}, a URL the class path answered with, when
     *  its jar is one of {@link #heldJars}; null for any other, and when the jar does not give them. */
    private byte[] heldClassBytes(URL u, String slashName) {
        if (heldJars.isEmpty() || !"jar".equals(u.getProtocol())) return null;
        String inJar = u.getFile();  // "file:/dir/x.jar!/a/b/C.class"
        int bang = inJar.lastIndexOf("!/");
        DexFile d = bang < 0 ? null : heldJars.get(inJar.substring(0, bang));
        return d == null ? null : d.macapkClassBytes(slashName);
    }

    /** The jar files {@link #findClass} read classes from: a jar: URL's file stays open in the JDK's
     *  cache, so {@link #close} closes them, as URLClassLoader does for getResourceAsStream's. */
    private final java.util.Set<java.util.jar.JarFile> openJars = new java.util.HashSet<>();

    private java.io.InputStream openTracked(URL u) throws java.io.IOException {
        java.net.URLConnection c = u.openConnection();
        if (c instanceof java.net.JarURLConnection j) {
            java.util.jar.JarFile f = j.getJarFile();
            synchronized (openJars) { openJars.add(f); }
        }
        return c.getInputStream();
    }

    @Override
    public void close() throws java.io.IOException {
        super.close();
        synchronized (openJars) {
            for (java.util.jar.JarFile f : openJars) f.close();
            openJars.clear();
        }
    }

    /** Owner internal name -> is it an interface, as this loader sees it. */
    private final java.util.concurrent.ConcurrentHashMap<String, Boolean> ifaceMemo =
            new java.util.concurrent.ConcurrentHashMap<>();

    /**
     * {@code raw} with each CONSTANT_Methodref whose owner is an INTERFACE
     * retagged CONSTANT_InterfaceMethodref (both entries are a tag plus two u2,
     * so the bytes are changed in place and nothing moves).
     *
     * The DEX converter picks the tag from its class-hierarchy oracle, which
     * sees only the DEX files of its own session. A protector that writes the
     * app's code out as several files and adds them one per conversion leaves
     * each session blind to interfaces in the others, and the oracle answers
     * "not an interface". An invokestatic of an interface's static method then
     * carries a Methodref, which HotSpot rejects at resolution: measured on
     * Govee (Virbox), androidx.compose EmptyMeasurePolicy in one file calls
     * MeasureScope.layout$default in another -- "must be InterfaceMethodref
     * constant". An isolated feature split (Chrome) is converted alone as well:
     * its ChildProcessConnection code calls the base's static
     * ScopedServiceBindingBatch.scoped(). ART does not care about the tag. A Methodref naming an
     * interface is never right on the JVM (JVMS 5.4.3.3), and an
     * invoke-interface already carries the right tag, so retagging cannot break
     * a call that worked.
     */
    protected final byte[] fixInterfaceMethodrefs(byte[] b) {
        try {
            if (b == null || b.length < 10 || readU2(b, 0) != 0xCAFE) return b;
            int count = readU2(b, 8);
            int[] off = new int[count];
            int[] classNameIdx = new int[count];
            int[] utf8Off = new int[count];
            int pos = 10;
            for (int i = 1; i < count; i++) {
                int tag = b[pos] & 0xff;
                off[i] = pos;
                switch (tag) {
                    case 1: utf8Off[i] = pos; pos += 3 + readU2(b, pos + 1); break;
                    case 7: classNameIdx[i] = readU2(b, pos + 1); pos += 3; break;
                    case 8: case 16: case 19: case 20: pos += 3; break;
                    case 15: pos += 4; break;
                    case 3: case 4: case 9: case 10: case 11: case 12: case 17: case 18:
                        pos += 5; break;
                    case 5: case 6: pos += 9; i++; break;
                    default: return b;
                }
            }
            byte[] out = null;
            for (int i = 1; i < count; i++) {
                if (off[i] == 0 || (b[off[i]] & 0xff) != 10) continue;
                int ci = readU2(b, off[i] + 1);
                if (ci <= 0 || ci >= count || classNameIdx[ci] == 0) continue;
                int u = utf8Off[classNameIdx[ci]];
                if (u == 0) continue;
                String owner = new String(b, u + 3, readU2(b, u + 1),
                        java.nio.charset.StandardCharsets.UTF_8);
                if (owner.startsWith("[") || owner.startsWith("java/")) continue;
                if (!ownerIsInterface(owner)) continue;
                if (out == null) out = b.clone();
                out[off[i]] = 11;
            }
            return out != null ? out : b;
        } catch (RuntimeException e) {
            return b;
        }
    }

    private boolean ownerIsInterface(String owner) {
        Boolean known = ifaceMemo.get(owner);
        if (known != null) return known;
        boolean itf = false;
        java.net.URL u = getResource(owner + ".class");
        // getResource asks the parents first: the owner's jar may be one a loader above holds open.
        byte[] held = null;
        for (ClassLoader l = this; u != null && held == null && l != null; l = l.getParent()) {
            if (l instanceof BaseDexClassLoader) held = ((BaseDexClassLoader) l).heldClassBytes(u, owner);
        }
        if (held != null) {
            itf = (classAccessFlags(held) & 0x0200) != 0;
        } else if (u != null) {
            try (java.io.InputStream in = u.openStream()) {
                itf = (classAccessFlags(in.readAllBytes()) & 0x0200) != 0;
            } catch (Exception ignored) {
                // Unreadable: leave the tag as the converter wrote it.
            }
        }
        ifaceMemo.put(owner, itf);
        return itf;
    }

    /** access_flags of a class file, or 0 if it does not parse. */
    private static int classAccessFlags(byte[] b) {
        if (b.length < 10 || readU2(b, 0) != 0xCAFE) return 0;
        int count = readU2(b, 8);
        int pos = 10;
        for (int i = 1; i < count; i++) {
            int tag = b[pos] & 0xff;
            switch (tag) {
                case 1: pos += 3 + readU2(b, pos + 1); break;
                case 7: case 8: case 16: case 19: case 20: pos += 3; break;
                case 15: pos += 4; break;
                case 3: case 4: case 9: case 10: case 11: case 12: case 17: case 18:
                    pos += 5; break;
                case 5: case 6: pos += 9; i++; break;
                default: return 0;
            }
        }
        return readU2(b, pos);
    }

    private static int readU2(byte[] b, int p) {
        return ((b[p] & 0xff) << 8) | (b[p + 1] & 0xff);
    }

    /** DexFile.loadClass(name, loader) entry point: define {@code binaryName}
     *  from {@code bytes} with THIS loader as the defining loader, as ART's
     *  DexFile_defineClassNative does (art/runtime/native/dalvik_system_DexFile.cc:
     *  "class_linker->DefineClass(soa.Self(), descriptor.c_str(), ..., class_loader,
     *  *dex_file, *dex_class_def)" with class_loader = the loader the caller
     *  passed), so a later {@code Class.forName(name)} / {@code loadClass(name)}
     *  on this loader finds it. A class this loader already holds is returned
     *  as is (ART's DefineClass returns the class another thread inserted first).
     *  Package-private: only dalvik.system.DexFile reaches it. */
    final Class<?> defineClassFromDexFile(String binaryName, byte[] bytes, DexFile from) {
        synchronized (getClassLoadingLock(binaryName)) {
            Class<?> c = findLoadedClass(binaryName);
            if (c != null) return c;
            c = macapkDefineDexFileClass(binaryName, bytes);
            if (from != null) dexFileSources.add(from);
            return c;
        }
    }

    /** Hook for {@link #defineClassFromDexFile}; AppClassLoader overrides it to
     *  run the same class-file rewriter its own findClass applies. */
    protected Class<?> macapkDefineDexFileClass(String binaryName, byte[] bytes) {
        byte[] b = fixInterfaceMethodrefs(bytes);
        return defineClass(binaryName, b, 0, b.length);
    }

    static String binaryName(String name) {
        return name != null && name.indexOf('/') >= 0 ? name.replace('/', '.') : name;
    }

    /** AOSP exposes the library search path; native-lib loaders read it. We
     *  have no Android ld.so search path, so report empty (callers fall back
     *  to ClassLoader.findLibrary, which our AppClassLoader implements). */
    public String getLdLibraryPath() {
        return "";
    }

    /** AOSP (hidden API): adds a new code path to this loader's DexPathList at
     *  runtime. Used by androidx MultiDex's pre-API-21 install path and by some
     *  plugin frameworks. On a real device this re-derives the dex element list;
     *  here we convert the supplied .dex/.jar/.apk to JVM bytecode (via
     *  com.macapk.dex, the same path the primary app dex uses) and append the jar to
     *  this URLClassLoader's search path so subsequent findClass sees it.
     *  A failure to convert is surfaced lazily at findClass, matching AOSP's
     *  best-effort behavior of skipping unusable elements. */
    public void addDexPath(String dexPath) {
        addDexPath(dexPath, false);
    }

    /** AOSP signature: the boolean selects whether the new element is treated as
     *  trusted (affects hidden-API enforcement on device). Irrelevant here; we
     *  honor only the path side-effect. */
    public void addDexPath(String dexPath, boolean isTrusted) {
        if (dexPath == null || dexPath.isEmpty()) return;
        boolean added = false;
        for (String p : NativeLibraryPath.splitPathList(dexPath)) {
            if (p.isEmpty()) continue;
            File f = new File(p);
            if (!f.isFile()) continue;
            try {
                // Real .dex / .apk / .jar code paths need DEX->bytecode; a
                // plain .jar of class files would also survive conversion (it
                // tolerates non-dex archives by emitting nothing useful), so we
                // first try direct-as-jar for .jar inputs and fall back to
                // conversion. URLClassLoader.addURL is protected; we are the
                // subclass, so we can call it.
                URL converted = MacApkDexConverter.convertFileToJarUrl(f);
                addURL(converted);
                pathList.addDexPath(p);
                added = true;
            } catch (RuntimeException e) {
                // Lazy surface: leave the path unusable. findClass throws
                // ClassNotFoundException for its classes, which is what the
                // on-device "unusable dex element" case also produces.
            }
        }
        if (added) {
            macapkOpen();
            // The app's own loader (com.macapk.loader.AppClassLoader) reads
            // class bytes by reopening the jar BY PATH -- findResource then
            // URL.openStream -- so it can never have an ephemeral jar unlinked
            // under it: every class would fall back to URLClassLoader.findClass
            // and skip ClassFileRewriter. Its ephemeral jar stays on disk,
            // pid-tagged, and the next process's pruneOnce removes it by dead
            // pid. Every dalvik.system loader reads through the held fd.
            if (!isMacApkAppLoader()) macapkReleaseEphemeral();
        }
    }

    /** True for com.macapk.loader.AppClassLoader or a subclass of it. Matched
     *  by NAME so dalvik.system takes no compile-time dependency on the loader
     *  jar (com.macapk is not shipped in the framework jar). */
    private boolean isMacApkAppLoader() {
        for (Class<?> c = getClass(); c != null && c != BaseDexClassLoader.class;
                c = c.getSuperclass()) {
            if ("com.macapk.loader.AppClassLoader".equals(c.getName())) return true;
        }
        return false;
    }

    /** Mac.apk-internal: open every jar on this loader's path NOW, then unlink
     *  the ephemeral ones.
     *
     *  URLClassPath opens a jar LAZILY, by path, on the first lookup that walks
     *  that far (JDK 21 URLClassPath.getLoader), and a path it cannot open at
     *  that moment is dropped for good ("Silently ignore for now"). ART maps its
     *  dex elements when the loader is constructed. So without this, a converted
     *  jar removed between construction and first lookup -- the app clearing its
     *  own getCodeCacheDir(), another process pruning the cache, an in-place
     *  update -- becomes a silent ClassNotFoundException. A findResource miss
     *  walks EVERY entry, and each JarLoader's constructor calls ensureOpen(),
     *  so afterwards every jar is held by fd for the loader's life, which is
     *  also what lets an in-memory dex's ephemeral jar be unlinked right away.
     *
     *  super.findResource is an invokespecial to URLClassLoader.findResource:
     *  AppClassLoader and DelegateLastClassLoader override the lookup with
     *  app-facing logic that must not run here. A raw .dex path that
     *  PathClassLoader also lists fails to open as a jar and is dropped, exactly
     *  as it would be at the first lookup. */
    final void macapkOpenNow() {
        macapkOpen();
        macapkReleaseEphemeral();
    }

    /** The open half of {@link #macapkOpenNow}: force every jar open. */
    final void macapkOpen() {
        super.findResource("META-INF/MACAPK-OPEN-NOW");
    }

    /** The release half of {@link #macapkOpenNow}: unlink this loader's
     *  ephemeral jars. Only after {@link #macapkOpen}, and only for a loader
     *  that reads classes through URLClassPath's held fd. */
    final void macapkReleaseEphemeral() {
        // A jar about to be unlinked is read through a file held open from here on (heldJars):
        // one added with addURL or addDexPath has no DexFile over it yet.
        for (URL u : super.getURLs()) {
            if (!MacApkDexConverter.isEphemeral(u) || heldJars.containsKey(u.toExternalForm())) continue;
            try {
                holdJar(DexFile.ofConvertedJar(new File(u.toURI()), u));
            } catch (java.net.URISyntaxException | IllegalArgumentException e) {
                // Not a file the converter named; findClass falls back to URLClassLoader's own read.
            }
        }
        MacApkDexConverter.releaseEphemeral(super.getURLs());
    }

    /** AOSP declares findLibrary PUBLIC on BaseDexClassLoader (it delegates
     *  to pathList.findLibrary). The androidgamesdk GameActivity calls
     *  ((BaseDexClassLoader) getClassLoader()).findLibrary(libname) directly,
     *  so the app dex's invokevirtual resolves against THIS class; without a
     *  public declaration here resolution lands on the protected
     *  java.lang.ClassLoader.findLibrary and the JVM throws
     *  IllegalAccessError (Smash Hit died in onCreate this way). The base
     *  implementation has no library knowledge -- AppClassLoader overrides
     *  with the real translate-and-cache lookup.
     *
     *  Delegation to the nearest AppClassLoader ancestor (added 2026-11-01):
     *  System.loadLibrary dispatches findLibrary to the DEFINING class loader
     *  only -- the JVM does not walk parents for it. On a device a child
     *  DexClassLoader still resolves the app's native libs because its
     *  DexPathList.nativeLibraryDirectories include the app's own lib dir; ours
     *  carry no native-lib knowledge (DexClassLoader even discards its
     *  librarySearchPath), so any System.loadLibrary from a class defined by a
     *  child loader returned null and failed. Concretely: GMS's Chimera
     *  "cronet_dynamite" module is defined by a child DexClassLoader, and its
     *  CronetLibraryLoader.System.loadLibrary("cronet[.<ver>]") never reached
     *  our translator even though the split's libcronet .so was already
     *  extracted and translated into the SAME install lib dir AppClassLoader
     *  indexes -- GMS then fell back to a degraded Java HTTP stack. Walk up to
     *  the owning AppClassLoader (which is where the translate-and-cache lookup
     *  lives) and let it resolve. This can only ADD resolutions: the base used
     *  to return null unconditionally, so nothing that works today changes.
     *  AppClassLoader is final and overrides findLibrary, so it never reaches
     *  this body -- no self-delegation.
     *
     *  The loader's own librarySearchPath comes first, as its entries come
     *  first in AOSP's nativeLibraryDirectories: a library of a module that is
     *  not the app's own (Play services' CronetDynamite.apk, loaded by Google
     *  Maps with "<apk>!/lib/<abi>") is only there. What was found is a guest
     *  ELF, so the app's loader says what to answer for it: to the JVM the
     *  host library that loads it, to app code its path (libraryOnSearchPath).
     *  A name the path does not have, and a loader without a path, get the
     *  app loader's answer as before. */
    public String findLibrary(String name) {
        com.macapk.loader.AppClassLoader app = null;
        for (ClassLoader p = getParent(); p != null && app == null; p = p.getParent()) {
            if (p instanceof com.macapk.loader.AppClassLoader) app = (com.macapk.loader.AppClassLoader) p;
        }
        File onPath = pathList.findLibraryFile(name);
        if (onPath != null) {
            // No app at all (a tool, a test): AOSP's answer, the path.
            if (app == null) return onPath.getPath();
            String answer = app.libraryOnSearchPath(name, onPath);
            if (answer != null) return answer;
        }
        return app != null ? app.findLibrary(name) : null;
    }

    /** AOSP override: BaseDexClassLoader.getPackage always returns a non-null
     *  Package, synthesizing an empty one if the package has not otherwise been
     *  defined (real Android has no per-package metadata for app classes, so it
     *  fabricates a blank Package on demand). Plain URLClassLoader returns null
     *  for an undefined package, which NPEs apps that do
     *  getClass().getPackage().getName(). We mirror AOSP: try the JDK's
     *  getDefinedPackage first, and if absent define a blank one.
     *
     *  Note: getPackage(String) is deprecated on the JDK ClassLoader but it is
     *  the method AOSP overrides and the one app bytecode invokes, so the
     *  signature must stay. */
    @Override
    @SuppressWarnings("deprecation")
    protected synchronized Package getPackage(String name) {
        if (name == null) return null;
        Package p = super.getPackage(name);
        if (p != null) return p;
        try {
            // definePackage with all-null metadata mirrors AOSP's synthesized
            // blank Package. It can race/throw IllegalArgumentException if a
            // concurrent caller already defined it; re-read in that case.
            return definePackage(name, null, null, null, null, null, null, null);
        } catch (IllegalArgumentException already) {
            return super.getPackage(name);
        }
    }

    /** AOSP returns "dalvik.system.BaseDexClassLoader[DexPathList[...]]"; some
     *  crash-reporting / logging libraries parse this. We approximate with the
     *  class name plus the configured search URLs so the string is informative
     *  and stable. */
    @Override
    public String toString() {
        StringBuilder sb = new StringBuilder();
        sb.append(getClass().getName()).append("[DexPathList[[");
        URL[] urls = getURLs();
        for (int i = 0; i < urls.length; i++) {
            if (i > 0) sb.append(", ");
            sb.append("dex file \"").append(urls[i]).append('"');
        }
        sb.append("]]]");
        return sb.toString();
    }

    protected static URL[] buildUrls(String dexPath) {
        if (dexPath == null || dexPath.isEmpty()) return new URL[0];
        String[] parts = NativeLibraryPath.splitPathList(dexPath).toArray(new String[0]);
        URL[] urls = new URL[parts.length];
        int n = 0;
        for (String p : parts) {
            try {
                urls[n++] = new File(p).toURI().toURL();
            } catch (MalformedURLException e) {
                // AOSP skips unusable paths, surfacing errors lazily at findClass.
            }
        }
        if (n < urls.length) {
            URL[] tight = new URL[n];
            System.arraycopy(urls, 0, tight, 0, n);
            return tight;
        }
        return urls;
    }

    /** AOSP 14 BaseDexClassLoader.Reporter (@hide): told of every class loader made with its dex files,
     *  for the package manager's dex use records; AOSP's DexLoadReporter implements it. No dex file is
     *  loaded here (an app's code is converted to JVM classes at install), so none is ever reported. */
    public interface Reporter {
        void report(java.util.Map<String, String> contextsMap);
    }
}
