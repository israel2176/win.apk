// A window's moves between its input channel and its receiver (com.winapk.aospviews.InputConsumer),
// as Android's libinput has them: batched until the frame, resampled to 5 ms before it.
// Run with the framework's jars (winapk-runtime --java-test).
package com.winapk.aospviews;

import android.os.Looper;
import android.view.InputChannel;
import android.view.InputDevice;
import android.view.InputEvent;
import android.view.InputEventReceiver;
import android.view.MotionEvent;
import android.view.VelocityTracker;

import java.util.ArrayList;
import java.util.List;

public final class InputConsumerTest {
    private static final long MS = 1_000_000L;
    private static final long T0 = 1_000 * MS;
    private static int sFailures;

    private static void check(String what, boolean ok) {
        System.out.println("  [" + (ok ? "PASS" : "FAIL") + "] " + what);
        if (!ok) sFailures++;
    }

    private static final class Receiver extends InputEventReceiver {
        final List<MotionEvent> got = new ArrayList<>();
        int pending;
        Receiver() { super(new InputChannel(), Looper.myLooper()); }
        @Override public void onInputEvent(InputEvent e) {
            got.add(MotionEvent.obtain((MotionEvent) e));
            finishInputEvent(e, true);
        }
        @Override public void onBatchedInputEventPending(int source) { pending++; }
        MotionEvent take() { return got.remove(0); }
    }

    /** A pointer at `raw` on the display, in a window whose origin is (100, 0). */
    private static MotionEvent at(int action, long time, float raw, int tool) {
        MotionEvent.PointerProperties p = new MotionEvent.PointerProperties();
        p.id = 0;
        p.toolType = tool;
        MotionEvent.PointerCoords c = new MotionEvent.PointerCoords();
        c.x = raw;
        c.y = 50;
        MotionEvent e = MotionEvent.obtain(T0 / MS, time / MS, action, 1, new MotionEvent.PointerProperties[] {p},
                new MotionEvent.PointerCoords[] {c}, 0, 0, 1f, 1f, 0, 0,
                tool == MotionEvent.TOOL_TYPE_MOUSE ? InputDevice.SOURCE_MOUSE : InputDevice.SOURCE_TOUCHSCREEN, 0);
        com.macapk.loader.InputSamples.setEventTimeNanos(e, time);
        e.offsetLocation(-100, 0);
        return e;
    }

    private static MotionEvent finger(int action, long ms, float raw) {
        return at(action, T0 + ms * MS, raw, MotionEvent.TOOL_TYPE_FINGER);
    }

    private static boolean near(float a, float b) { return Math.abs(a - b) < 0.01f; }

    public static void main(String[] args) {
        if (Looper.myLooper() == null) Looper.prepare();
        System.out.println("batching");
        Receiver r = new Receiver();
        NativeInputEventReceiver.read(r, finger(MotionEvent.ACTION_DOWN, 0, 200));
        check("a press comes at once", r.got.size() == 1 && r.take().getActionMasked() == MotionEvent.ACTION_DOWN);
        NativeInputEventReceiver.read(r, finger(MotionEvent.ACTION_MOVE, 4, 210));
        NativeInputEventReceiver.read(r, finger(MotionEvent.ACTION_MOVE, 8, 220));
        NativeInputEventReceiver.read(r, finger(MotionEvent.ACTION_MOVE, 12, 230));
        check("moves wait for the frame, asked for once", r.got.isEmpty() && r.pending == 1);
        check("the frame takes them", r.consumeBatchedInputEvents(T0 + 15 * MS) && r.got.size() == 1);
        MotionEvent e = r.take();
        check("  as one event, the earlier ones its history", e.getHistorySize() == 2
                && near(e.getHistoricalX(0), 110) && near(e.getHistoricalX(1), 120)
                && e.getHistoricalEventTimeNanos(1) == T0 + 8 * MS);
        check("  the position 5 ms before the frame, between two samples", near(e.getX(), 125) && near(e.getRawX(), 225)
                && e.getEventTimeNanos() == T0 + 10 * MS);
        MotionEvent.PointerCoords c = new MotionEvent.PointerCoords();
        e.getPointerCoords(0, c);
        check("  which says it was resampled", com.macapk.loader.InputSamples.resampled(c));
        check("the sample after it asks for the next frame", r.pending == 2);

        check("past the last sample", r.consumeBatchedInputEvents(T0 + 19 * MS) && r.got.size() == 1);
        e = r.take();
        check("  the finger goes on as it went, half a sample at most", near(e.getHistoricalX(0), 130) && near(e.getX(), 135));
        NativeInputEventReceiver.read(r, finger(MotionEvent.ACTION_MOVE, 13, 232));
        r.consumeBatchedInputEvents(-1);
        e = r.take();
        check("  a sample older than what was shown does not take it back", near(e.getX(), 135));

        NativeInputEventReceiver.read(r, finger(MotionEvent.ACTION_MOVE, 20, 260));
        NativeInputEventReceiver.read(r, finger(MotionEvent.ACTION_UP, 22, 260));
        check("a lift comes after the moves before it", r.got.size() == 2 && near(r.take().getX(), 160)
                && r.take().getActionMasked() == MotionEvent.ACTION_UP);

        System.out.println("a mouse");
        r = new Receiver();
        for (int i = 1; i <= 16; i++) {
            NativeInputEventReceiver.read(r, at(MotionEvent.ACTION_HOVER_MOVE, T0 + i * MS, 200 + i,
                    MotionEvent.TOOL_TYPE_MOUSE));
        }
        check("16 moves", r.consumeBatchedInputEvents(T0 + 32 * MS) && r.got.size() == 1);
        e = r.take();
        check("  one event, where the pointer is", e.getHistorySize() == 15 && near(e.getX(), 116));
        NativeInputEventReceiver.read(r, at(MotionEvent.ACTION_HOVER_MOVE, T0 + 40 * MS, 300, MotionEvent.TOOL_TYPE_MOUSE));
        check("a move newer than the frame waits, and asks for the next one",
                !r.consumeBatchedInputEvents(T0 + 41 * MS) && r.got.isEmpty() && r.pending == 3);

        System.out.println("the fling");
        r = new Receiver();
        VelocityTracker v = VelocityTracker.obtain();
        NativeInputEventReceiver.read(r, finger(MotionEvent.ACTION_DOWN, 0, 200));
        for (int t = 8; t <= 80; t += 8) {
            NativeInputEventReceiver.read(r, finger(MotionEvent.ACTION_MOVE, t, 200 + 2 * t));
            if (t % 16 == 0) r.consumeBatchedInputEvents(T0 + (t + 6) * MS);
        }
        for (MotionEvent m : r.got) v.addMovement(m);
        v.computeCurrentVelocity(1000);
        check("a finger at 2000 px/s is one (" + v.getXVelocity() + ")", Math.abs(v.getXVelocity() - 2000) < 20);

        System.out.println(sFailures == 0 ? "ALL PASSED" : sFailures + " FAILED");
        System.exit(sFailures == 0 ? 0 : 1);
    }
}
