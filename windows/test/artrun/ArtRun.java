// ArtRun.java -- a Java agent for an ART run-test on a plain JVM (run.sh): before the test's Main
// starts it loads artrun_host, the host natives the framework's classes reach. An agent and not a
// class that calls Main, so that the stack traces a test prints are the test's alone.
public final class ArtRun {
    public static void premain(String args, java.lang.instrument.Instrumentation instrumentation) {
        System.load(System.getProperty("artrun.host"));
    }
}
