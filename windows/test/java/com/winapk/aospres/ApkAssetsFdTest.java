// An APK's resources loaded from a file descriptor (aosp-resources.jar's ApkAssets.loadFromFd, under
// ResourcesProvider.loadFromApk), as libandroidfw loads them: the whole file, or the part between an
// offset and a length, read without moving or closing the caller's descriptor. Play services' modules
// add their own APK's resources this way (Maps' MapsDynamite: its drawables were not found when the
// descriptor was read as a bare resources.arsc). Prints ALL PASSED.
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

    public static void main(String[] a) throws Exception {
        File apkFile = new File(a[0]);
        String want = rootTag(ApkAssets.loadFromPath(apkFile.getPath()));
        check("manifest package=android".equals(want), "the table by path: " + want);

        try (RandomAccessFile f = new RandomAccessFile(apkFile, "r")) {
            f.seek(7);
            ApkAssets apk = ApkAssets.loadFromFd(f.getFD(), "whole", 0, null);
            check(want.equals(rootTag(apk)), "the whole file from a descriptor");
            check(f.getFilePointer() == 7, "the descriptor's position kept: " + f.getFilePointer());
            check(f.read() >= 0, "the descriptor still open");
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
        }

        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        if (failures != 0) System.exit(1);
    }
}
