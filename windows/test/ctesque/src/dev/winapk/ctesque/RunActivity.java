package dev.winapk.ctesque;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.ComponentName;
import android.content.Context;
import android.os.Build;
import android.os.Bundle;
import android.os.Looper;
import android.util.Log;
import androidx.test.filters.SdkSuppress;
import androidx.test.runner.MonitoringInstrumentation;
import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.io.PrintWriter;
import java.io.StringWriter;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import org.junit.runner.Description;
import org.junit.runner.JUnitCore;
import org.junit.runner.Request;
import org.junit.runner.Runner;
import org.junit.runner.manipulation.Filter;
import org.junit.runner.manipulation.NoTestsRemainException;
import org.junit.runner.notification.Failure;
import org.junit.runner.notification.RunListener;
import org.robolectric.annotation.Config;

/**
 * Runs the test classes assets/tests.txt names as `am instrument` would: androidx.test's instrumentation is
 * made the process's, then runs them on its own thread. Log tag CTESQUE: RUN, then PASS, SKIP or FAIL.
 */
public class RunActivity extends Activity {
    private static final String TAG = "CTESQUE";

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        try {
            Class<?> threadClass = Class.forName("android.app.ActivityThread");
            Object thread = threadClass.getMethod("currentActivityThread").invoke(null);
            Instrumentation run = new Run();
            for (Method m : Instrumentation.class.getDeclaredMethods()) {
                if (!m.getName().equals("init") || m.getParameterCount() != 6) continue;
                m.setAccessible(true);
                m.invoke(run, thread, getApplicationContext(), getApplicationContext(),
                        new ComponentName(this, Run.class), null, null);
            }
            Field field = threadClass.getDeclaredField("mInstrumentation");
            field.setAccessible(true);
            field.set(thread, run);
            run.onCreate(new Bundle());
            run.callApplicationOnCreate(getApplication());
        } catch (Exception e) {
            Log.e(TAG, "END no instrumentation", e);
            System.exit(1);
        }
    }

    /** The instrumentation: its thread runs the classes. */
    public static class Run extends MonitoringInstrumentation {
        @Override
        public void onCreate(Bundle arguments) {
            super.onCreate(arguments);
            start();
        }

        @Override
        public void onStart() {
            super.onStart();
            Looper.prepare();  // Robolectric runs its tests on the main looper's thread
            JUnitCore core = new JUnitCore();
            core.addListener(new Lines());
            Context context = getTargetContext();
            try (BufferedReader in = new BufferedReader(new InputStreamReader(context.getAssets().open("tests.txt")))) {
                for (String name = in.readLine(); name != null; name = in.readLine()) {
                    try {
                        Class<?> tests = Class.forName(name);
                        // With no test left Filter gives a "No tests found" failure of its own instead.
                        Runner runner = Request.aClass(tests).getRunner();
                        try {
                            new ThisAndroid(tests).apply(runner);
                        } catch (NoTestsRemainException e) {
                            Log.i(TAG, "SKIP " + name + ".class for other Android versions");
                            continue;
                        }
                        core.run(runner);
                    } catch (Throwable e) {
                        Log.i(TAG, "FAIL " + name + ".class " + first(e));
                    }
                }
            } catch (Exception e) {
                Log.e(TAG, "no tests", e);
            }
            Log.i(TAG, "END");
            System.exit(0);
        }
    }

    /** Leaves out what @Config says is for other Android versions, and what @SdkSuppress does. */
    private static class ThisAndroid extends Filter {
        private final Class<?> tests;

        ThisAndroid(Class<?> tests) {
            this.tests = tests;
        }

        private static boolean fits(Config config) {
            if (config == null) return true;
            int sdk = Build.VERSION.SDK_INT;
            boolean listed = config.sdk().length == 0;
            for (int one : config.sdk()) listed |= one == sdk || one < 0;
            return listed && (config.minSdk() < 0 || config.minSdk() <= sdk) && (config.maxSdk() < 0 || config.maxSdk() >= sdk);
        }

        private static boolean fits(SdkSuppress suppress) {
            int sdk = Build.VERSION.SDK_INT;
            return suppress == null || (suppress.minSdkVersion() <= sdk && suppress.maxSdkVersion() >= sdk);
        }

        @Override
        public boolean shouldRun(Description d) {
            if (!d.isTest()) return true;
            return fits(tests.getAnnotation(Config.class)) && fits(d.getAnnotation(Config.class))
                    && fits(tests.getAnnotation(SdkSuppress.class)) && fits(d.getAnnotation(SdkSuppress.class));
        }

        @Override
        public String describe() {
            return "this Android's";
        }
    }

    private static String first(Throwable e) {
        return String.valueOf(e).replace('\n', ' ');
    }

    private static class Lines extends RunListener {
        private boolean failed;

        private static String name(Description d) {
            return d.getClassName() + "." + (d.getMethodName() == null ? "class" : d.getMethodName());
        }

        @Override
        public void testStarted(Description d) {
            failed = false;
            Log.i(TAG, "RUN " + name(d));
        }

        @Override
        public void testFailure(Failure f) {
            failed = true;
            Log.i(TAG, "FAIL " + name(f.getDescription()) + " " + first(f.getException()));
            StringWriter trace = new StringWriter();
            f.getException().printStackTrace(new PrintWriter(trace));
            Log.d(TAG, trace.toString());
        }

        @Override
        public void testAssumptionFailure(Failure f) {
            failed = true;
            Log.i(TAG, "SKIP " + name(f.getDescription()) + " " + first(f.getException()));
        }

        @Override
        public void testIgnored(Description d) {
            Log.i(TAG, "SKIP " + name(d) + " ignored");
        }

        @Override
        public void testFinished(Description d) {
            if (!failed) Log.i(TAG, "PASS " + name(d));
        }
    }
}
