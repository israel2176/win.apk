// NativeApkAssets -- the bodies of android.content.res.ApkAssets' natives (API 34), which
// build_aosp_res.sh's rewrite (AospResRewrite.java) points here: libandroidfw's ApkAssets
// (core/jni/android_content_res_ApkAssets.cpp), run on Robolectric's Java port of libandroidfw
// (org.robolectric.res.android). Adapted from Robolectric 4.16's ShadowArscApkAssets9
// (Apache-2.0; THIRD_PARTY_NOTICES.txt), without its shadow plumbing: AOSP's own Java holds the
// handle (mNativePtr), so nothing here reaches into an instance.
package com.winapk.aospres;

import static org.robolectric.res.android.Errors.NO_ERROR;

import android.content.om.OverlayableInfo;
import android.content.res.ApkAssets;
import android.content.res.loader.AssetsProvider;

import java.io.FileDescriptor;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.util.HashMap;
import java.util.Map;

import org.robolectric.res.android.Asset;
import org.robolectric.res.android.CppApkAssets;
import org.robolectric.res.android.Registries;
import org.robolectric.res.android.ResXMLTree;

public final class NativeApkAssets {
    private NativeApkAssets() {}

    // ApkAssets.PROPERTY_OVERLAY is private.
    private static final int PROPERTY_OVERLAY = 1 << 3;

    // The port's tables are Java objects that take a second to build for the framework's 16 MB
    // table, so each file is loaded once per process and kept, as the zygote keeps the
    // framework's: ApkAssets.nativeDestroy frees none of these (Robolectric's ApkAssetsCache does
    // the same).
    private static final Map<String, Long> LOADED = new HashMap<>();

    public static long nativeLoad(int format, String path, int flags, AssetsProvider provider) throws IOException {
        if (path == null) return 0;
        boolean system = (flags & ApkAssets.PROPERTY_SYSTEM) != 0;
        boolean overlay = (flags & PROPERTY_OVERLAY) != 0;
        boolean sharedLib = (flags & ApkAssets.PROPERTY_DYNAMIC) != 0;
        // An installed APK by either of its names: the loader opens the app's set by the host
        // path it was started with (AospRes.openAssets), AOSP's ResourcesManager by
        // ApplicationInfo.sourceDir, its Android name; one file, one table.
        String key = com.macapk.loader.InstalledSplits.androidPath(path) + "|" + system + "|" + overlay + "|"
                + sharedLib;
        synchronized (LOADED) {
            Long have = LOADED.get(key);
            if (have != null) return have;
            long t0 = System.nanoTime();
            CppApkAssets a = overlay ? CppApkAssets.LoadOverlay(path, system)
                    : sharedLib ? CppApkAssets.LoadAsSharedLibrary(path, system)
                    : CppApkAssets.Load(path, system);
            if (a == null) throw new IOException("Failed to load asset path " + path);
            long ptr = Registries.NATIVE_APK_ASSETS_REGISTRY.register(a);
            LOADED.put(key, ptr);
            AospRes.log(String.format("resource table %s loaded in %.0f ms", path, (System.nanoTime() - t0) / 1e6));
            return ptr;
        }
    }

    // ApkAssets' FORMAT_* are private: an APK, or a bare resources.arsc.
    private static final int FORMAT_APK = 0;
    private static final int FORMAT_ARSC = 2;

    public static long nativeLoadFd(int format, FileDescriptor fd, String name, int flags, AssetsProvider provider)
            throws IOException {
        return loadFd(format, fd, name, 0, -1, flags);
    }

    public static long nativeLoadFdOffsets(int format, FileDescriptor fd, String name, long offset, long length,
            int flags, AssetsProvider provider) throws IOException {
        return loadFd(format, fd, name, offset, length, flags);
    }

    // The tables loaded from a descriptor, each with the copy of its APK (null for a bare table):
    // they are one caller's own, so unlike LOADED's they end with their ApkAssets (nativeDestroy).
    private static final Map<Long, java.io.File> FD_LOADED = new HashMap<>();
    private static final java.util.concurrent.atomic.AtomicLong FD_COPY_SEQ =
            new java.util.concurrent.atomic.AtomicLong();
    private static java.io.File fdCopyDir;  // under FD_LOADED's lock

    /** Where the copies of descriptors' APKs are kept while loaded: the runtime's own cache
     *  (<data>\cache\apk-assets), not the app's cache directory, where a device has no such file.
     *  Each is named after its process; at a process's first use the copies of processes that no
     *  longer run are deleted (one that ended without closing its ApkAssets: Windows deletes no
     *  file a ZipFile still has open, so File.deleteOnExit never removed them). */
    static java.io.File fdCopyDir() throws IOException {
        synchronized (FD_LOADED) {
            if (fdCopyDir != null) return fdCopyDir;
            // No android root: a test's JVM, which has no data folder.
            java.io.File dir = System.getProperty("macapk.android.root") != null
                    ? com.macapk.loader.HostAppSupport.file("cache/apk-assets")
                    : new java.io.File(System.getProperty("java.io.tmpdir"), "winapk-apk-assets");
            dir.mkdirs();
            if (!dir.isDirectory()) throw new IOException("No directory " + dir);
            java.io.File[] left = dir.listFiles();
            for (int i = 0; left != null && i < left.length; i++) {
                String n = left[i].getName();
                int dash = n.indexOf('-');
                if (dash <= 0) continue;
                long pid;
                try {
                    pid = Long.parseLong(n.substring(0, dash));
                } catch (NumberFormatException notOurs) {
                    continue;
                }
                // This process has made none yet: one with its id is an ended process's too.
                if (pid == ProcessHandle.current().pid() || !ProcessHandle.of(pid).isPresent()) left[i].delete();
            }
            return fdCopyDir = dir;
        }
    }

    // ResourcesProvider.loadFromApk/loadFromTable hand libandroidfw a descriptor, which it reads
    // from the given offset (or the whole file) without moving or closing it. The port opens an
    // APK only by path (ZipFileRO), so the descriptor's bytes are copied to a file first, kept
    // until nativeDestroy: Play services' modules (Dynamite, Chimera) add their own APK's resources
    // this way.
    private static long loadFd(int format, FileDescriptor fd, String name, long offset, long length, int flags)
            throws IOException {
        if (format != FORMAT_APK && format != FORMAT_ARSC) {
            throw new IOException("ApkAssets format " + format + " from a file descriptor: not supported (" + name
                    + ")");
        }
        java.io.File copy = new java.io.File(fdCopyDir(), ProcessHandle.current().pid() + "-"
                + FD_COPY_SEQ.incrementAndGet() + (format == FORMAT_APK ? ".apk" : ".arsc"));
        CppApkAssets a = null;
        long size;
        try {
            // Not closed: the descriptor stays the caller's (closing the stream would close it).
            java.nio.channels.FileChannel in = new java.io.FileInputStream(fd).getChannel();
            size = length >= 0 ? length : in.size() - offset;
            try (java.nio.channels.FileChannel out = java.nio.channels.FileChannel.open(copy.toPath(),
                    java.nio.file.StandardOpenOption.CREATE_NEW, java.nio.file.StandardOpenOption.WRITE)) {
                for (long done = 0; done < size; ) {
                    long n = in.transferTo(offset + done, size - done, out);
                    if (n <= 0) throw new IOException("Short read from the file descriptor of " + name);
                    done += n;
                }
            }
            if (format == FORMAT_APK) {
                boolean system = (flags & ApkAssets.PROPERTY_SYSTEM) != 0;
                a = (flags & ApkAssets.PROPERTY_DYNAMIC) != 0
                        ? CppApkAssets.LoadAsSharedLibrary(copy.getPath(), system)
                        : CppApkAssets.Load(copy.getPath(), system);
            } else {
                try (java.io.FileInputStream table = new java.io.FileInputStream(copy)) {
                    a = CppApkAssets.loadArscFromFd(table.getFD());
                }
            }
            if (a == null) throw new IOException("Failed to load from the file descriptor of " + name);
        } finally {
            // A bare table is all in memory once loaded; an APK's entries are read from the copy.
            if (a == null || format != FORMAT_APK) copy.delete();
        }
        AospRes.log(String.format("resource table %s (%d bytes) loaded from a file descriptor", name, size));
        synchronized (FD_LOADED) {
            long ptr = Registries.NATIVE_APK_ASSETS_REGISTRY.register(a);
            FD_LOADED.put(ptr, format == FORMAT_APK ? copy : null);
            return ptr;
        }
    }

    /** ApkAssets.close and its finalizer. android_content_res_ApkAssets.cpp's NativeDestroy deletes
     *  the ApkAssets: one loaded from a descriptor lets go of its table, closes its archive and
     *  deletes the copy. One loaded by path is LOADED's, shared and kept (above). */
    public static void nativeDestroy(long ptr) {
        java.io.File copy;
        synchronized (FD_LOADED) {
            if (!FD_LOADED.containsKey(ptr)) return;
            copy = FD_LOADED.remove(ptr);
        }
        org.robolectric.res.android.PortFixes.closeArchive(
                Registries.NATIVE_APK_ASSETS_REGISTRY.unregister(ptr));
        if (copy != null && !copy.delete()) AospRes.log("resource table copy " + copy + " not deleted");
    }

    public static String nativeGetAssetPath(long ptr) {
        return Registries.NATIVE_APK_ASSETS_REGISTRY.getNativeObject(ptr).GetPath();
    }

    public static String nativeGetDebugName(long ptr) { return nativeGetAssetPath(ptr); }

    public static long nativeGetStringBlock(long ptr) {
        return Registries.NATIVE_APK_ASSETS_REGISTRY.getNativeObject(ptr).GetLoadedArsc().GetStringPool()
                .getNativePtr();
    }

    public static boolean nativeIsUpToDate(long ptr) { return true; }

    public static long nativeOpenXml(long ptr, String fileName) throws IOException {
        if (fileName == null) return 0;
        CppApkAssets a = Registries.NATIVE_APK_ASSETS_REGISTRY.getNativeObject(ptr);
        Asset asset = a.Open(fileName, Asset.AccessMode.ACCESS_RANDOM);
        if (asset == null) throw new FileNotFoundException(fileName);
        // No DynamicRefTable: an XML file opened straight from an ApkAssets has no notion of
        // the package's references (as libandroidfw's).
        ResXMLTree tree = new ResXMLTree(null);
        if (tree.setTo(asset.getBuffer(true), (int) asset.getLength(), true) != NO_ERROR) {
            throw new FileNotFoundException("Corrupt XML binary file");
        }
        return Registries.NATIVE_RES_XML_TREES.register(tree);
    }

    // Overlays (runtime resource overlays) are a system feature Win.apk does not have.
    public static OverlayableInfo nativeGetOverlayableInfo(long ptr, String name) { return null; }

    public static boolean nativeDefinesOverlayable(long ptr) { return false; }
}
