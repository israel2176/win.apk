package com.winapk.aospgfx;

import android.graphics.BaseCanvas;
import android.graphics.Bitmap;
import android.graphics.BlendMode;
import android.graphics.Color;
import android.graphics.ColorSpace;
import android.graphics.Gainmap;
import android.graphics.Paint;
import android.os.Parcel;

import java.lang.reflect.Method;
import java.nio.ByteBuffer;

/**
 * Natives of AOSP 14's classes that Robolectric's native runtime does not have, in Java: build_aosp_gfx.sh
 * points the AOSP class's calls to each here (scripts/AospCallRedirect.java), same name and descriptor.
 * Without them the call threw UnsatisfiedLinkError.
 */
public final class MissingNatives {
    private MissingNatives() {}

    /**
     * Typeface's static initializer registers the locale list of every family of the device's
     * fonts.xml that has one: hwui's Typeface_registerLocaleList only puts the list in minikin's cache
     * ahead of its first use (minikin::registerLocaleList), which the native runtime then does on that
     * use. Without this, Typeface could not initialize once /system/etc/fonts.xml
     * is the runtime's (AospGfx.materializeSystemFonts).
     */
    public static void nativeRegisterLocaleList(String locales) {}

    /**
     * Bitmap's HDR gain map (API 34): the library predates it, so Bitmap.hasGainmap threw, and with it
     * Bitmap.createBitmap(source, x, y, width, height, matrix, filter) and createScaledBitmap, which ask
     * the source for one. No bitmap here has one (none of the decoders makes one).
     */
    public static boolean nativeHasGainmap(long bitmap) { return false; }

    /** Bitmap.getGainmap: none, as {@link #nativeHasGainmap} says. */
    public static Gainmap nativeExtractGainmap(long bitmap) { return null; }

    /**
     * Bitmap.setGainmap: BitmapFactory clears the gain map of every Options.inBitmap before decoding into
     * it (Options.nativeInBitmap), so decoding into a reused bitmap (Glide's pool) threw. There is none
     * to clear, nor any to set (a Gainmap needs the library's natives too).
     */
    public static void nativeSetGainmap(long bitmap, long gainmap) {}

    private static Method drawRoundRect;
    private static final ThreadLocal<Paint> PAINT = ThreadLocal.withInitial(() -> {
        Paint p = new Paint();
        p.setColor(Color.BLACK);
        p.setBlendMode(BlendMode.DST_OUT);
        return p;
    });

    /**
     * Canvas.punchHole: SurfaceView draws one where its surface shows (SDL's, a video's), and AOSP's
     * BaseCanvas and BaseRecordingCanvas call nPunchHole, which threw and cost the view its draw. This
     * draws what hwui's SkiaCanvas::punchHole does (libs/hwui/SkiaCanvas.cpp): the round rect in black
     * at the alpha, DST_OUT, so what was drawn there is cleared by that much, with the native
     * drawRoundRect both canvases share.
     */
    public static void nPunchHole(long canvas, float left, float top, float right, float bottom, float rx, float ry,
            float alpha) {
        if (!(alpha > 0f) || right <= left || bottom <= top) return;
        try {
            if (drawRoundRect == null) {
                Method m = BaseCanvas.class.getDeclaredMethod("nDrawRoundRect", long.class, float.class,
                        float.class, float.class, float.class, float.class, float.class, long.class);
                m.setAccessible(true);
                drawRoundRect = m;
            }
            Paint p = PAINT.get();
            p.setAlpha(Math.round(Math.min(alpha, 1f) * 255f));
            drawRoundRect.invoke(null, canvas, left, top, right, bottom, rx, ry, p.getNativeInstance());
        } catch (ReflectiveOperationException e) {
            throw new IllegalStateException("Canvas.punchHole", e);
        }
    }

    // Bitmap.Config's native values (SkColorType's as hwui's GraphicsJNI numbers them).
    private static final int CONFIG_ARGB_8888 = 5;
    private static final int CONFIG_HARDWARE = 7;
    private static Method copy, config, isImmutable, setImmutable, isPremultiplied, hasAlpha;

    private static Method bitmapNative(String name, Class<?>... types) throws ReflectiveOperationException {
        Method m = Bitmap.class.getDeclaredMethod(name, types);
        m.setAccessible(true);
        return m;
    }

    private static synchronized void bitmapNatives() throws ReflectiveOperationException {
        if (copy != null) return;
        config = bitmapNative("nativeConfig", long.class);
        isImmutable = bitmapNative("nativeIsImmutable", long.class);
        setImmutable = bitmapNative("nativeSetImmutable", long.class);
        isPremultiplied = bitmapNative("nativeIsPremultiplied", long.class);
        hasAlpha = bitmapNative("nativeHasAlpha", long.class);
        copy = bitmapNative("nativeCopy", long.class, int.class, boolean.class);
    }

    /**
     * Bitmap.writeToParcel: the library is hwui's host build, whose Bitmap_writeToParcel only throws
     * ("Cannot use parcels outside of Android"), so no bitmap could cross a Parcel: a Maps marker's
     * BitmapDescriptorFactory.fromBitmap, a notification's large icon, an Intent's extras. What the device's
     * writes, in this runtime's own layout, read back by {@link #nativeCreateFromParcel}: whether it is
     * immutable, its config, size, density, premultiplied and alpha flags, its named color space and its
     * pixels. A HARDWARE bitmap goes as ARGB_8888 (the device's sends its buffer; none crosses a process
     * here).
     */
    public static boolean nativeWriteToParcel(long bitmap, int density, Parcel p) {
        Bitmap b;
        try {
            bitmapNatives();
            int c = (int) config.invoke(null, bitmap);
            b = (Bitmap) copy.invoke(null, bitmap, c == CONFIG_HARDWARE ? CONFIG_ARGB_8888 : c, false);
            if (b == null) return false;
            p.writeBoolean((boolean) isImmutable.invoke(null, bitmap));
            p.writeString(b.getConfig().name());
            p.writeInt(b.getWidth());
            p.writeInt(b.getHeight());
            p.writeInt(density);
            p.writeBoolean((boolean) isPremultiplied.invoke(null, bitmap));
            p.writeBoolean((boolean) hasAlpha.invoke(null, bitmap));
        } catch (ReflectiveOperationException e) {
            throw new IllegalStateException("Bitmap.writeToParcel", e);
        }
        try {
            ColorSpace cs = b.getColorSpace();
            int id = cs == null ? -1 : cs.getId();
            ColorSpace.Named[] named = ColorSpace.Named.values();
            p.writeInt(id >= 0 && id < named.length && ColorSpace.get(named[id]) == cs ? id : -1);
            ByteBuffer pixels = ByteBuffer.allocate(b.getByteCount());
            b.copyPixelsToBuffer(pixels);
            p.writeByteArray(pixels.array());
        } finally {
            b.recycle();
        }
        return true;
    }

    /** Bitmap.CREATOR: the bitmap {@link #nativeWriteToParcel} wrote. */
    public static Bitmap nativeCreateFromParcel(Parcel p) {
        boolean immutable = p.readBoolean();
        Bitmap.Config c = Bitmap.Config.valueOf(p.readString());
        int width = p.readInt(), height = p.readInt(), density = p.readInt();
        boolean premultiplied = p.readBoolean(), alpha = p.readBoolean();
        int id = p.readInt();
        byte[] pixels = p.createByteArray();
        Bitmap b = c == Bitmap.Config.ALPHA_8 ? Bitmap.createBitmap(width, height, c)
                : Bitmap.createBitmap(width, height, c, alpha,
                        ColorSpace.get(id >= 0 ? ColorSpace.Named.values()[id] : ColorSpace.Named.SRGB));
        b.setHasAlpha(alpha);
        if (alpha) b.setPremultiplied(premultiplied);
        b.copyPixelsFromBuffer(ByteBuffer.wrap(pixels));
        b.setDensity(density);
        if (immutable) {
            try {
                bitmapNatives();
                setImmutable.invoke(null, b.getNativeInstance());
            } catch (ReflectiveOperationException e) {
                throw new IllegalStateException("Bitmap.CREATOR", e);
            }
        }
        return b;
    }
}
