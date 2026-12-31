// RunFilesRepairTest -- Win.apk's run files in an app's code dir (apps\<name>\) stay there.
//
// task-state.parcel (the task kept across the process's end, SavedTask) was missing from
// Boot.CODE_DIR_OURS: the code-dir migration took it for the app's, moved it to the data dir and left
// a link, which ensureCodeDirLinks made again at every start. The task was written through the link
// while the window's close deleted only the link, so every start restored the task of the day it moved
// (soundcore came back on its login screen alone, where its Skip has nothing to close). applinks.txt
// moved the same way.
//
// A plain JVM:
//
//   javac -cp android-framework.jar;macapk-loader.jar -d out windows/test/java/com/macapk/loader/RunFilesRepairTest.java
//   MACAPK_LOG_LEVEL=7 java -cp android-framework.jar;macapk-loader.jar;out com.macapk.loader.RunFilesRepairTest <scratch dir>
//
// Prints ALL PASSED and exits 0 when every check passes.
package com.macapk.loader;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;

public final class RunFilesRepairTest {

    static int failed = 0;

    static void check(String what, boolean ok) {
        System.out.println((ok ? "PASS " : "FAIL ") + what);
        if (!ok) failed++;
    }

    static void write(File f, String s) throws Exception {
        f.getParentFile().mkdirs();
        Files.write(f.toPath(), s.getBytes(StandardCharsets.UTF_8));
    }

    static void clean(File f) {
        if (f.isDirectory() && !Files.isSymbolicLink(f.toPath())) {
            File[] kids = f.listFiles();
            if (kids != null) for (File k : kids) clean(k);
        }
        f.delete();
    }

    /** What a start does to the two directories (Boot.run, in this order). */
    static void start(File code, File data) {
        Boot.repairRunFilesMovedToDataDir(code, data);
        Boot.repairShortcutsMovedToDataDir(code, data);
        Boot.migrateAppDataOutOfCodeDir(code, data);
        Boot.ensureCodeDirLinks(code, data);
    }

    public static void main(String[] args) throws Exception {
        File root = new File(args.length > 0 ? args[0] : "run-files-test");
        clean(root);
        File code = new File(root, "apps/com.example");
        File data = new File(root, "android/data/data/com.example");

        // 1. A fresh task file in the code dir is not moved, and no link replaces it.
        write(new File(code, "task-state.parcel"), "task");
        write(new File(code, "applinks.txt"), "# links");
        write(new File(code, "last-crash"), "1");
        new File(code, "host-urls").mkdirs();
        write(new File(data, "files/app.db"), "app");
        start(code, data);
        for (String n : new String[] {"task-state.parcel", "applinks.txt", "last-crash", "host-urls"}) {
            Path p = new File(code, n).toPath();
            check(n + " stays in the code dir, not a link",
                Files.exists(p) && !Files.isSymbolicLink(p));
            check(n + " is not copied to the data dir", !new File(data, n).exists());
        }
        check("the app's own entries are still linked from the code dir",
            Files.isSymbolicLink(new File(code, "files").toPath()));

        // 2. Closing the window deletes the task file (SavedTask.delete): the next start has none.
        new File(code, "task-state.parcel").delete();
        start(code, data);
        check("a deleted task stays deleted", !new File(code, "task-state.parcel").exists()
            && !new File(data, "task-state.parcel").exists());

        // 3. An older build's state: the task moved to the data dir, a link left in the code dir.
        clean(root);
        write(new File(data, "task-state.parcel"), "old task");
        write(new File(data, "applinks.txt"), "# old links");
        write(new File(data, "files/app.db"), "app");
        code.mkdirs();
        Files.createSymbolicLink(new File(code, "task-state.parcel").toPath(),
            code.toPath().relativize(new File(data, "task-state.parcel").toPath()));
        Files.createSymbolicLink(new File(code, "applinks.txt").toPath(),
            code.toPath().relativize(new File(data, "applinks.txt").toPath()));
        start(code, data);
        check("the old task's link is gone", !Files.exists(new File(code, "task-state.parcel").toPath(),
            java.nio.file.LinkOption.NOFOLLOW_LINKS));
        check("the old task is not restored (its moved copy is deleted)",
            !new File(data, "task-state.parcel").exists());
        check("applinks.txt's link is gone", !Files.exists(new File(code, "applinks.txt").toPath(),
            java.nio.file.LinkOption.NOFOLLOW_LINKS));
        check("the moved applinks.txt is deleted", !new File(data, "applinks.txt").exists());
        check("the app's data is untouched", new File(data, "files/app.db").isFile());

        // 4. The link already gone (a cold re-extract), the moved task still there: deleted too.
        clean(root);
        write(new File(data, "task-state.parcel"), "old task");
        code.mkdirs();
        start(code, data);
        check("a moved task with no link is deleted", !new File(data, "task-state.parcel").exists());
        check("and no link to it is made", !Files.exists(new File(code, "task-state.parcel").toPath(),
            java.nio.file.LinkOption.NOFOLLOW_LINKS));

        // 5. An app's own file of another name in the data dir is left alone, and linked as before.
        clean(root);
        write(new File(data, "applinks.json"), "app's");
        code.mkdirs();
        start(code, data);
        check("an app file of another name is kept", new File(data, "applinks.json").isFile());

        // 6. The published shortcuts and their icons (ShortcutStore) are Win.apk's too.
        clean(root);
        write(new File(code, "shortcuts.parcel"), "shortcuts");
        write(new File(code, "shortcuts/a.ico"), "icon");
        write(new File(data, "files/app.db"), "app");
        start(code, data);
        for (String n : new String[] {"shortcuts.parcel", "shortcuts"}) {
            Path p = new File(code, n).toPath();
            check(n + " stays in the code dir, not a link", Files.exists(p) && !Files.isSymbolicLink(p));
            check(n + " is not copied to the data dir", !new File(data, n).exists());
        }

        // 7. An older build's state: the shortcuts moved, links left. They come back; a phone keeps them.
        clean(root);
        write(new File(data, "shortcuts.parcel"), "published");
        write(new File(data, "shortcuts/a.ico"), "icon");
        code.mkdirs();
        Files.createSymbolicLink(new File(code, "shortcuts.parcel").toPath(),
            code.toPath().relativize(new File(data, "shortcuts.parcel").toPath()));
        Files.createSymbolicLink(new File(code, "shortcuts").toPath(),
            code.toPath().relativize(new File(data, "shortcuts").toPath()));
        start(code, data);
        Path parcel = new File(code, "shortcuts.parcel").toPath();
        check("the moved shortcuts are a file of the code dir again", Files.isRegularFile(parcel,
            java.nio.file.LinkOption.NOFOLLOW_LINKS)
            && "published".equals(new String(Files.readAllBytes(parcel), StandardCharsets.UTF_8)));
        check("and gone from the data dir", !new File(data, "shortcuts.parcel").exists());
        check("the icons' link is gone, and none is made again", !Files.exists(new File(code, "shortcuts").toPath(),
            java.nio.file.LinkOption.NOFOLLOW_LINKS));
        check("a folder of that name in the data dir is left alone", new File(data, "shortcuts/a.ico").isFile());

        // 8. Moved shortcuts no link leads to (none could be made, or the code dir was replaced by an
        // update, which keeps an app's shortcuts): they come back too.
        clean(root);
        write(new File(data, "shortcuts.parcel"), "moved, no link");
        write(new File(data, "shortcuts.parcel.part"), "half");
        code.mkdirs();
        start(code, data);
        parcel = new File(code, "shortcuts.parcel").toPath();
        check("shortcuts moved with no link left are a file of the code dir again", Files.isRegularFile(parcel,
            java.nio.file.LinkOption.NOFOLLOW_LINKS)
            && "moved, no link".equals(new String(Files.readAllBytes(parcel), StandardCharsets.UTF_8)));
        check("and gone from the data dir", !new File(data, "shortcuts.parcel").exists());
        check("a half-written copy is dropped", !new File(data, "shortcuts.parcel.part").exists()
            && !Files.exists(new File(code, "shortcuts.parcel.part").toPath(), java.nio.file.LinkOption.NOFOLLOW_LINKS));

        // 9. Shortcuts published since the move (a save replaced the link with a file) win over the moved copy.
        clean(root);
        write(new File(code, "shortcuts.parcel"), "new");
        write(new File(data, "shortcuts.parcel"), "old");
        start(code, data);
        check("the code dir's shortcuts are kept", "new".equals(new String(
            Files.readAllBytes(new File(code, "shortcuts.parcel").toPath()), StandardCharsets.UTF_8)));
        check("the older moved copy is deleted", !new File(data, "shortcuts.parcel").exists());

        clean(root);
        if (failed == 0) {
            System.out.println("ALL PASSED");
        } else {
            System.out.println(failed + " FAILED");
            System.exit(1);
        }
    }
}
