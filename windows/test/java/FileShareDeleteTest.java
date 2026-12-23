// java.io's file opens let the file be renamed and deleted while open, as on
// Android (windows/host/java_io_open.cpp), and keep the JDK's behaviour
// otherwise. Run in winapk-binder-test, which binds those opens as
// winapk-runtime does, with Win.apk's java.base overlay:
//
//   WINAPK_TEST_JAVA_BASE_PATCH=<stage>\lib\java_base_patch winapk-binder-test <classpath> FileShareDeleteTest
import java.io.File;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.RandomAccessFile;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

public class FileShareDeleteTest {
    static int failures = 0;

    static void check(boolean ok, String what) {
        System.out.println((ok ? "[PASS] " : "[FAIL] ") + what);
        if (!ok) failures++;
    }

    static byte[] bytes(String s) { return s.getBytes(StandardCharsets.UTF_8); }

    static byte[] readMapped(File f) throws Exception {
        try (RandomAccessFile r = new RandomAccessFile(f, "r"); FileChannel c = r.getChannel()) {
            byte[] b = new byte[(int) c.size()];
            c.map(FileChannel.MapMode.READ_ONLY, 0, b.length).get(b);
            return b;
        }
    }

    public static void main(String[] args) throws Exception {
        File dir = Files.createTempDirectory("share-delete-test").toFile();

        // Play services' Chimera config: write a pending file, rename it to the
        // live name before the stream that wrote it is closed.
        File pending = new File(dir, "config.pending");
        File live = new File(dir, "config.live");
        try (FileOutputStream out = new FileOutputStream(pending)) {
            out.write(bytes("first "));
            check(pending.renameTo(live), "a file is renamed while its FileOutputStream is open");
            out.write(bytes("second"));
        }
        check(!pending.exists() && live.exists(), "the old name is gone and the new one exists");
        check(Files.readString(live.toPath()).equals("first second"), "writes after the rename reach the file");

        // Deleted while a FileInputStream reads it.
        File doomed = new File(dir, "doomed.txt");
        Files.writeString(doomed.toPath(), "content");
        try (FileInputStream in = new FileInputStream(doomed)) {
            check(doomed.delete(), "a file is deleted while a FileInputStream has it open");
            check(new String(in.readAllBytes(), StandardCharsets.UTF_8).equals("content"),
                  "the open stream still reads the deleted file");
        }
        check(!doomed.exists(), "the deleted file is gone once closed");

        // Renamed while a RandomAccessFile has it open.
        File raf = new File(dir, "raf.bin");
        try (RandomAccessFile f = new RandomAccessFile(raf, "rw")) {
            f.write(bytes("abc"));
            File moved = new File(dir, "raf-moved.bin");
            check(raf.renameTo(moved), "a file is renamed while a RandomAccessFile has it open");
            f.seek(0);
            check(f.read() == 'a', "the RandomAccessFile still reads it");
            check(moved.length() == 3, "the renamed file has the content");
        }

        // A file renamed over one a stream has open (Win.apk's java.base
        // overlay, WinNTFileSystem: rename(2)'s replace).
        File current = new File(dir, "current.pb");
        File next = new File(dir, "pending.pb");
        Files.writeString(current.toPath(), "old");
        Files.writeString(next.toPath(), "new");
        try (FileInputStream reader = new FileInputStream(current)) {
            check(next.renameTo(current), "a file is renamed over one a FileInputStream has open");
            check(new String(reader.readAllBytes(), StandardCharsets.UTF_8).equals("old"),
                  "the open stream still reads the replaced file");
        }
        check(Files.readString(current.toPath()).equals("new") && !next.exists(), "the target holds the new file");

        // The JDK's behaviour otherwise.
        File append = new File(dir, "append.txt");
        try (FileOutputStream out = new FileOutputStream(append)) { out.write(bytes("one")); }
        try (FileOutputStream out = new FileOutputStream(append, true)) { out.write(bytes("two")); }
        check(Files.readString(append.toPath()).equals("onetwo"), "append mode appends");
        try (FileOutputStream out = new FileOutputStream(append)) { out.write(bytes("x")); }
        check(Files.readString(append.toPath()).equals("x"), "a FileOutputStream truncates");

        File missing = new File(dir, "missing.txt");
        try {
            new FileInputStream(missing).close();
            check(false, "opening a missing file throws");
        } catch (FileNotFoundException e) {
            check((missing.getPath() + " (The system cannot find the file specified)").equals(e.getMessage()),
                  "the FileNotFoundException reads as the JDK's: " + e.getMessage());
        }
        try {
            new RandomAccessFile(missing, "r").close();
            check(false, "a missing file opened \"r\" throws");
        } catch (FileNotFoundException e) {
            check(!missing.exists(), "a missing file opened \"r\" throws and is not created");
        }
        try (RandomAccessFile f = new RandomAccessFile(missing, "rw")) {
            check(missing.exists(), "\"rw\" creates the file");
        }
        try {
            new FileOutputStream(dir).close();
            check(false, "a directory cannot be opened for writing");
        } catch (FileNotFoundException e) {
            check(true, "a directory cannot be opened for writing: " + e.getMessage());
        }
        try {
            new FileInputStream((String) null);
            check(false, "a null name throws");
        } catch (NullPointerException e) {
            check(true, "a null name throws NullPointerException");
        }

        // Play services' Chimera module: extracted into m/s, the directory renamed to m/<id> with
        // the extracted file still open. rename(2) moves a directory whatever is open under it.
        File staging = new File(dir, "s");
        File module = new File(dir, "00000000");
        check(new File(staging, "lib").mkdirs(), "the staging directory is made");
        Files.writeString(new File(staging, "lib/inner.so").toPath(), "so");
        try (FileOutputStream out = new FileOutputStream(new File(staging, "module.apk"))) {
            out.write(bytes("apk"));
            check(staging.renameTo(module), "a directory is renamed while a file under it is open");
            out.write(bytes("!"));
        }
        check(!staging.exists() && Files.readString(new File(module, "module.apk").toPath()).equals("apk!")
              && Files.readString(new File(module, "lib/inner.so").toPath()).equals("so"),
              "the whole tree is under the new name, the open file's later writes too");

        // rename(2) replaces an empty directory of the new name, and refuses one that is not empty.
        File other = new File(dir, "other");
        File empty = new File(dir, "empty");
        check(other.mkdir() && empty.mkdir(), "two directories are made");
        Files.writeString(new File(other, "a").toPath(), "a");
        check(other.renameTo(empty), "a directory is renamed onto an empty directory");
        check(!other.exists() && new File(empty, "a").isFile(), "the empty directory was replaced");
        check(!empty.renameTo(module), "a directory is not renamed onto a directory that is not empty");
        check(new File(empty, "a").isFile() && new File(module, "module.apk").isFile(),
              "both directories are as they were");

        // Read through a mapping, then written anew (blankj's CacheDiskUtils): Windows does not truncate
        // a mapped file, and the mapping lasts until its buffer is collected.
        File cached = new File(dir, "cached.bin");
        Files.write(cached.toPath(), new byte[9000]);
        check(readMapped(cached).length == 9000, "a file is read through a mapping");
        try (FileOutputStream out = new FileOutputStream(cached)) {
            out.write(bytes("new"));
            check(true, "a file whose mapping is no longer used is written anew");
        } catch (FileNotFoundException e) {
            check(false, "a file whose mapping is no longer used is written anew: " + e.getMessage());
        }
        check(Files.readString(cached.toPath()).equals("new"), "and has only the new content");

        System.out.println(failures == 0 ? "FileShareDeleteTest: ALL PASSED" : "FileShareDeleteTest: " + failures + " failed");
        System.exit(failures == 0 ? 0 : 1);
    }
}
