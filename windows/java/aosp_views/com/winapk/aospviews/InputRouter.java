// The in-process window manager's input dispatcher (docs/research/aosp-views.md, step V2): what
// InputDispatcher does with an event read from the device, for the host's events (AospInput) and
// the gamepad's (GamepadBridge), into the windows' own input path: each window's
// WindowInputEventReceiver (ViewRootImpl's), through NativeInputEventReceiver, on the main looper.
//
// As InputDispatcher does, simplified to one display and one task:
//   - a touch gesture goes to the window it went down in, top first in the compositor's order:
//     a window that is touchable (no FLAG_NOT_TOUCHABLE) and either contains the point or is
//     touch-modal (neither FLAG_NOT_FOCUSABLE nor FLAG_NOT_TOUCH_MODAL: a dialog takes every touch,
//     and its own Dialog.onTouchEvent cancels it on a touch outside, as on a phone); a window above
//     it that asked for FLAG_WATCH_OUTSIDE_TOUCH gets ACTION_OUTSIDE (a PopupWindow dismisses on
//     it). The gesture stays with that window until UP or CANCEL;
//   - a hover and a scroll go to the window under the pointer by the same test, and a window the
//     pointer leaves gets HOVER_EXIT;
//   - a key and a joystick go to the focused window: the topmost visible, focusable one (no
//     FLAG_NOT_FOCUSABLE). When that window changes, the old one hears onFocusEvent(false) and the
//     new one onFocusEvent(true) (ViewRootImpl.windowFocusChanged: what starts the IME's input).
//     While another program's window has Windows' focus no window of the app has it, as when
//     another task has the focus in multi-window: the activity stays resumed and its window
//     hears onFocusEvent(false), then true when the user comes back;
//   - an event reaches a window in its own coordinates: the display's, less its frame's origin;
//   - a key the window finishes unhandled becomes its fallback key (afterKey: Escape is BACK, a
//     controller's B is BACK and its A DPAD_CENTER), to the same window.
// Each window gets its own copy, which its receiver recycles when it finishes it.
package com.winapk.aospviews;

import android.view.InputEvent;
import android.view.InputEventReceiver;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.WindowManager;

import java.lang.ref.WeakReference;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.concurrent.ConcurrentHashMap;

final class InputRouter {
    private InputRouter() {}

    private static AospWindows.Win sTouchTarget, sHoverTarget, sFocused;
    /** Whether the host's window has Windows' input focus (AospInput.hostWindowFocusChanged). */
    private static boolean sHostFocused = true;

    /** The visible windows with a receiver, top first (the compositor's order, reversed). */
    static List<AospWindows.Win> topFirst() {
        List<AospWindows.Win> order = new ArrayList<>();
        for (AospWindows.Win w : AospWindows.sWindows.values()) {
            if (w.visible && w.attrs != null && NativeInputEventReceiver.receiverFor(w.inputChannel) != null
                    && !WindowAnimations.gone(w)) {
                order.add(w);
            }
        }
        order.sort(Compositor.order().reversed());
        return order;
    }

    private static boolean touchable(AospWindows.Win w) {
        return (w.attrs.flags & WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE) == 0;
    }

    private static boolean touchModal(AospWindows.Win w) {
        return (w.attrs.flags & (WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL)) == 0;
    }

    /** The window a pointer at (x, y) in display pixels lands in; with `outside`, the windows above
     *  it that watch outside touches. */
    private static AospWindows.Win windowAt(float x, float y, List<AospWindows.Win> outside) {
        for (AospWindows.Win w : topFirst()) {
            if (!touchable(w)) continue;
            boolean inside = w.frame.contains((int) x, (int) y);
            if (inside || touchModal(w)) return w;
            if (outside != null && (w.attrs.flags & WindowManager.LayoutParams.FLAG_WATCH_OUTSIDE_TOUCH) != 0) {
                outside.add(w);
            }
        }
        return null;
    }

    /** The window keys go to. */
    static AospWindows.Win focused() {
        if (!sHostFocused) return null;
        for (AospWindows.Win w : topFirst()) {
            if ((w.attrs.flags & WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE) == 0) return w;
        }
        return null;
    }

    /** The host's window gained or lost Windows' input focus: the focused window's, and the task's
     *  (its resumed activity is or is not the top resumed one). Main thread. */
    static void hostFocus(boolean focused) {
        sHostFocused = focused;
        windowsChanged();
        com.macapk.loader.app.AppHost app = com.macapk.loader.app.AppHost.get();
        if (app != null) app.hostFocusChanged(focused);
    }

    /** The windows changed (one came, went, showed or hid): moves the focus if it must. Main
     *  thread. */
    static void windowsChanged() {
        AospWindows.Win now = focused();
        if (now == sFocused) return;
        AospWindows.Win was = sFocused;
        sFocused = now;
        if (was != null) focus(was, false);
        if (now != null) focus(now, true);
        if (sTouchTarget != null && !AospWindows.sWindows.containsValue(sTouchTarget)) sTouchTarget = null;
        if (sHoverTarget != null && !AospWindows.sWindows.containsValue(sHoverTarget)) sHoverTarget = null;
    }

    private static void focus(AospWindows.Win w, boolean hasFocus) {
        InputEventReceiver r = NativeInputEventReceiver.receiverFor(w.inputChannel);
        if (r == null) return;
        try {
            r.onFocusEvent(hasFocus);
        } catch (RuntimeException e) {
            System.err.println(AospWindows.TAG + "focus to " + w.attrs.getTitle() + ": " + e);
        }
    }

    private static void deliver(AospWindows.Win w, InputEvent e) {
        InputEventReceiver r = NativeInputEventReceiver.receiverFor(w.inputChannel);
        if (r == null) return;
        if (Compositor.TRACE && (e instanceof KeyEvent
                || (e instanceof MotionEvent m && m.getActionMasked() != MotionEvent.ACTION_MOVE
                        && m.getActionMasked() != MotionEvent.ACTION_HOVER_MOVE))) {
            // Each key and each motion but the moves (a gesture's start, end and buttons).
            System.err.println(AospWindows.TAG + "input to " + w.attrs.getTitle() + ": " + (e instanceof MotionEvent m
                    ? MotionEvent.actionToString(m.getAction()) + " source=0x" + Integer.toHexString(m.getSource())
                            + " buttons=" + m.getButtonState() + " pointers=" + m.getPointerCount()
                            + " at " + m.getX() + "," + m.getY()
                            + (m.getActionMasked() == MotionEvent.ACTION_SCROLL
                                    ? " vscroll=" + m.getAxisValue(MotionEvent.AXIS_VSCROLL) : "")
                    : e.toString()));
        }
        try {
            NativeInputEventReceiver.read(r, e);
        } catch (RuntimeException ex) {
            System.err.println(AospWindows.TAG + "input to " + w.attrs.getTitle() + " threw:");
            ex.printStackTrace();
        }
    }

    private static MotionEvent inWindow(MotionEvent display, AospWindows.Win w) {
        MotionEvent e = MotionEvent.obtain(display);
        e.offsetLocation(-w.frame.left, -w.frame.top);
        return e;
    }

    /** A pointer event in display pixels. Main thread. */
    static void motion(MotionEvent ev) {
        windowsChanged();
        final int action = ev.getActionMasked();
        if (ev.isFromSource(android.view.InputDevice.SOURCE_CLASS_POINTER) && !ev.isHoverEvent()
                && action != MotionEvent.ACTION_SCROLL) {
            if (action == MotionEvent.ACTION_DOWN) {
                List<AospWindows.Win> outside = new ArrayList<>();
                sTouchTarget = windowAt(ev.getX(), ev.getY(), outside);
                for (AospWindows.Win w : outside) {
                    MotionEvent o = inWindow(ev, w);
                    o.setAction(MotionEvent.ACTION_OUTSIDE);
                    deliver(w, o);
                }
            }
            AospWindows.Win t = sTouchTarget;
            if (t != null) deliver(t, inWindow(ev, t));
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) sTouchTarget = null;
            return;
        }
        if (ev.isFromSource(android.view.InputDevice.SOURCE_CLASS_POINTER)) {
            AospWindows.Win t = windowAt(ev.getX(), ev.getY(), null);
            if (ev.isHoverEvent()) {
                if (sHoverTarget != null && sHoverTarget != t) {
                    MotionEvent exit = inWindow(ev, sHoverTarget);
                    exit.setAction(MotionEvent.ACTION_HOVER_EXIT);
                    deliver(sHoverTarget, exit);
                }
                sHoverTarget = action == MotionEvent.ACTION_HOVER_EXIT ? null : t;
            }
            if (t != null) deliver(t, inWindow(ev, t));
            return;
        }
        // A joystick, a trackball: the focused window.
        AospWindows.Win f = focused();
        if (f != null) deliver(f, MotionEvent.obtain(ev));
    }

    /** A key, to the focused window. Main thread. */
    static boolean key(KeyEvent ev) {
        windowsChanged();
        AospWindows.Win f = focused();
        if (f == null) return false;
        if (OnScreenKeyboard.shown()) {
            android.view.View v = focusedView();
            if (OnScreenKeyboard.back(ev, v != null ? v.getRootView() : null)) return true;
        }
        deliver(f, ev);
        return true;
    }

    // ---- fallback keys ------------------------------------------------------------------------
    //
    // InputDispatcher::afterKeyEventLockedInterruptable and PhoneWindowManager.dispatchUnhandledKey
    // (android14-release): when the window finishes a key unhandled, the key's initial down asks
    // its character map for a fallback (KeyCharacterMap.getFallbackAction) and latches it for the
    // key until its up; the down, its repeats and the up then go to the same window again as the
    // fallback key with FLAG_FALLBACK. A window that takes the original key after its fallback
    // started gets the fallback's up with FLAG_CANCELED. HOME is the one fallback no window gets:
    // the policy takes it and goes to the home screen, which Win.apk has none of, so it is dropped.

    /** A key a window was sent and has not finished. */
    private static final class Sent {
        final WeakReference<InputEventReceiver> receiver;
        final KeyEvent event;

        Sent(InputEventReceiver receiver, KeyEvent event) {
            this.receiver = new WeakReference<>(receiver);
            this.event = event;
        }
    }

    private static final ConcurrentHashMap<Integer, Sent> sSent = new ConcurrentHashMap<>();
    /** The fallback each held key latched, {key code, meta state}, by device and key code;
     *  KEYCODE_UNKNOWN when its down had none. Main thread. */
    private static final HashMap<Long, int[]> sFallbacks = new HashMap<>();

    /** NativeInputEventReceiver hands `ev` to the receiver as event `seq`. */
    static void keySent(int seq, InputEventReceiver receiver, KeyEvent ev) {
        if ((ev.getFlags() & KeyEvent.FLAG_FALLBACK) == 0) sSent.put(seq, new Sent(receiver, ev));
    }

    /** The receiver finished event `seq`. The fallback is the main thread's next message, as the
     *  dispatcher's is the connection's next event. */
    static void keyFinished(int seq, boolean handled) {
        Sent s = sSent.remove(seq);
        if (s != null) AospWindows.main().postAtFrontOfQueue(() -> afterKey(s, handled));
    }

    private static void afterKey(Sent s, boolean handled) {
        final KeyEvent ev = s.event;
        final long key = ((long) ev.getDeviceId() << 32) | (ev.getKeyCode() & 0xffffffffL);
        int[] fallback = sFallbacks.get(key);
        if (ev.getAction() == KeyEvent.ACTION_UP) sFallbacks.remove(key);
        final InputEventReceiver receiver = s.receiver.get();
        AospWindows.Win w = null;
        for (AospWindows.Win each : AospWindows.sWindows.values()) {
            if (receiver != null && NativeInputEventReceiver.receiverFor(each.inputChannel) == receiver) w = each;
        }
        if (handled) {
            if (fallback == null) return;
            sFallbacks.remove(key);
            if (fallback[0] != KeyEvent.KEYCODE_UNKNOWN && w != null) {
                fallbackKey(w, new KeyEvent(ev.getDownTime(), ev.getEventTime(), KeyEvent.ACTION_UP, fallback[0], 0,
                        fallback[1], ev.getDeviceId(), ev.getScanCode(),
                        ev.getFlags() | KeyEvent.FLAG_FALLBACK | KeyEvent.FLAG_CANCELED, ev.getSource()));
            }
            return;
        }
        final boolean initialDown = ev.getAction() == KeyEvent.ACTION_DOWN && ev.getRepeatCount() == 0;
        if (fallback == null && !initialDown) return;  // its down was handled: no fallback for the rest
        if (initialDown) {
            KeyCharacterMap.FallbackAction a = ev.getKeyCharacterMap().getFallbackAction(ev.getKeyCode(),
                    ev.getMetaState());
            fallback = a != null && a.keyCode != KeyEvent.KEYCODE_HOME ? new int[] {a.keyCode, a.metaState}
                    : new int[] {KeyEvent.KEYCODE_UNKNOWN, 0};
            if (a != null) a.recycle();
            sFallbacks.put(key, fallback);
        }
        if (fallback[0] == KeyEvent.KEYCODE_UNKNOWN || w == null) return;
        fallbackKey(w, new KeyEvent(ev.getDownTime(), ev.getEventTime(), ev.getAction(), fallback[0],
                ev.getRepeatCount(), fallback[1], ev.getDeviceId(), ev.getScanCode(),
                ev.getFlags() | KeyEvent.FLAG_FALLBACK, ev.getSource()));
    }

    private static void fallbackKey(AospWindows.Win w, KeyEvent ev) {
        if (OnScreenKeyboard.shown()) {
            android.view.View v = focusedView();
            if (OnScreenKeyboard.back(ev, v != null ? v.getRootView() : null)) return;
        }
        deliver(w, ev);
    }

    /** The focused window's focused view (the IME's anchor). Main thread only. */
    static android.view.View focusedView() {
        AospWindows.Win f = focused();
        InputEventReceiver r = f != null ? NativeInputEventReceiver.receiverFor(f.inputChannel) : null;
        if (r == null) return null;
        for (android.view.View root : rootsOf()) {
            android.view.ViewRootImpl vri = root.getViewRootImpl();
            if (vri != null && root.hasWindowFocus()) {
                android.view.View v = root.findFocus();
                if (v != null) return v;
            }
        }
        return null;
    }

    private static List<android.view.View> rootsOf() {
        try {
            return new ArrayList<>(android.view.WindowManagerGlobal.getInstance().getWindowViews());
        } catch (RuntimeException e) {
            return new ArrayList<>();
        }
    }
}
