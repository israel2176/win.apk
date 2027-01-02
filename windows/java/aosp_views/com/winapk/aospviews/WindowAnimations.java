// The window manager's animations (docs/research/aosp-views.md, "Window animations"): a dialog's,
// popup's or toast's window coming and going (WindowStateAnimator.applyAnimationLocked: the enter
// and exit animations of its LayoutParams.windowAnimations), and one activity's windows over
// another's (WM Shell's DefaultTransitionHandler: the activity's windowAnimationStyle, or what the app
// overrode: overridePendingTransition, overrideActivityTransition, ActivityOptions). The animations
// are AOSP's resources, loaded by its TransitionAnimation; each is evaluated at the display's frames
// on a thread of its own, as the server's, so a busy main thread does not hold it, and moves the
// windows' layers in the compositor's scene (Compositor.push): the views are not drawn again.
//
// What leaves the screen goes on being drawn until its animation has run. A window removed or hidden
// leaves its layer, with its last frame, in a Leaving; an activity that is to stop or be destroyed
// waits for the transition (whenSettled, ActivityTaskSupervisor.processStoppingAndFinishingActivities).
//
// Not here: the transitions between tasks (there is one task, in its own window), predictive back
// (there is no back gesture), the colour behind a transition (black here), and an app's shared-element
// transitions: a start with those options changes the windows at once.
package com.winapk.aospviews;

import android.graphics.Matrix;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.view.Choreographer;
import android.view.ContextThemeWrapper;
import android.view.WindowManager;
import android.view.animation.Animation;
import android.view.animation.Transformation;

import com.android.internal.R;
import com.android.internal.policy.AttributeCache;
import com.android.internal.policy.TransitionAnimation;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

public final class WindowAnimations {
    private WindowAnimations() {}

    /** WindowManagerService.MAX_ANIMATION_DURATION. */
    private static final long MAX_DURATION = 10 * 1000;
    /** Dimmer.DEFAULT_DIM_ANIM_DURATION. */
    static final long DIM_DURATION = 200;
    /** BLASTSyncEngine.METHOD_BLAST's timeout: an activity that has not drawn by then is waited for no more. */
    private static final long READY_TIMEOUT = 5000;

    /** One animation being run: of a window (`frame` its size) or of an activity's windows together. */
    static final class Run {
        final Animation animation;
        final long duration;
        final boolean exit;
        long start = -1;  // uptime ms of its first frame
        boolean ended;

        Run(Animation a, boolean exit, int width, int height) {
            this.exit = exit;
            a.initialize(width, height, AospWindows.widthPx(), AospWindows.heightPx());
            a.restrictDuration(MAX_DURATION);
            a.setStartTime(0);
            animation = a;
            duration = a.computeDurationHint();
        }

        /** The transformation at the frame's time; its end is noted. */
        Transformation at(long now) {
            if (start < 0) start = now;
            long t = Math.max(0, now - start);
            if (t >= duration) ended = true;
            Transformation out = new Transformation();
            animation.getTransformation(Math.min(t, duration), out);
            return out;
        }
    }

    /** A window on its way out: what the scene needs of it, and its layer, let go at the end. */
    static final class Leaving {
        final AospWindows.Win win;  // a copy: the window itself may be shown again meanwhile
        Leaving(AospWindows.Win win) { this.win = win; }
    }

    // Under Compositor.LOCK, as the scene is.
    static final List<Leaving> sLeaving = new ArrayList<>();
    static final Map<IBinder, Run> sActivityRuns = new HashMap<>();
    /** Activities whose closing animation is over, their windows not yet removed. */
    static final Set<IBinder> sGone = new HashSet<>();

    // Main thread.
    /** The transition being prepared (AppTransition's next one, TransitionController's collecting one). */
    private static final class Next {
        IBinder awaited;        // the activity to be on top, until its window has drawn
        boolean custom, none;   // overridePendingTransition or ActivityOptions; a scene transition
        String packageName;
        int enter, exit;
    }

    private static Next sNext;
    /** The window sNext waited for, drawn while another transition runs: sNext follows that one. */
    private static AospWindows.Win sReady;
    /** The finishing activity of the transition that runs. */
    private static IBinder sClosing;
    private static final Set<IBinder> sFinishing = new HashSet<>(), sTranslucent = new HashSet<>();
    /** overrideActivityTransition's: by activity, {enter, exit} for its opening and its closing. */
    private static final Map<IBinder, int[]> sOpenOverride = new HashMap<>(), sCloseOverride = new HashMap<>();
    private static final List<Runnable> sWaiting = new ArrayList<>();
    private static TransitionAnimation sLoader;
    private static Handler sHandler;
    private static Choreographer sChoreographer;
    private static boolean sFrameAsked;  // under Compositor.LOCK

    // ---- the frames ----------------------------------------------------------------------------

    /** Something moves: a frame of the scene at the next vsync. Under Compositor.LOCK. */
    static void askFrame() {
        if (sFrameAsked) return;
        sFrameAsked = true;
        if (sHandler == null) {
            HandlerThread t = new HandlerThread("android.anim", android.os.Process.THREAD_PRIORITY_DISPLAY);
            t.start();
            sHandler = new Handler(t.getLooper());
        }
        sHandler.post(() -> {
            if (sChoreographer == null) sChoreographer = Choreographer.getInstance();
            sChoreographer.postFrameCallback(nanos -> {
                synchronized (Compositor.LOCK) {
                    sFrameAsked = false;
                    Compositor.push(nanos / 1_000_000L);
                }
            });
        });
    }

    /** Animations ended at a frame (Compositor.push). Under Compositor.LOCK. */
    static void ended() {
        AospWindows.main().post(WindowAnimations::settle);
    }

    /** What ended is let go: the layers that left, the activities' runs. */
    private static void settle() {
        synchronized (Compositor.LOCK) {
            for (Leaving l : new ArrayList<>(sLeaving)) {
                Run group = l.win.attrs.token != null ? sActivityRuns.get(l.win.attrs.token) : null;
                if ((l.win.run == null || l.win.run.ended) && (group == null || transitionOver())) {
                    sLeaving.remove(l);
                    Compositor.detach(l.win);
                }
            }
            for (AospWindows.Win w : AospWindows.sWindows.values()) if (w.run != null && w.run.ended) w.run = null;
            if (!sActivityRuns.isEmpty() && transitionOver()) {
                // The closing activity's surface is hidden when the transition finishes; the activity
                // itself is destroyed only now.
                sActivityRuns.clear();
                if (sClosing != null) sGone.add(sClosing);
                sClosing = null;
            }
        }
        AospWindows.Win next = sReady;
        if (next != null && !running()) {
            sReady = null;
            if (sNext != null && next.visible && next.attrs.token == sNext.awaited) ready(next);
        }
        Compositor.compose();
        checkSettled();
    }

    private static void checkSettled() {
        if (busy()) return;
        List<Runnable> run = new ArrayList<>(sWaiting);
        sWaiting.clear();
        for (Runnable r : run) r.run();
    }

    /** Every activity's animation has reached its end: each holds its last frame until then. Under Compositor.LOCK. */
    private static boolean transitionOver() {
        for (Run r : sActivityRuns.values()) if (!r.ended) return false;
        return true;
    }

    private static boolean running() {
        synchronized (Compositor.LOCK) { return !sActivityRuns.isEmpty(); }
    }

    private static boolean busy() {
        synchronized (Compositor.LOCK) {
            return !sActivityRuns.isEmpty() || sNext != null && sNext.awaited != null;
        }
    }

    // ---- what the activity task manager tells (any thread) -----------------------------------

    /** Runs `then` on the main thread once no activity transition is prepared or running. */
    public static void whenSettled(Runnable then) {
        AospWindows.main().post(() -> {
            if (busy()) sWaiting.add(then); else then.run();
        });
    }

    /** An activity is to be on top: started, or the one under a finished one (its window may be there
     *  already, when what was over it did not cover it). */
    public static void activityResuming(IBinder token, boolean translucent, int animationType, String packageName,
            int enter, int exit) {
        AospWindows.main().post(() -> {
            if (translucent) sTranslucent.add(token);
            Next n = sNext != null ? sNext : (sNext = new Next());
            n.awaited = token;
            if (animationType == ANIM_CUSTOM) override(n, packageName, enter, exit);
            else if (animationType == ANIM_SCENE_TRANSITION || animationType == ANIM_OFF) n.none = true;
            synchronized (Compositor.LOCK) { sGone.remove(token); }
            AospWindows.main().postDelayed(() -> {
                if (sNext == n && n.awaited == token) {
                    sNext = null;
                    checkSettled();
                }
            }, READY_TIMEOUT);
            AospWindows.Win w = mainWindow(token);
            if (w != null && w.visible && w.shown) ready(w);
        });
    }

    /** ActivityOptions.ANIM_*, as the task manager reads them from the options. */
    public static final int ANIM_NONE = 0, ANIM_CUSTOM = 1, ANIM_SCENE_TRANSITION = 5;
    /** Started with FLAG_ACTIVITY_NO_ANIMATION. */
    public static final int ANIM_OFF = -2;

    /** A visible activity is finishing. */
    public static void activityFinishing(IBinder token) {
        AospWindows.main().post(() -> {
            sFinishing.add(token);
            if (sNext == null) sNext = new Next();
            // A trampoline: nothing of it will be drawn.
            if (sNext.awaited == token) sNext.awaited = null;
        });
    }

    /** The activity is gone. */
    public static void activityDestroyed(IBinder token) {
        AospWindows.main().post(() -> {
            sFinishing.remove(token);
            sTranslucent.remove(token);
            sOpenOverride.remove(token);
            sCloseOverride.remove(token);
            synchronized (Compositor.LOCK) { sGone.remove(token); }
            if (sNext != null && sNext.awaited == token) sNext = null;
            checkSettled();
        });
    }

    /** ActivityClientController.overridePendingTransition: of the transition being prepared, if one is. */
    public static void overridePending(String packageName, int enter, int exit) {
        AospWindows.main().post(() -> {
            if (sNext != null) override(sNext, packageName, enter, exit);
        });
    }

    private static void override(Next n, String packageName, int enter, int exit) {
        n.custom = true;
        n.packageName = packageName;
        n.enter = enter;
        n.exit = exit;
    }

    /** ActivityClientController.overrideActivityTransition, and with `set` false clearOverrideActivityTransition. */
    public static void overrideActivity(IBinder token, boolean open, boolean set, int enter, int exit) {
        AospWindows.main().post(() -> {
            Map<IBinder, int[]> of = open ? sOpenOverride : sCloseOverride;
            if (set) of.put(token, new int[] {enter, exit}); else of.remove(token);
        });
    }

    // ---- what the windows do (WindowSession) -----------------------------------------------------

    static boolean isMain(AospWindows.Win w) {
        return w.attrs != null && w.attrs.type == WindowManager.LayoutParams.TYPE_BASE_APPLICATION;
    }

    private static AospWindows.Win mainWindow(IBinder token) {
        for (AospWindows.Win w : AospWindows.sWindows.values()) if (isMain(w) && w.attrs.token == token) return w;
        return null;
    }

    /** The window has drawn since it became visible (WindowStateAnimator.commitFinishDrawingLocked, performShow). */
    static void drawn(AospWindows.Win w) {
        if (w.shown || !w.visible || w.attrs == null) return;
        synchronized (Compositor.LOCK) { w.shown = true; }  // a frame reads it under the lock
        if (isMain(w)) {
            if (sNext != null && sNext.awaited == w.attrs.token) ready(w);
        } else {
            Animation a = load(w, R.styleable.WindowAnimation_windowEnterAnimation);
            if (a != null) {
                Run run = new Run(a, false, w.frame.width(), w.frame.height());
                synchronized (Compositor.LOCK) { w.run = run; }  // a frame reads it under the lock
            }
        }
        Compositor.compose();
    }

    /** The window goes (removed, or hidden by its view): its layer stays while its exit animation runs, or
     *  while its activity's does. False when there is neither. */
    static boolean leaving(AospWindows.Win w) {
        if (!w.shown || w.layer == 0 || w.attrs == null) return false;
        synchronized (Compositor.LOCK) {
            Run run = null;
            Run group = w.attrs.token != null ? sActivityRuns.get(w.attrs.token) : null;
            if (group == null) {
                if (isMain(w) || sGone.contains(w.attrs.token)) return false;
                Animation a = load(w, R.styleable.WindowAnimation_windowExitAnimation);
                if (a == null) return false;
                run = new Run(a, true, w.frame.width(), w.frame.height());
            }
            AospWindows.Win copy = w.leave();
            copy.run = run;
            sLeaving.add(new Leaving(copy));
            return true;
        }
    }

    // ---- activity transitions --------------------------------------------------------------------

    /** The activity to be on top has drawn: the transition from what was, if anything of another activity shows. */
    private static void ready(AospWindows.Win top) {
        if (running()) {
            sReady = top;
            return;
        }
        Next n = sNext;
        sNext = null;
        AospWindows.Win other = null;
        for (AospWindows.Win w : AospWindows.sWindows.values()) {
            if (w == top || !isMain(w) || !w.visible || !w.shown || w.layer == 0 || w.attrs.token == top.attrs.token) {
                continue;
            }
            if (other == null || w.added > other.added) other = w;
        }
        if (other != null && !n.none) {
            // Above it, the one that finished: the transition closes it. Under it, this one opens over it.
            final boolean open = other.added < top.added;
            if (open || sFinishing.contains(other.attrs.token)) start(n, open, top, other);
        }
        if (other != null && sFinishing.contains(other.attrs.token)) {
            if (running()) {
                sClosing = other.attrs.token;
            } else {
                synchronized (Compositor.LOCK) { sGone.add(other.attrs.token); }
            }
        }
        Compositor.compose();
        checkSettled();
    }

    private static void start(Next n, boolean open, AospWindows.Win enter, AospWindows.Win exit) {
        // The style is the opening or closing activity's own (Transition.addCustomActivityTransition for
        // overrideActivityTransition, else getLayoutParamsForAnimationsStyle: the topmost's window).
        AospWindows.Win of = open ? enter : exit;
        int[] own = (open ? sOpenOverride : sCloseOverride).get(of.attrs.token);
        Animation in, out;
        if (own != null || n.custom) {
            String pkg = own != null ? of.attrs.packageName : n.packageName;
            in = custom(pkg, own != null ? own[0] : n.enter);
            out = custom(pkg, own != null ? own[1] : n.exit);
        } else {
            // A translucent activity opens and closes with an animation of its own, and nothing under it moves.
            boolean translucent = sTranslucent.contains(of.attrs.token);
            in = translucent && !open ? null : activity(of, open ? R.styleable.WindowAnimation_activityOpenEnterAnimation
                    : R.styleable.WindowAnimation_activityCloseEnterAnimation, translucent);
            out = translucent && open ? null : activity(of, open ? R.styleable.WindowAnimation_activityOpenExitAnimation
                    : R.styleable.WindowAnimation_activityCloseExitAnimation, translucent);
        }
        if (Compositor.TRACE) {
            System.err.println(AospWindows.TAG + "transition " + (open ? "open " : "close ") + of.attrs.getTitle()
                    + ": enter " + (in != null ? in.computeDurationHint() + " ms" : "none")
                    + ", exit " + (out != null ? out.computeDurationHint() + " ms" : "none"));
        }
        synchronized (Compositor.LOCK) {
            int w = AospWindows.widthPx(), h = AospWindows.heightPx();
            if (in != null) sActivityRuns.put(enter.attrs.token, new Run(in, false, w, h));
            if (out != null) sActivityRuns.put(exit.attrs.token, new Run(out, true, w, h));
        }
    }

    // ---- the animations' resources ---------------------------------------------------------------

    private static TransitionAnimation loader() {
        if (sLoader == null) {
            android.content.Context app = AospWindows.context();
            AttributeCache.init(app);
            sLoader = new TransitionAnimation(new ContextThemeWrapper(app, android.R.style.Theme_DeviceDefault), false,
                    "WindowManager");
        }
        return sLoader;
    }

    private static Animation load(AospWindows.Win w, int attr) {
        if (w.attrs.windowAnimations == 0) return null;
        try {
            Animation a = loader().loadAnimationAttr(w.attrs, attr, WindowManager.TRANSIT_OLD_NONE);
            if (Compositor.TRACE && a != null) {
                System.err.println(AospWindows.TAG + "window animation "
                        + (attr == R.styleable.WindowAnimation_windowEnterAnimation ? "enter " : "exit ")
                        + w.attrs.getTitle() + " type=" + w.attrs.type + ": " + a.computeDurationHint() + " ms");
            }
            return a;
        } catch (RuntimeException e) {  // a style of the app's that does not load: no animation
            System.err.println(AospWindows.TAG + "window animation of " + w.attrs.getTitle() + ": " + e);
            return null;
        }
    }

    private static Animation activity(AospWindows.Win of, int attr, boolean translucent) {
        try {
            return loader().loadAnimationAttr(of.attrs.packageName, of.attrs.windowAnimations, attr, translucent);
        } catch (RuntimeException e) {
            System.err.println(AospWindows.TAG + "transition of " + of.attrs.getTitle() + ": " + e);
            return null;
        }
    }

    private static Animation custom(String packageName, int res) {
        if (res == 0) return null;
        try {
            return loader().loadAnimationRes(packageName, res);
        } catch (RuntimeException e) {
            System.err.println(AospWindows.TAG + "transition animation 0x" + Integer.toHexString(res) + ": " + e);
            return null;
        }
    }

    // ---- a window's place at a frame (Compositor.push) ---------------------------------------------

    /** How a window is drawn: its own coordinates to the display's, its alpha, what of it is drawn. */
    static final class Drawn {
        final Matrix matrix = new Matrix();
        float alpha = 1f;
        android.graphics.Rect clip;        // in the window's coordinates; null for all of it
        android.graphics.Insets insets = android.graphics.Insets.NONE;  // negative: its edges drawn on past it
        boolean moved;
    }

    /** Under Compositor.LOCK. */
    static Drawn at(AospWindows.Win w, long now) {
        Drawn d = new Drawn();
        if (w.run != null) apply(d, w.run.at(now));
        d.matrix.postTranslate(w.frame.left, w.frame.top);
        Run group = w.attrs.token != null ? sActivityRuns.get(w.attrs.token) : null;
        if (group != null) apply(d, group.at(now));
        return d;
    }

    /** Its exit is over. Under Compositor.LOCK. */
    static boolean over(AospWindows.Win w) {
        return w.run != null && w.run.ended && w.run.exit;
    }

    /** Of an activity that has closed. */
    static boolean gone(AospWindows.Win w) {
        synchronized (Compositor.LOCK) { return sGone.contains(w.attrs.token); }
    }

    /** An animation reached its end and is still to be let go. Under Compositor.LOCK. */
    static boolean anyEnded() {
        if (!sActivityRuns.isEmpty() && transitionOver()) return true;
        for (AospWindows.Win w : AospWindows.sWindows.values()) if (w.run != null && w.run.ended) return true;
        for (Leaving l : sLeaving) if (l.win.run != null && l.win.run.ended) return true;
        return false;
    }

    private static void apply(Drawn d, Transformation t) {
        d.matrix.postConcat(t.getMatrix());
        d.alpha *= t.getAlpha();
        if (t.hasClipRect()) d.clip = new android.graphics.Rect(t.getClipRect());
        d.insets = android.graphics.Insets.min(d.insets, t.getInsets());
        d.moved = true;
    }
}
