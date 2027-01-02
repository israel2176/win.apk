// PickedFolderTest -- the folder a user picks for an app (ACTION_OPEN_DOCUMENT_TREE), as
// HostDocumentsProvider names and serves it: a folder of shared storage, or of the user's folder a
// junction in it leads to, is "primary:<path>" as on a device; what is in it is listed, found and
// written; nothing outside it is; and the folders DocumentsUI refuses are refused.
//
// Run as InstalledPathsTest is (its header has the class path). Prints ALL PASSED and exits 0 when
// every check passes.

package com.macapk.loader;

import android.database.Cursor;
import android.provider.DocumentsContract.Document;
import java.io.File;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.TreeSet;

public final class PickedFolderTest {
    static int failures = 0;

    static void check(String what, Object got, Object want) {
        boolean ok = String.valueOf(want).equals(String.valueOf(got));
        System.out.println((ok ? "ok   " : "FAIL ") + what + ": " + got + (ok ? "" : ", expected " + want));
        if (!ok) failures++;
    }

    static String children(HostDocumentsProvider p, String id) {
        TreeSet<String> ids = new TreeSet<>();
        try (Cursor c = p.queryChildDocuments(id, new String[] {Document.COLUMN_DOCUMENT_ID}, (String) null)) {
            while (c.moveToNext()) ids.add(c.getString(0));
        } catch (Throwable t) {
            return t.toString();
        }
        return ids.toString();
    }

    /** `link` leading to `target`: a junction on Windows, as the host makes, else a symlink. */
    static boolean link(Path link, Path target) throws Exception {
        if (File.separatorChar == '/') { Files.createSymbolicLink(link, target); return true; }
        return new ProcessBuilder("cmd", "/c", "mklink", "/J", link.toString(), target.toString())
                .redirectErrorStream(true).start().waitFor() == 0 && SharedStorage.isJunction(link);
    }

    public static void main(String[] args) throws Exception {
        Path top = Files.createTempDirectory("picked-folder").toRealPath();
        Path root = Files.createDirectories(top.resolve("android"));
        System.setProperty("macapk.android.root", root.toString());
        System.setProperty("winapk.android.root", root.toString());
        File sd = SharedStorage.externalStorageRoot();
        check("the volume", sd.getCanonicalPath(), root.resolve("sdcard").toString());
        Path albums = Files.createDirectories(sd.toPath().resolve("Audiobooks/Albums/One"));
        Files.write(albums.resolve("song.mp3"), new byte[] {1});
        HostDocumentsProvider p = new HostDocumentsProvider();

        String tree = HostDocumentsProvider.mintTree(albums.getParent().toFile());
        check("a folder of shared storage", tree, "primary:Audiobooks/Albums");
        check("its children", children(p, tree), "[primary:Audiobooks/Albums/One]");
        check("a folder in it", children(p, tree + "/One"), "[primary:Audiobooks/Albums/One/song.mp3]");
        check("a child of it", p.isChildDocument(tree, tree + "/One/song.mp3"), true);
        check("not a child of it", p.isChildDocument(tree, "primary:Audiobooks"), false);
        check("a new file", p.createDocument(tree, "audio/mpeg", "new.mp3"), "primary:Audiobooks/Albums/new.mp3");
        check("where it is", Files.exists(albums.resolveSibling("new.mp3")), true);

        // The user's Windows folder, which the volume's Music leads to.
        Path music = Files.createDirectories(top.resolve("Users/me/Music/Rock"));
        Files.write(music.resolve("a.mp3"), new byte[] {1});
        if (link(sd.toPath().resolve("Music"), music.getParent())) {
            check("the user's Music", HostDocumentsProvider.mintTree(music.getParent().toFile()), "primary:Music");
            String rock = HostDocumentsProvider.mintTree(music.toFile());
            check("a folder of the user's Music", rock, "primary:Music/Rock");
            check("the same by the volume's name",
                  HostDocumentsProvider.mintTree(new File(sd, "Music/Rock")), "primary:Music/Rock");
            check("its files", children(p, rock), "[primary:Music/Rock/a.mp3]");
            check("a picked file", HostDocumentsProvider.primaryIdFor(music.resolve("a.mp3").toFile()),
                  "primary:Music/Rock/a.mp3");
        } else {
            System.out.println("skip the user's folders: no junction here");
        }

        Path other = Files.createDirectories(top.resolve("Other/Sub"));
        String token = HostDocumentsProvider.mintTree(other.getParent().toFile());
        check("a folder outside shared storage has no path", token.startsWith("macapk:"), true);
        check("its children", children(p, token), "[" + token + "/Sub]");
        if (link(other.resolve("out"), albums)) {
            check("a link out of the folder", children(p, token + "/Sub/out").startsWith("java.io.FileNotFound"), true);
        }

        Files.createDirectories(sd.toPath().resolve("Android/data/x"));
        Files.createDirectories(sd.toPath().resolve("Download"));
        for (String no : new String[] {"", "Android", "Android/data/x", "Download"}) {
            check("refused: /sdcard/" + no, HostDocumentsProvider.blockedFromTree(new File(sd, no)) != null, true);
        }
        check("allowed", HostDocumentsProvider.blockedFromTree(albums.toFile()), null);
        // A Windows drive's root is the whole disk, as "/" is (the drive's kind is Windows' to say).
        check("drive root C:/", HostDocumentsProvider.driveRoot("C:/"), true);
        check("drive root d:", HostDocumentsProvider.driveRoot("d:"), true);
        check("not a drive root: C:/Users", HostDocumentsProvider.driveRoot("C:/Users"), false);
        check("not a drive root: /", HostDocumentsProvider.driveRoot("/"), false);
        check("refused: /", HostDocumentsProvider.blockedFromTree(new File("/")) != null, true);

        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }
}
