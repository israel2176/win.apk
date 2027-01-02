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
 * Which file is a program is the shim's rule (process.cpp, check_program), with a device's errors: an
 * ELF executable for x86_64 runs; an ELF file for another machine (an arm64 program) is ENOEXEC, as
 * the kernel of an x86_64 device answers; and an Android path names an Android file, so one that is
 * not there is ENOENT, a directory EACCES and a file that is no ELF program ENOEXEC (a script too:
 * there is no /system/bin/sh here to run it), each the IOException a device's ProcessBuilder throws
 * ("Cannot run program ...: error=2, No such file or directory"), instead of the path handed to
 * Windows, which reads it from the root of the current drive.
 *
 * Any other command (a Windows program, which the runtime's own Java starts too) is left as it is: a
 * host path that is no ELF file, and a bare name, which Windows looks up, not Android's PATH as the
 * shim's execvp and posix_spawnp do. Outside Win.apk's runtime (no winapk.android.root) nothing changes.
 */
package jdk.internal.util;

import java.io.EOFException;
import java.io.File;
import java.io.FileNotFoundException;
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
    public static String[] command(String[] cmd, Map<String, String> env) throws IOException {
        return command(cmd, env, guestEnvironment());
    }

    /** The same, with the environment of the app's native code given: `guest`, each "NAME=value". */
    public static String[] command(String[] cmd, Map<String, String> env, String[] guest) throws IOException {
        String root = System.getProperty("winapk.android.root");
        String runtime = System.getProperty("winapk.runtime.exe");
        if (root == null || runtime == null || cmd.length == 0) return cmd;
        String prog = cmd[0];
        boolean android = WinApkPaths.isAndroid(prog);
        String host = android ? WinApkPaths.hostPath(prog) : prog;
        int machine = elfMachine(host);
        if (machine < 0 && !android) return cmd;  // no Android program: Windows' own, or nothing, as Windows says
        int error = machine < 0 ? -machine : machine != EM_X86_64 ? ENOEXEC : 0;
        if (error != 0) {
            // The exception of a device's ProcessBuilder.start (its cause the message of libcore's forkAndExec).
            IOException cause = new IOException("error=" + error + ", " + (error == ENOENT ? "No such file or directory"
                    : error == EACCES ? "Permission denied" : "Exec format error"));
            throw new IOException("Cannot run program \"" + prog + "\": " + cause.getMessage(), cause);
        }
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
     *  jdk.lang.Process.allowAmbiguousCommands=false asks for (its default under a security manager), where
     *  it also refuses an argument that comes quoted with a quote inside. In its other modes an argument in
     *  quotes is left as it is, and one with a quote of its own is not escaped. */
    @SuppressWarnings("removal")
    private static boolean javaQuotes() {
        return "false".equalsIgnoreCase(System.getProperty("jdk.lang.Process.allowAmbiguousCommands",
                System.getSecurityManager() == null ? "true" : "false"));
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

    private static final int ENOENT = 2, ENOEXEC = 8, EACCES = 13;  // Linux's numbers
    private static final int EM_X86_64 = 62;

    /** The machine the ELF file at `path` is for (its header's e_machine), or the negated errno execve
     *  gives for a file that is no ELF program: the shim's check_program (src/bionic/process.cpp). */
    private static int elfMachine(String path) {
        byte[] h = new byte[20];
        try (RandomAccessFile f = new RandomAccessFile(path, "r")) {
            f.readFully(h);
        } catch (EOFException e) {
            return -ENOEXEC;
        } catch (FileNotFoundException e) {
            return new File(path).exists() ? -EACCES : -ENOENT;  // a directory, or a file that may not be read
        } catch (IOException | SecurityException e) {
            return -EACCES;
        }
        if (h[0] != 0x7f || h[1] != 'E' || h[2] != 'L' || h[3] != 'F') return -ENOEXEC;
        return (h[18] & 0xff) | (h[19] & 0xff) << 8;
    }
}
