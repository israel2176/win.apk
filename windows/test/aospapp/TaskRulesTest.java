// The task's rules that are ActivityTaskManagerService's and ActivityManagerService's on Android, on the
// harness of AospAppLifecycleTest (whose setUp this reuses), in one process of the app:
//
//   * a start of the app's with no package named does not reach an activity of its own that is not
//     exported (the app targets Android 14), nor its own filter for a web link no assetlinks.json
//     backs: ActivityNotFoundException here, where nothing else answers; with the package named, the
//     unexported activity starts;
//   * a no-history activity (android:noHistory) is finished once the activity started over it is
//     resumed, with no finish() of its own;
//   * startActivities with TaskStackBuilder's flags on its first intent (FLAG_ACTIVITY_NEW_TASK |
//     FLAG_ACTIVITY_CLEAR_TASK) replaces the task: the activities that were in it are destroyed, only
//     the last of the new ones is made, and the one under it when the last finishes;
//   * the application gets TRIM_MEMORY_UI_HIDDEN once when the task goes behind and its activity has
//     stopped, none while activities only change places, and again the next time it goes behind;
//   * a no-history activity (FLAG_ACTIVITY_NO_HISTORY) that a full-screen page of the host's hides is
//     finished; when it was the task's last, the task ends only once the page has gone;
//   * the resumed activity hears onTopResumedActivityChanged(true) after its onResume and (false)
//     before its onPause; the host's window losing the focus to another program's leaves it resumed
//     and tells it (false), the focus back (true), each once; a task behind or resumed in a window
//     without the focus is told nothing until the window has the focus.
//
//   windows/test/aospapp/run.sh <stage> <deps>   (AOSPAPP_TESTS=tasks for this one alone)
//
// Prints each callback and check, then "ALL PASSED" or "FAILED: ..." and exits 0 or 1.

package com.winapk.lifecycletest;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.ComponentCallbacks2;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.res.Configuration;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;

import com.winapk.aospapp.AospAppHost;

import java.util.ArrayList;
import java.util.List;
import java.util.Map;

public class TaskRulesTest {
    static final String PKG = AospAppLifecycleTest.PKG;
    static final String ACTION_HIDDEN = PKG + ".HIDDEN";
    static final List<String> log = new ArrayList<>();

    static synchronized void note(String s) {
        log.add(s);
        System.out.println("  " + s);
    }

    static synchronized int count(String s) {
        int n = 0;
        for (String l : log) if (l.equals(s)) n++;
        return n;
    }

    static synchronized boolean before(String first, String then) {
        int a = log.indexOf(first), b = log.indexOf(then);
        return a >= 0 && (b < 0 || a < b);
    }

    /** The place in the log of the `n`th `s` (from 1), or -1. */
    static synchronized int nth(String s, int n) {
        for (int i = 0; i < log.size(); i++) if (log.get(i).equals(s) && --n == 0) return i;
        return -1;
    }

    static final String TOP = ".onTopResumedActivityChanged ";

    /** Whether no activity was told the same top resumed state twice in a row, the first true. */
    static synchronized boolean topResumedAlternates() {
        java.util.Map<String, Boolean> last = new java.util.HashMap<>();
        for (String l : log) {
            int at = l.indexOf(TOP);
            if (at < 0) continue;
            boolean onTop = l.endsWith("true");
            if (last.getOrDefault(l.substring(0, at), false) == onTop) return false;
            last.put(l.substring(0, at), onTop);
        }
        return true;
    }

    static void fail(String what) {
        System.out.println("FAILED: " + what + "; callbacks " + log);
        System.out.flush();
        Runtime.getRuntime().halt(1);
    }

    static void check(boolean ok, String what) {
        System.out.println((ok ? "  ok: " : "  FAILED: ") + what);
        if (!ok) fail(what);
    }

    static Handler main() { return new Handler(Looper.getMainLooper()); }

    public static class App extends android.app.Application {
        @Override public void onTrimMemory(int level) {
            super.onTrimMemory(level);
            note("App.onTrimMemory " + level);
            if (level != ComponentCallbacks2.TRIM_MEMORY_UI_HIDDEN) return;
            // The one for the host's page over Solo: checked there.
            if (count("Solo.onCreate") > 0) return;
            int n = count("App.onTrimMemory " + level);
            if (n == 1) {
                check(before("Detail.onStop", "App.onTrimMemory " + level),
                        "TRIM_MEMORY_UI_HIDDEN comes once the task's activity has stopped");
            } else {
                check(n == 2 && count("Root.onStop") == 2, "it comes again the next time the task goes behind: " + n);
            }
            // Windows tells a minimized window that it lost the focus, after the task went behind:
            // nothing more for its activity, told already.
            if (n == 1) AospAppHost.INSTANCE.hostFocusChanged(false);
            // The window comes back.
            main().postDelayed(AospAppHost.INSTANCE::taskToFront, 300);
        }
    }

    public static class Base extends Activity {
        String name() { return getClass().getSimpleName(); }

        @Override protected void onCreate(Bundle b) {
            super.onCreate(b);
            note(name() + ".onCreate");
        }

        @Override protected void onResume() {
            super.onResume();
            note(name() + ".onResume");
        }

        @Override protected void onPause() {
            super.onPause();
            note(name() + ".onPause");
        }

        @Override protected void onStop() {
            super.onStop();
            note(name() + ".onStop");
        }

        @Override public void onTopResumedActivityChanged(boolean isTopResumedActivity) {
            super.onTopResumedActivityChanged(isTopResumedActivity);
            note(name() + TOP + isTopResumedActivity);
        }

        @Override protected void onDestroy() {
            super.onDestroy();
            note(name() + ".onDestroy" + (isFinishing() ? " finishing" : ""));
        }
    }

    public static class Root extends Base {
        @Override protected void onResume() {
            super.onResume();
            if (count("Root.onCreate") == 1) {
                boolean thrown = false;
                try {
                    startActivity(new Intent(ACTION_HIDDEN));
                } catch (ActivityNotFoundException e) {
                    thrown = true;
                }
                check(thrown, "an intent with no package does not start the app's unexported activity (target 34)");
                thrown = false;
                try {
                    startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse("https://unverified.example/page")));
                } catch (ActivityNotFoundException e) {
                    thrown = true;
                }
                check(thrown, "a web link with no package does not start the app's unverified filter for it");
                startActivity(new Intent(this, Gate.class));
                return;
            }
            // The Root startActivities put under Detail, made when Detail finished.
            check(count("Detail.onResume") == 3 && count("Root.onCreate") == 2,
                    "the record under startActivities' top is made when the top finishes");
            if (count("Root.onResume") == 2) {
                // The task behind a second time: the trim is due again.
                main().postDelayed(AospAppHost.INSTANCE::hostMinimized, 300);
            } else {
                check(count("App.onTrimMemory " + ComponentCallbacks2.TRIM_MEMORY_UI_HIDDEN) == 2,
                        "TRIM_MEMORY_UI_HIDDEN came for each time the task went behind");
                // The task's only activity, no-history by its intent's flag.
                startActivity(new Intent(this, Solo.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK
                        | Intent.FLAG_ACTIVITY_CLEAR_TASK | Intent.FLAG_ACTIVITY_NO_HISTORY));
            }
        }
    }

    /** android:noHistory. */
    public static class Gate extends Base {
        @Override protected void onResume() {
            super.onResume();
            startActivity(new Intent(this, Next.class));
        }

        @Override protected void onDestroy() {
            super.onDestroy();
            check(isFinishing(), "the no-history activity is finished, not only destroyed");
            check(before("Next.onResume", "Gate.onDestroy finishing"), "once the activity over it is resumed");
            // TaskStackBuilder.startActivities: the first intent replaces the task.
            main().post(() -> Next.it.startActivities(new Intent[] {
                    new Intent(Next.it, Root.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK),
                    new Intent(Next.it, Detail.class)}));
        }
    }

    public static class Next extends Base {
        static Next it;

        @Override protected void onResume() {
            super.onResume();
            it = this;
            check(count("Hidden.onCreate") == 0 && count("Web.onCreate") == 0,
                    "neither refused start made an activity");
        }
    }

    public static class Detail extends Base {
        @Override protected void onResume() {
            super.onResume();
            switch (count("Detail.onResume")) {
                case 1:
                    check(count("Next.onStop") == 0 && count("Next.onDestroy finishing") == 0,
                            "startActivities' top is made once the resumed activity has paused, before it is destroyed");
                    main().postDelayed(() -> {
                        check(count("Root.onDestroy finishing") == 1 && count("Next.onDestroy finishing") == 1,
                                "FLAG_ACTIVITY_CLEAR_TASK on startActivities' first intent finished what was in the task");
                        check(count("Root.onCreate") == 1, "the record under startActivities' top is not made yet");
                        check(count("App.onTrimMemory " + ComponentCallbacks2.TRIM_MEMORY_UI_HIDDEN) == 0,
                                "no TRIM_MEMORY_UI_HIDDEN while activities change places in front");
                        check(count("Detail" + TOP + "true") == 1 && count("Detail" + TOP + "false") == 0
                                        && before("Detail.onResume", "Detail" + TOP + "true"),
                                "the resumed activity is told it is the top resumed one, after onResume");
                        check(count("Next" + TOP + "true") == 1
                                        && nth("Next" + TOP + "false", 1) < nth("Next.onPause", 1),
                                "the one it was started over was told it no longer is, before onPause");
                        // Another program's window takes the focus.
                        AospAppHost.INSTANCE.hostFocusChanged(false);
                        main().postDelayed(() -> {
                            check(count("Detail" + TOP + "false") == 1 && count("Detail.onPause") == 0,
                                    "the host's window without the focus: onTopResumedActivityChanged(false), still resumed");
                            AospAppHost.INSTANCE.hostFocusChanged(false);
                            AospAppHost.INSTANCE.hostFocusChanged(true);
                            main().postDelayed(() -> {
                                check(count("Detail" + TOP + "false") == 1 && count("Detail" + TOP + "true") == 2
                                                && count("Detail.onResume") == 1,
                                        "the focus back: onTopResumedActivityChanged(true), once per change");
                                // The window minimized: the task behind.
                                AospAppHost.INSTANCE.hostMinimized();
                            }, 300);
                        }, 300);
                    }, 1500);
                    break;
                case 2:
                    check(count("App.onTrimMemory " + ComponentCallbacks2.TRIM_MEMORY_UI_HIDDEN) == 1,
                            "TRIM_MEMORY_UI_HIDDEN came once for the task behind");
                    check(count("Detail" + TOP + "false") == 2
                                    && nth("Detail" + TOP + "false", 2) < nth("Detail.onPause", 1),
                            "the task behind: its top was told once, before onPause, and not again for the focus");
                    // Restored, the window has not the focus yet: resumed, and the top resumed one
                    // only once Windows says it has.
                    main().postDelayed(() -> {
                        check(count("Detail" + TOP + "true") == 2, "resumed in a window without the focus: not told");
                        AospAppHost.INSTANCE.hostFocusChanged(true);
                        main().postDelayed(() -> {
                            check(count("Detail" + TOP + "true") == 3 && count("Detail.onResume") == 2,
                                    "told once the window has the focus");
                            // With the package named, the unexported activity is the app's to start.
                            startActivity(new Intent(ACTION_HIDDEN).setPackage(PKG));
                        }, 300);
                    }, 300);
                    break;
                default:
                    finish();
                    break;
            }
        }
    }

    /** Started with FLAG_ACTIVITY_NO_HISTORY as the task's only activity; a full-screen page of the
     *  host's (a picker, the camera, a settings page) then hides it. */
    public static class Solo extends Base {
        @Override protected void onResume() {
            super.onResume();
            main().postDelayed(() -> {
                com.macapk.loader.SpecialAccessHandler.Cover page = AospAppHost.INSTANCE.hostCover(true);
                page.cover();
                main().postDelayed(() -> {
                    check(count("Solo.onDestroy finishing") == 1,
                            "a no-history activity the host's page hides is finished");
                    check(count("task empty") == 0, "the task does not end while the page is in its place");
                    check(count("App.onTrimMemory " + ComponentCallbacks2.TRIM_MEMORY_UI_HIDDEN) == 3,
                            "TRIM_MEMORY_UI_HIDDEN came for the app hidden by the page");
                    page.uncover();
                }, 1000);
            }, 500);
        }
    }

    /** android:exported="false", with a filter for ACTION_HIDDEN. */
    public static class Hidden extends Base {
        @Override protected void onResume() {
            super.onResume();
            finish();
        }
    }

    /** A filter for https://unverified.example, which no assetlinks.json backs. */
    public static class Web extends Base {
    }

    static final String MANIFEST = "<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\""
            + " package=\"" + PKG + "\">\n"
            + "  <application android:name=\".TaskRulesTest$App\"/>\n"
            + "</manifest>\n";

    public static void main(String[] args) throws Exception {
        System.out.println("== the task's rules");
        ApplicationInfo ai = AospAppLifecycleTest.setUp(MANIFEST, App.class.getName());
        ActivityInfo gate = AospAppLifecycleTest.activity(ai, Gate.class);
        gate.flags |= ActivityInfo.FLAG_NO_HISTORY;
        ActivityInfo hidden = AospAppLifecycleTest.activity(ai, Hidden.class);
        hidden.exported = false;
        ActivityInfo web = AospAppLifecycleTest.activity(ai, Web.class);
        Map<String, ActivityInfo> activities = Map.of(
                Root.class.getName(), AospAppLifecycleTest.activity(ai, Root.class),
                Gate.class.getName(), gate,
                Next.class.getName(), AospAppLifecycleTest.activity(ai, Next.class),
                Detail.class.getName(), AospAppLifecycleTest.activity(ai, Detail.class),
                Solo.class.getName(), AospAppLifecycleTest.activity(ai, Solo.class),
                Hidden.class.getName(), hidden,
                Web.class.getName(), web);
        Configuration config = new Configuration();
        config.setToDefaults();
        config.screenWidthDp = 360;
        config.screenHeightDp = 640;
        config.densityDpi = 320;
        config.orientation = Configuration.ORIENTATION_PORTRAIT;
        config.setLocale(java.util.Locale.US);
        Intent launch = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER)
                .setClassName(PKG, Root.class.getName());
        // The package manager's answers: a component's activity, the unexported one for its action,
        // the app's web filter for a link.
        com.winapk.aospapp.AospApp.start(ai, config,
                (intent, type) -> intent.getComponent() != null ? activities.get(intent.getComponent().getClassName())
                        : ACTION_HIDDEN.equals(intent.getAction()) ? hidden
                        : Intent.ACTION_VIEW.equals(intent.getAction()) && intent.getData() != null ? web : null,
                TaskRulesTest.class.getClassLoader(),
                AospAppLifecycleTest.packageManager(ai.sourceDir, ai), launch,
                () -> {
                    note("task empty");
                    check(count("Root.onCreate") == 2 && count("Root.onDestroy finishing") == 2,
                            "both Roots were finished, each by a start that replaced its task");
                    check(count("Solo.onCreate") == 1 && count("Solo.onDestroy finishing") == 1,
                            "the task ended once the host's page over its last activity had gone");
                    check(count("Gate.onCreate") == 1 && count("Hidden.onCreate") == 1 && count("Web.onCreate") == 0,
                            "each activity was made as often as Android makes it");
                    check(topResumedAlternates(), "no activity was told the same top resumed state twice");
                    System.out.println("ALL PASSED");
                    System.out.flush();
                    Runtime.getRuntime().halt(0);
                });
        Thread watchdog = new Thread(() -> {
            try { Thread.sleep(60_000); } catch (InterruptedException e) { return; }
            fail("TIMEOUT");
        });
        watchdog.setDaemon(true);
        watchdog.start();
        java.lang.reflect.Method next = android.os.MessageQueue.class.getDeclaredMethod("next");
        next.setAccessible(true);
        android.os.MessageQueue q = Looper.myQueue();
        for (;;) {
            android.os.Message msg = (android.os.Message) next.invoke(q);
            if (msg == null) return;
            try {
                if (msg.getTarget() != null) msg.getTarget().dispatchMessage(msg);
                else if (msg.getCallback() != null) msg.getCallback().run();
            } catch (Throwable t) {
                t.printStackTrace(System.out);
                fail("exception: " + t);
            }
        }
    }
}
