/*
 * Win.apk: how java.lang.ProcessBuilder (Win.apk's java.base overlay) starts an Android program.
 *
 * On a device, ProcessBuilder runs a file of the app's (a helper binary in its native library
 * directory: Simon Tatham's Puzzles generates its boards with libpuzzlesgen.so run as a program)
 * as a process. Here such a file is an Android ELF executable, which Windows cannot start: the
 * command becomes winapk-runtime.exe --exec (windows/host/exec_main.cpp), which runs it
 * with the same loader, Bionic shim and Android paths as the app's native code, its argv as the app
 * gave it. Its environment is the one the app's native code has, the shim's (android.system.Os.environ:
 * Android's variables and what the app set with setenv or Os.setenv), as the shim's own posix_spawn
 * gives it, with the variables the app set or changed in the ProcessBuilder's environment over them.
 * None of Windows' variables reaches the program: the ProcessBuilder's environment starts as the
 * host's here (System.getenv), so one it still has as the host has it is not the app's. (On a device
 * that map starts as the process's own environment and the program gets exactly the map; a variable the
 * app removed from the map is therefore still the program's here.) An Android path as the
 * working directory is the host folder it names, as java.io names it (WinApkPaths). The program
 * joins the app's process group (winapk.app.job, the job object the runtime holds): it ends when the
 * app's process ends, as the shim's programs do.
 *
 * The command line is the one the shim writes for its own (src/bionic/process.cpp): --exec first, which
 * says whose line it is (windows/include/winapk/command_line.h), and every argument after it written so
 * that it is read back as one argument, whatever the app put in it (quoted). ProcessImpl only puts
 * quotes around an argument with a space, so one with a quote of its own, or a backslash at its end,
 * would reach the program as other arguments than the app gave, or as the runtime's.
 *
 * Any other command (a Windows program) is left as it is, and outside Win.apk's runtime (no
 * winapk.android.root) nothing changes.
 */
package jdk.internal.util;

import java.io.IOException;
import java.io.RandomAccessFile;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;

public final class WinApkExec {
    private WinApkExec() {}

    /** The command ProcessImpl should start for `cmd`; `env` is the ProcessBuilder's environment
     *  (null when the app never asked for it). */
    public static String[] command(String[] cmd, Map<String, String> env) {
        return command(cmd, env, guestEnvironment());
    }

    /** The same, with the environment of the app's native code given: `guest`, each "NAME=value". */
    public static String[] command(String[] cmd, Map<String, String> env, String[] guest) {
        String root = System.getProperty("winapk.android.root");
        String runtime = System.getProperty("winapk.runtime.exe");
        if (root == null || runtime == null || cmd.length == 0) return cmd;
        String prog = cmd[0];
        String host = WinApkPaths.isAndroid(prog) ? WinApkPaths.hostPath(prog) : prog;
        if (!isAndroidProgram(host)) return cmd;
        List<String> out = new ArrayList<>();
        out.add("--exec");
        out.add("--android-root");
        out.add(root);
        String pkg = System.getProperty("winapk.app.package");
        String data = System.getProperty("winapk.app.data");
        if (pkg != null && data != null) {
            out.add("--app");
            out.add(pkg);
            out.add(data);
        }
        String uid = System.getProperty("winapk.app.uid");
        if (uid != null) {
            out.add("--uid");
            out.add(uid);
        }
        // The app's process group (the job winapk-runtime holds): the program lives as long as the app,
        // and ends with it, as Android's activity manager ends an app's process group.
        String group = System.getProperty("winapk.app.job");
        if (group != null && !group.isEmpty()) {
            out.add("--app-job");
            out.add(group);
        }
        Map<String, String> vars = new LinkedHashMap<>();
        for (String v : guest) {
            int eq = v == null ? -1 : v.indexOf('=');
            if (eq > 0) vars.put(v.substring(0, eq), v.substring(eq + 1));
        }
        if (env != null) {
            for (Map.Entry<String, String> e : env.entrySet()) {
                if (!Objects.equals(System.getenv(e.getKey()), e.getValue())) vars.put(e.getKey(), e.getValue());
            }
        }
        for (Map.Entry<String, String> e : vars.entrySet()) {
            out.add("--env");
            out.add(e.getKey() + "=" + e.getValue());
        }
        out.add("--");
        out.add(host);
        for (String a : cmd) out.add(a);
        // The runtime's name is ProcessImpl's to write (a path: no quote in it); the rest as the shim writes it.
        boolean asGiven = javaQuotes();
        String[] line = new String[out.size() + 1];
        line[0] = runtime;
        for (int i = 0; i < out.size(); i++) line[i + 1] = asGiven ? out.get(i) : quoted(out.get(i));
        return line;
    }

    /** The environment the app's native code has, the shim's `environ`, which the framework reads for
     *  android.system.Os (java.base names no class of the framework: by reflection, as
     *  sun.nio.fs.WinApkPosixFileAttributeView asks android.os.Process). None in a JVM without the
     *  framework or the shim (the overlay's own tests): the program then starts with Android's defaults. */
    private static String[] guestEnvironment() {
        try {
            Class<?> os = Class.forName("android.system.Os", true, ClassLoader.getSystemClassLoader());
            Object all = os.getMethod("environ").invoke(null);
            return all instanceof String[] ? (String[]) all : new String[0];
        } catch (ReflectiveOperationException | LinkageError | RuntimeException e) {
            return new String[0];
        }
    }

    /** Whether ProcessImpl itself writes each argument so that it is read back as it was: only in the mode
     *  jdk.lang.Process.allowAmbiguousCommands=false asks for, where it also refuses an argument that comes
     *  quoted with a quote inside. In its usual mode an argument in quotes is left as it is. */
    @SuppressWarnings("removal")
    private static boolean javaQuotes() {
        String allow = System.getProperty("jdk.lang.Process.allowAmbiguousCommands",
                System.getSecurityManager() == null ? "true" : "false");
        return "false".equalsIgnoreCase(allow) || System.getSecurityManager() != null;
    }

    /** `a` as one argument of a Windows command line, command_line.h's command_line_quoted: as it is
     *  when nothing in it splits or groups (or would make ProcessImpl quote it), else in quotes, each
     *  quote of its own behind a backslash and the backslashes before a quote doubled. */
    public static String quoted(String a) {
        boolean plain = !a.isEmpty();
        for (int i = 0; plain && i < a.length(); i++) {
            char c = a.charAt(i);
            plain = c != '"' && !Character.isSpaceChar(c) && !Character.isWhitespace(c);
        }
        if (plain) return a;
        StringBuilder r = new StringBuilder("\"");
        for (int i = 0;; i++) {
            int slashes = 0;
            for (; i < a.length() && a.charAt(i) == '\\'; i++) slashes++;
            if (i == a.length()) {
                r.append("\\".repeat(slashes * 2));
                break;
            }
            r.append("\\".repeat(a.charAt(i) == '"' ? slashes * 2 + 1 : slashes)).append(a.charAt(i));
        }
        return r.append('"').toString();
    }

    /** The working directory as a host folder: an Android path is mapped, any other kept. */
    public static String directory(String dir) {
        if (dir == null || System.getProperty("winapk.android.root") == null) return dir;
        return WinApkPaths.isAndroid(dir) ? WinApkPaths.hostPath(dir) : dir;
    }

    /** Whether `path` is an ELF executable, the kind of program an Android app runs. */
    private static boolean isAndroidProgram(String path) {
        try (RandomAccessFile f = new RandomAccessFile(path, "r")) {
            byte[] magic = new byte[4];
            return f.read(magic) == 4 && magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F';
        } catch (IOException | SecurityException e) {
            return false;
        }
    }
}
