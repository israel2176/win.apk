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
    // framework's: ApkAssets.nativeDestroy frees nothing (Robolectric's ApkAssetsCache does the
    // same).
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

    // ResourcesProvider.loadFromApk/loadFromTable hand libandroidfw a descriptor, which it reads
    // from the given offset (or the whole file) without moving or closing it. The port opens an
    // APK only by path (ZipFileRO), so the descriptor's bytes are copied to a temporary file first:
    // Play services' modules (Dynamite, Chimera) add their own APK's resources this way.
    private static long loadFd(int format, FileDescriptor fd, String name, long offset, long length, int flags)
            throws IOException {
        if (format != FORMAT_APK && format != FORMAT_ARSC) {
            throw new IOException("ApkAssets format " + format + " from a file descriptor: not supported (" + name
                    + ")");
        }
        java.io.File copy = java.io.File.createTempFile("apkassets", format == FORMAT_APK ? ".apk" : ".arsc");
        copy.deleteOnExit();
        // Not closed: the descriptor stays the caller's (closing the stream would close it).
        java.nio.channels.FileChannel in = new java.io.FileInputStream(fd).getChannel();
        long size = length >= 0 ? length : in.size() - offset;
        try (java.nio.channels.FileChannel out = java.nio.channels.FileChannel.open(copy.toPath(),
                java.nio.file.StandardOpenOption.WRITE)) {
            for (long done = 0; done < size; ) {
                long n = in.transferTo(offset + done, size - done, out);
                if (n <= 0) throw new IOException("Short read from the file descriptor of " + name);
                done += n;
            }
        }
        CppApkAssets a;
        if (format == FORMAT_APK) {
            boolean system = (flags & ApkAssets.PROPERTY_SYSTEM) != 0;
            a = (flags & ApkAssets.PROPERTY_DYNAMIC) != 0 ? CppApkAssets.LoadAsSharedLibrary(copy.getPath(), system)
                    : CppApkAssets.Load(copy.getPath(), system);
        } else {
            try (java.io.FileInputStream table = new java.io.FileInputStream(copy)) {
                a = CppApkAssets.loadArscFromFd(table.getFD());
            }
        }
        if (a == null) throw new IOException("Failed to load from the file descriptor of " + name);
        AospRes.log(String.format("resource table %s (%d bytes) loaded from a file descriptor", name, size));
        return Registries.NATIVE_APK_ASSETS_REGISTRY.register(a);
    }

    public static void nativeDestroy(long ptr) {}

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
