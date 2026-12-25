// What Android's libinput does between a window's input channel and its receiver
// (frameworks/native/libs/input/InputTransport.cpp, InputConsumer, android-14): moves are batched
// until the next frame, then given to the window as one event with the earlier ones as its history,
// so a mouse that reports 1000 times a second costs one walk of the view tree per frame; and the
// position of a finger is resampled to 5 ms before the frame's time, between two samples or a little
// past the last one, so a list follows the finger evenly though the samples do not come at the
// display's rate. ViewRootImpl asks for the batch in its frame's input callback, or at once for a
// view that asked for unbuffered dispatch.
package com.winapk.aospviews;

import android.view.InputDevice;
import android.view.InputEvent;
import android.view.InputEventReceiver;
import android.view.MotionEvent;

import com.macapk.loader.InputSamples;

import java.util.ArrayList;
import java.util.List;

final class InputConsumer {

    private static final long RESAMPLE_LATENCY = 5_000_000L;
    private static final long RESAMPLE_MIN_DELTA = 2_000_000L;
    private static final long RESAMPLE_MAX_DELTA = 20_000_000L;
    private static final long RESAMPLE_MAX_PREDICTION = 8_000_000L;

    /** The moves waiting, one sample each: of one device and source. */
    private static final class Batch {
        final List<MotionEvent> samples = new ArrayList<>();
        MotionEvent head() { return samples.get(0); }
        boolean of(MotionEvent e) {
            return head().getDeviceId() == e.getDeviceId() && head().getSource() == e.getSource();
        }
    }

    /** Where the pointers of a touch were at a time, by pointer id. */
    private static final class History {
        long time;
        final android.util.SparseArray<MotionEvent.PointerCoords> at = new android.util.SparseArray<>();
        History() {}
        History(MotionEvent e) {
            time = e.getEventTimeNanos();
            for (int i = 0; i < e.getPointerCount(); i++) at.put(e.getPointerId(i), coords(e, i));
        }
        boolean samePlace(int id, History o) {
            MotionEvent.PointerCoords a = at.get(id), b = o.at.get(id);
            return a != null && b != null && a.x == b.x && a.y == b.y;
        }
    }

    /** A touch in progress: its last two real samples, and the last made-up one. */
    private static final class Touch {
        int device, source;
        History current, before, resampled = new History();
        void add(MotionEvent e) {
            before = current;
            current = new History(e);
        }
        boolean still(int id) { return before != null && current.samePlace(id, before); }
    }

    private final List<Batch> mBatches = new ArrayList<>();
    private final List<Touch> mTouches = new ArrayList<>();
    private boolean mPendingTold;

    private static MotionEvent.PointerCoords coords(MotionEvent e, int index) {
        MotionEvent.PointerCoords c = new MotionEvent.PointerCoords();
        e.getPointerCoords(index, c);
        return c;
    }

    /** An event off the channel. The receiver's looper, as everything here. */
    void read(InputEventReceiver receiver, InputEvent event) {
        if (!(event instanceof MotionEvent e)) {
            NativeInputEventReceiver.dispatch(receiver, event);
            return;
        }
        final int action = e.getActionMasked();
        Batch batch = batchOf(e);
        if (batch != null) {
            if (canAdd(batch, e)) {
                batch.samples.add(e);
                return;
            }
            mBatches.remove(batch);
            // A cancelled gesture's last moves have nobody to go to; any other event comes after them.
            if (action != MotionEvent.ACTION_CANCEL || !e.isFromSource(InputDevice.SOURCE_CLASS_POINTER)) {
                NativeInputEventReceiver.dispatch(receiver, merge(batch.samples));
            }
        }
        if (action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_HOVER_MOVE) {
            batch = new Batch();
            batch.samples.add(e);
            mBatches.add(batch);
            if (!mPendingTold) {
                mPendingTold = true;
                receiver.onBatchedInputEventPending(e.getSource());
            }
            return;
        }
        NativeInputEventReceiver.dispatch(receiver, updateTouch(e));
    }

    /** The moves due by the frame's time (all of them for -1). True when some were delivered. */
    boolean consumeBatched(InputEventReceiver receiver, long frameTime) {
        mPendingTold = false;
        boolean consumed = false;
        for (Batch batch : new ArrayList<>(mBatches)) {
            int due = batch.samples.size();
            // Every source's samples up to the resampler's time, as on Android.
            final long sampleTime = frameTime - RESAMPLE_LATENCY;
            if (frameTime >= 0) {
                due = 0;
                while (due < batch.samples.size() && batch.samples.get(due).getEventTimeNanos() <= sampleTime) due++;
                if (due == 0) continue;
            }
            List<MotionEvent> now = new ArrayList<>(batch.samples.subList(0, due));
            batch.samples.subList(0, due).clear();
            if (batch.samples.isEmpty()) mBatches.remove(batch);
            MotionEvent e = merge(now);
            if (frameTime >= 0) resample(sampleTime, e, batch.samples.isEmpty() ? null : batch.head());
            consumed = true;
            NativeInputEventReceiver.dispatch(receiver, e);
        }
        if (!mBatches.isEmpty() && !mPendingTold) {
            mPendingTold = true;
            receiver.onBatchedInputEventPending(mBatches.get(0).head().getSource());
        }
        return consumed;
    }

    private Batch batchOf(MotionEvent e) {
        for (Batch b : mBatches) if (b.of(e)) return b;
        return null;
    }

    private static boolean canAdd(Batch batch, MotionEvent e) {
        MotionEvent head = batch.head();
        if (head.getAction() != e.getAction() || head.getPointerCount() != e.getPointerCount()) return false;
        MotionEvent.PointerProperties a = new MotionEvent.PointerProperties(), b = new MotionEvent.PointerProperties();
        for (int i = 0; i < e.getPointerCount(); i++) {
            head.getPointerProperties(i, a);
            e.getPointerProperties(i, b);
            if (!a.equals(b)) return false;
        }
        return true;
    }

    /** One event of the samples: the last is where the pointers are, the others its history. */
    private MotionEvent merge(List<MotionEvent> samples) {
        MotionEvent into = updateTouch(samples.get(0));
        for (int i = 1; i < samples.size(); i++) {
            MotionEvent e = updateTouch(samples.get(i));
            MotionEvent.PointerCoords[] c = new MotionEvent.PointerCoords[e.getPointerCount()];
            for (int p = 0; p < c.length; p++) c[p] = coords(e, p);
            InputSamples.addBatchNanos(into, e.getEventTimeNanos(), c);
            e.recycle();
        }
        return into;
    }

    private Touch touchOf(MotionEvent e) {
        for (Touch t : mTouches) if (t.device == e.getDeviceId() && t.source == e.getSource()) return t;
        return null;
    }

    /** Notes a real sample (updateTouchState); the event as the window is to see it. */
    private MotionEvent updateTouch(MotionEvent e) {
        if (!e.isFromSource(InputDevice.SOURCE_CLASS_POINTER)) return e;
        Touch t = touchOf(e);
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                mTouches.remove(t);
                t = new Touch();
                t.device = e.getDeviceId();
                t.source = e.getSource();
                t.add(e);
                mTouches.add(t);
                return e;
            case MotionEvent.ACTION_MOVE:
                if (t == null) return e;
                t.add(e);
                return rewrite(t, e);
            case MotionEvent.ACTION_POINTER_DOWN:
                if (t == null) return e;
                t.resampled.at.remove(e.getPointerId(e.getActionIndex()));
                return rewrite(t, e);
            case MotionEvent.ACTION_POINTER_UP:
                if (t == null) return e;
                e = rewrite(t, e);
                t.resampled.at.remove(e.getPointerId(e.getActionIndex()));
                return e;
            case MotionEvent.ACTION_SCROLL:
                return t != null ? rewrite(t, e) : e;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                if (t == null) return e;
                mTouches.remove(t);
                return rewrite(t, e);
            default:
                return e;
        }
    }

    /** A finger the window was already shown further on, at a predicted place, does not go back to a sample
     *  older than that, nor when it has not moved since. */
    private static MotionEvent rewrite(Touch t, MotionEvent e) {
        MotionEvent.PointerCoords[] c = null;
        for (int i = 0; i < e.getPointerCount(); i++) {
            int id = e.getPointerId(i);
            MotionEvent.PointerCoords shown = t.resampled.at.get(id);
            if (shown == null) continue;
            if (e.getEventTimeNanos() >= t.resampled.time && !t.still(id)) {
                t.resampled.at.remove(id);
                continue;
            }
            if (c == null) {
                c = new MotionEvent.PointerCoords[e.getPointerCount()];
                for (int p = 0; p < c.length; p++) c[p] = coords(e, p);
            }
            c[i].x = shown.x;
            c[i].y = shown.y;
            InputSamples.setResampled(c[i], InputSamples.resampled(shown));
        }
        if (c == null) return e;
        // In place of the event's own sample, its raw position with it.
        MotionEvent.PointerProperties[] props = new MotionEvent.PointerProperties[c.length];
        final float dx = e.getX() - e.getRawX(), dy = e.getY() - e.getRawY();
        for (int p = 0; p < c.length; p++) {
            props[p] = new MotionEvent.PointerProperties();
            e.getPointerProperties(p, props[p]);
            c[p].x -= dx;
            c[p].y -= dy;
        }
        MotionEvent r = MotionEvent.obtain(e.getDownTime(), e.getEventTime(), e.getAction(), c.length, props, c,
                e.getMetaState(), e.getButtonState(), e.getXPrecision(), e.getYPrecision(), e.getDeviceId(),
                e.getEdgeFlags(), e.getSource(), e.getFlags());
        InputSamples.setEventTimeNanos(r, e.getEventTimeNanos());
        r.offsetLocation(dx, dy);
        e.recycle();
        return r;
    }

    private static boolean resampled(int toolType) {
        return toolType == MotionEvent.TOOL_TYPE_FINGER || toolType == MotionEvent.TOOL_TYPE_UNKNOWN;
    }

    /** Adds the position at `sampleTime` to the event (resampleTouchState): between its last sample and `next`,
     *  the first one after, or without one past the last by the way the finger was going. */
    private void resample(long sampleTime, MotionEvent e, MotionEvent next) {
        if (!e.isFromSource(InputDevice.SOURCE_CLASS_POINTER) || e.getActionMasked() != MotionEvent.ACTION_MOVE) return;
        Touch t = touchOf(e);
        if (t == null || t.current == null) return;
        final History current = t.current;
        for (int i = 0; i < e.getPointerCount(); i++) if (current.at.get(e.getPointerId(i)) == null) return;
        final History other;
        final float alpha;
        if (next != null) {
            other = new History(next);
            final long delta = other.time - current.time;
            if (delta < RESAMPLE_MIN_DELTA) return;
            alpha = (float) (sampleTime - current.time) / delta;
        } else if (t.before != null) {
            other = t.before;
            final long delta = current.time - other.time;
            if (delta < RESAMPLE_MIN_DELTA || delta > RESAMPLE_MAX_DELTA) return;
            sampleTime = Math.min(sampleTime, current.time + Math.min(delta / 2, RESAMPLE_MAX_PREDICTION));
            alpha = (float) (current.time - sampleTime) / delta;
        } else {
            return;
        }
        if (current.time == sampleTime) return;
        final History shown = t.resampled;
        t.resampled = new History();
        t.resampled.time = sampleTime;
        MotionEvent.PointerCoords[] c = new MotionEvent.PointerCoords[e.getPointerCount()];
        for (int i = 0; i < c.length; i++) {
            final int id = e.getPointerId(i);
            if (shown.at.get(id) != null && t.still(id)) {  // a resting finger rests
                c[i] = new MotionEvent.PointerCoords();
                c[i].copyFrom(shown.at.get(id));
            } else {
                c[i] = coords(e, i);
                MotionEvent.PointerCoords from = current.at.get(id), to = other.at.get(id);
                c[i].x = from.x;
                c[i].y = from.y;
                if (to != null && resampled(e.getToolType(i))) {
                    c[i].x += alpha * (to.x - from.x);
                    c[i].y += alpha * (to.y - from.y);
                    InputSamples.setResampled(c[i], true);
                }
            }
            t.resampled.at.put(id, c[i]);
        }
        InputSamples.addBatchNanos(e, sampleTime, c);
    }
}
