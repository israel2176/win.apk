package com.macapk.loader;

import android.view.MotionEvent;

/**
 * What Android's native input code does to a MotionEvent beyond its Java API: a sample's time to the ns and
 * whether the resampler made it. For com.winapk.aospviews, which is compiled against AOSP's MotionEvent.
 */
public final class InputSamples {
    private InputSamples() {}

    /** The current sample's time (obtain takes ms). */
    public static void setEventTimeNanos(MotionEvent e, long ns) { e.macapkSetEventTimeNanos(ns); }

    /** addBatch, with the sample's time to the ns. */
    public static void addBatchNanos(MotionEvent e, long ns, MotionEvent.PointerCoords[] coords) {
        e.macapkAddBatchNanos(ns, coords, e.getMetaState());
    }

    public static boolean resampled(MotionEvent.PointerCoords c) { return c.macapkResampled; }

    public static void setResampled(MotionEvent.PointerCoords c, boolean resampled) { c.macapkResampled = resampled; }
}
