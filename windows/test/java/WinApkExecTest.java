// WinApkExecTest -- java.lang.ProcessBuilder in Win.apk's java.base overlay (jdk.internal.util
// .WinApkExec): an Android program (an ELF executable) is started through winapk-runtime.exe --exec,
// a Windows program as it is, and an Android working directory is the host folder. The command line is
// read back as the program it starts reads it: every argument of the app's is one argument.
//
//   java --patch-module java.base=<lib/java_base_patch> --add-exports java.base/jdk.internal.util=ALL-UNNAMED
//        -Dwinapk.android.root=<dir> -Dwinapk.runtime.exe=<build>\winapk-runtime.exe
//        WinApkExecTest [<winapk_exec_guest>]
//
// With the guest program (test/guest/exec_guest.c) it is also run for real: its output read back
// through the Process's streams, its exit status from waitFor.
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

public final class WinApkExecTest {
    private static int failures;

    private static void check(String what, boolean ok, Object got) {
        System.out.println("  [" + (ok ? "PASS" : "FAIL") + "] " + what + (ok ? "" : ": " + got));
        if (!ok) failures++;
    }

    public static void main(String[] args) throws Exception {
        String runtime = System.getProperty("winapk.runtime.exe");
        File elf = File.createTempFile("winapk-elf", ".bin");
        try (OutputStream o = new FileOutputStream(elf)) {
            o.write(new byte[] {0x7f, 'E', 'L', 'F', 2, 1, 1, 0});
        }
        File text = File.createTempFile("winapk-text", ".txt");
        try (OutputStream o = new FileOutputStream(text)) {
            o.write("not a program".getBytes(StandardCharsets.UTF_8));
        }

        System.setProperty("winapk.app.package", "com.example.app");
        System.setProperty("winapk.app.data", "C:\\data\\com.example.app");
        System.setProperty("winapk.app.job", "1234:5678");
        Map<String, String> env = new HashMap<>(System.getenv());
        env.put("WINAPK_EXEC_TEST", "set by the app");
        String[] cmd = jdk.internal.util.WinApkExec.command(new String[] {elf.getPath(), "a b", "c"}, env);
        List<String> c = readBack(cmd);
        check("an ELF program goes through winapk-runtime.exe --exec",
                cmd[0].equals(runtime) && cmd[1].equals("--exec"), cmd[0] + " " + cmd[1]);
        int dash = c.indexOf("--");
        check("the mapping and the app's data", c.contains("--android-root") && c.contains("--app")
                && c.contains("com.example.app"), c);
        int job = c.indexOf("--app-job");
        check("the app's process group", job > 0 && job < dash && c.get(job + 1).equals("1234:5678"), c);
        check("only the variable the app changed", c.contains("WINAPK_EXEC_TEST=set by the app")
                && c.stream().filter("--env"::equals).count() == 1, c);
        // The environment of the app's native code, and over it what the builder changed.
        Map<String, String> changed = new HashMap<>(System.getenv());
        changed.put("SET_BY_BOTH", "the builder's");
        String[] guest = {"PATH=/system/bin", "SET_BY_NATIVE=with setenv", "SET_BY_BOTH=native's", "EMPTY="};
        List<String> g = readBack(jdk.internal.util.WinApkExec.command(new String[] {elf.getPath()}, changed, guest));
        List<String> vars = new ArrayList<>();
        for (int i = 0; i < g.indexOf("--"); i++) {
            if (g.get(i).equals("--env")) vars.add(g.get(++i));
        }
        check("the native code's environment, the builder's changes over it", vars.equals(Arrays.asList(
                "PATH=/system/bin", "SET_BY_NATIVE=with setenv", "SET_BY_BOTH=the builder's", "EMPTY=")), vars);
        List<String> untouched = readBack(jdk.internal.util.WinApkExec.command(new String[] {elf.getPath()}, null, guest));
        check("the same for a builder whose environment the app never asked for",
                untouched.stream().filter("--env"::equals).count() == 4 && untouched.contains("SET_BY_BOTH=native's"),
                untouched);
        boolean hostLeaks = false;
        for (Map.Entry<String, String> e : System.getenv().entrySet()) {
            hostLeaks |= vars.contains(e.getKey() + "=" + e.getValue());
        }
        check("none of the host's variables", !hostLeaks, vars);
        check("then the program and the app's argv", dash > 0 && c.get(dash + 1).equals(elf.getPath())
                && c.subList(dash + 2, c.size()).equals(Arrays.asList(elf.getPath(), "a b", "c")), c);
        // What an app may put in an argument: each is read back as it was, and none is the runtime's.
        String[] odd = {elf.getPath(), "", "a \"q\" b", "tail\\", "a b\\", "x\" --apk \"C:\\other.apk", "--apk",
                "tab\there", "\\\"", "no\u00a0break"};
        Map<String, String> oddEnv = new HashMap<>(System.getenv());
        oddEnv.put("WINAPK_EXEC_TEST", "a\" -- \"b\\");
        String[] oddCmd = jdk.internal.util.WinApkExec.command(odd.clone(), oddEnv);
        List<String> o = readBack(oddCmd);
        int oddDash = o.indexOf("--");
        check("--exec is the first argument, as written", oddCmd[1].equals("--exec"), oddCmd[1]);
        check("an argument with quotes, a final backslash or nothing in it is one argument",
                oddDash > 0 && o.subList(oddDash + 2, o.size()).equals(Arrays.asList(odd)), o);
        check("and so is a variable's value", o.indexOf("WINAPK_EXEC_TEST=a\" -- \"b\\") == o.indexOf("--env") + 1
                && o.indexOf("--env") < oddDash, o);
        String[] plain = {text.getPath(), "x"};
        check("any other file as it is", jdk.internal.util.WinApkExec.command(plain.clone(), null)[0]
                .equals(text.getPath()), null);
        String[] windows = {"cmd.exe", "/c", "echo"};
        check("a Windows program as it is", Arrays.equals(jdk.internal.util.WinApkExec.command(windows.clone(), null),
                windows), null);
        check("a host working directory as it is", "C:\\x".equals(jdk.internal.util.WinApkExec.directory("C:\\x")),
                null);
        elf.delete();
        text.delete();

        if (args.length > 0) {
            // No app's job here (the runtime holds one): the program is this test's child as it is.
            System.clearProperty("winapk.app.job");
            // For real: ProcessBuilder, the Process's streams, waitFor.
            ProcessBuilder pb = new ProcessBuilder(new File(args[0]).getAbsolutePath(), "exit=5", "from java",
                    "a \"q\" b", "tail\\", "", "--apk");
            pb.environment().put("WINAPK_EXEC_TEST", "from the builder");
            Process p = pb.start();
            try (OutputStream in = p.getOutputStream()) {
                in.write("lower\n".getBytes(StandardCharsets.UTF_8));
            }
            String out = new String(readAll(p.getInputStream()), StandardCharsets.UTF_8);
            String err = new String(readAll(p.getErrorStream()), StandardCharsets.UTF_8);
            int code = p.waitFor();
            check("the program's output", out.contains("argv:from java\n") && out.contains("env:from the builder\n")
                    && out.contains("LOWER\n"), out);
            check("its arguments as the app gave them", out.contains("argc=7\n") && out.contains("argv:a \"q\" b\n")
                    && out.contains("argv:tail\\\n") && out.contains("argv:\n") && out.contains("argv:--apk\n"), out);
            check("its stderr, nothing of the runtime's", err.equals("to stderr\n"), err);
            check("its exit status", code == 5, code);
        }

        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }

    /** The arguments of `cmd` as the process it starts reads them: the line ProcessImpl writes (an
     *  argument with a space and no quotes around it gets them, any other is written as it is), split as
     *  the C runtime splits it (windows/include/winapk/command_line.h, command_line_argument). */
    private static List<String> readBack(String[] cmd) {
        StringBuilder line = new StringBuilder();
        for (int i = 1; i < cmd.length; i++) {
            String a = cmd[i];
            boolean quoted = a.length() >= 2 && a.startsWith("\"") && a.endsWith("\"");
            boolean space = a.isEmpty();
            for (char ch : a.toCharArray()) space |= Character.isSpaceChar(ch) || Character.isWhitespace(ch);
            line.append(' ').append(!quoted && space ? "\"" + a + "\"" : a);
        }
        List<String> out = new ArrayList<>();
        out.add(cmd[0]);
        String s = line.toString();
        for (int i = 0;;) {
            while (i < s.length() && (s.charAt(i) == ' ' || s.charAt(i) == '\t')) i++;
            if (i >= s.length()) return out;
            StringBuilder cur = new StringBuilder();
            boolean in = false;
            for (; i < s.length() && (in || (s.charAt(i) != ' ' && s.charAt(i) != '\t')); i++) {
                char ch = s.charAt(i);
                if (ch == '\\') {
                    int slashes = 0;
                    for (; i < s.length() && s.charAt(i) == '\\'; i++) slashes++;
                    if (i < s.length() && s.charAt(i) == '"') {
                        cur.append("\\".repeat(slashes / 2));
                        if (slashes % 2 == 1) cur.append('"');
                        else in = !in;
                    } else {
                        cur.append("\\".repeat(slashes));
                        i--;
                    }
                } else if (ch == '"') {
                    if (in && i + 1 < s.length() && s.charAt(i + 1) == '"') {
                        cur.append('"');
                        i++;
                    } else {
                        in = !in;
                    }
                } else {
                    cur.append(ch);
                }
            }
            out.add(cur.toString());
        }
    }

    private static byte[] readAll(InputStream in) throws Exception {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        int n;
        while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        return out.toByteArray();
    }
}
