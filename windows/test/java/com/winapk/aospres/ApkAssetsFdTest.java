// An APK's resources loaded from a file descriptor (aosp-resources.jar's ApkAssets.loadFromFd, under
// ResourcesProvider.loadFromApk), as libandroidfw loads them: the whole file, or the part between an
// offset and a length, read without moving or closing the caller's descriptor. Play services' modules
// add their own APK's resources this way (Maps' MapsDynamite: its drawables were not found when the
// descriptor was read as a bare resources.arsc). The port reads an APK by path, so a descriptor's is
// copied to a file: the copy is deleted when its ApkAssets is closed, as is one a process that ended
// left behind. Prints ALL PASSED.
//
//   java -cp aosp-resources.jar:<this test's classes> com.winapk.aospres.ApkAssetsFdTest framework-res-34.apk
package com.winapk.aospres;

import android.content.res.ApkAssets;
import android.content.res.XmlResourceParser;

import java.io.File;
import java.io.FileOutputStream;
import java.io.RandomAccessFile;
import java.nio.file.Files;

public class ApkAssetsFdTest {
    static int failures;

    static void check(boolean ok, String what) {
        if (!ok) {
            failures++;
            System.out.println("FAIL " + what);
        } else {
            System.out.println("ok   " + what);
        }
    }

    // The manifest's root tag, read through the loaded table's own XML.
    static String rootTag(ApkAssets apk) throws Exception {
        try (XmlResourceParser p = apk.openXml("AndroidManifest.xml")) {
            for (int e = p.next(); e != XmlResourceParser.END_DOCUMENT; e = p.next()) {
                if (e == XmlResourceParser.START_TAG) return p.getName() + " package=" + p.getAttributeValue(null,
                        "package");
            }
        }
        return null;
    }

    // The copies of descriptors' APKs there are now.
    static int copies() throws Exception {
        String[] names = NativeApkAssets.fdCopyDir().list();
        return names == null ? 0 : names.length;
    }

    public static void main(String[] a) throws Exception {
        File apkFile = new File(a[0]);
        ApkAssets byPath = ApkAssets.loadFromPath(apkFile.getPath());
        String want = rootTag(byPath);
        check("manifest package=android".equals(want), "the table by path: " + want);

        // What a process that ended without closing its ApkAssets left: gone at this one's first load.
        File dir = new File(System.getProperty("java.io.tmpdir"), "winapk-apk-assets");
        dir.mkdirs();
        File left = new File(dir, "999999999-1.apk");
        File other = new File(dir, "not a copy.txt");
        new FileOutputStream(left).close();
        new FileOutputStream(other).close();
        check(dir.equals(NativeApkAssets.fdCopyDir()), "the copies' folder: " + NativeApkAssets.fdCopyDir());
        check(!left.exists(), "an ended process's copy deleted");
        check(other.delete(), "another file of the folder left alone");
        int before = copies();

        try (RandomAccessFile f = new RandomAccessFile(apkFile, "r")) {
            f.seek(7);
            ApkAssets apk = ApkAssets.loadFromFd(f.getFD(), "whole", 0, null);
            check(want.equals(rootTag(apk)), "the whole file from a descriptor");
            check(f.getFilePointer() == 7, "the descriptor's position kept: " + f.getFilePointer());
            check(f.read() >= 0, "the descriptor still open");
            check(copies() == before + 1, "one copy while the ApkAssets is open");
            apk.close();
            check(copies() == before, "the copy deleted with the ApkAssets: " + copies());
            apk.close();  // ApkAssets.close: nothing the second time
        }

        // A table shared by path is not freed by one holder's close (the zygote's, in effect).
        byPath.close();
        check(want.equals(rootTag(ApkAssets.loadFromPath(apkFile.getPath()))), "the table by path after a close");

        // A bare resources.arsc: all in memory once loaded, no copy kept.
        File arsc = File.createTempFile("apkassets-test", ".arsc");
        arsc.deleteOnExit();
        try (java.util.zip.ZipFile zip = new java.util.zip.ZipFile(apkFile);
                java.io.InputStream in = zip.getInputStream(zip.getEntry("resources.arsc"))) {
            Files.copy(in, arsc.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
        }
        try (RandomAccessFile f = new RandomAccessFile(arsc, "r")) {
            ApkAssets table = ApkAssets.loadTableFromFd(f.getFD(), "table", 0, null);
            check(copies() == before, "no copy kept of a bare table: " + copies());
            table.close();
        }

        // The APK inside a larger file, as an AssetFileDescriptor's part of an asset.
        File outer = File.createTempFile("apkassets-test", ".bin");
        outer.deleteOnExit();
        byte[] bytes = Files.readAllBytes(apkFile.toPath());
        try (FileOutputStream o = new FileOutputStream(outer)) {
            o.write(new byte[1000]);
            o.write(bytes);
            o.write(new byte[333]);
        }
        try (RandomAccessFile f = new RandomAccessFile(outer, "r")) {
            ApkAssets apk = ApkAssets.loadFromFd(f.getFD(), "part", 1000, bytes.length, 0, null);
            check(want.equals(rootTag(apk)), "the part between an offset and a length");
            apk.close();
        }
        check(copies() == before, "no copy left: " + copies());

        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        if (failures != 0) System.exit(1);
    }
}
