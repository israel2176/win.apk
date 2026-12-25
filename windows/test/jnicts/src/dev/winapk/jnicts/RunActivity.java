package dev.winapk.jnicts;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;

import androidx.test.InstrumentationRegistry;

import java.util.Enumeration;

import junit.framework.AssertionFailedError;
import junit.framework.Test;
import junit.framework.TestCase;
import junit.framework.TestListener;
import junit.framework.TestResult;
import junit.framework.TestSuite;

/** Runs the CTS module's JUnit 3 classes on a thread of its own, as an instrumentation does, a log line per test. */
public class RunActivity extends Activity {
    private static final String[] CLASSES = {
        "JniStaticTest", "JniInstanceTest", "JniCTest", "JniCppTest",
    };

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        InstrumentationRegistry.context = getApplicationContext();
        new Thread("Instr: jnicts") {
            @Override public void run() { runAll(); }
        }.start();
    }

    private static void runAll() {
        for (String name : CLASSES) {
            try {
                TestSuite suite = new TestSuite(Class.forName("android.jni.cts." + name).asSubclass(TestCase.class));
                for (Enumeration<Test> tests = suite.tests(); tests.hasMoreElements(); ) run(name, tests.nextElement());
            } catch (Throwable t) {
                line("FAIL", name + ".<class>", t);
            }
        }
        Log.i("JNICTS", "END");
        System.exit(0);
    }

    private static void run(String suite, Test test) {
        String id = suite + "." + (test instanceof TestCase ? ((TestCase) test).getName() : test.toString());
        Log.i("JNICTS", "RUN " + id);
        Throwable[] failed = new Throwable[1];
        TestResult result = new TestResult();
        result.addListener(new TestListener() {
            @Override public void addError(Test t, Throwable e) { failed[0] = e; }
            @Override public void addFailure(Test t, AssertionFailedError e) { failed[0] = e; }
            @Override public void startTest(Test t) {}
            @Override public void endTest(Test t) {}
        });
        test.run(result);
        line(failed[0] == null ? "PASS" : "FAIL", id, failed[0]);
    }

    private static void line(String state, String id, Throwable why) {
        String text = why == null ? "" : " " + String.valueOf(why).replace('\n', ' ');
        Log.i("JNICTS", state + " " + id + text);
        if (why != null) Log.i("JNICTS", "stack of " + id, why);
    }
}
