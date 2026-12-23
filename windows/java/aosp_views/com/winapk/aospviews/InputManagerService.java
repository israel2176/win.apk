// IInputManager for AOSP's InputManagerGlobal (docs/research/aosp-views.md, step V2): what
// InputManagerService answers an app about the input devices and the pointer. ViewRootImpl asks it
// on every mouse event (updatePointerIcon: the icon of the view under the pointer); with no
// service InputManagerGlobal.getInstance() is null and the mouse's events threw out of the input
// stage. The devices are Win.apk's own (InputDevice: the touchscreen, the keyboard, the mouse and
// the gamepads it knows). The pointer icon is the window's Windows cursor: a system type is Windows' own
// cursor of that meaning (host/pointer_input.h, windows_cursor), a custom one is made from its bitmap
// and hot spot (NativeCocoa.setPointerIconType, setPointerIconBitmap). Pointer capture is not granted (no IWindow.dispatchPointerCaptureChanged).
package com.winapk.aospviews;

import android.graphics.Bitmap;
import android.hardware.input.IInputDevicesChangedListener;
import android.os.IBinder;
import android.view.InputDevice;
import android.view.PointerIcon;

import com.macapk.loader.NativeCocoa;

public final class InputManagerService {
    public int[] getInputDeviceIds() {
        int[] ids = InputDevice.getDeviceIds();
        return ids != null ? ids : new int[0];
    }

    public InputDevice getInputDevice(int id) { return InputDevice.getDevice(id); }

    public void registerInputDevicesChangedListener(IInputDevicesChangedListener listener) {}

    /** InputManagerService.isInTabletMode: SWITCH_STATE_OFF, a phone's (no tablet-mode switch). */
    public int isInTabletMode() { return 0; }

    public void setPointerIconType(int iconType) {
        try {
            NativeCocoa.setPointerIconType(iconType);
        } catch (UnsatisfiedLinkError e) {
            // a plain JVM (a test): no window to show it
        }
    }

    /** InputManagerService hands the icon to the native pointer controller, which reads its bitmap
     *  and hot spot from the fields (android_view_PointerIcon_load); read here the same way. An animated
     *  icon shows its first frame. */
    public void setCustomPointerIcon(PointerIcon icon) {
        try {
            Bitmap b = (Bitmap) field(icon, "mBitmap");
            if (b == null) {
                setPointerIconType(PointerIcon.TYPE_DEFAULT);
                return;
            }
            if (b.getConfig() == Bitmap.Config.HARDWARE) b = b.copy(Bitmap.Config.ARGB_8888, false);
            int w = b.getWidth(), h = b.getHeight();
            int[] argb = new int[w * h];
            b.getPixels(argb, 0, w, 0, 0, w, h);
            NativeCocoa.setPointerIconBitmap(argb, w, h, Math.round((Float) field(icon, "mHotSpotX")),
                    Math.round((Float) field(icon, "mHotSpotY")));
        } catch (ReflectiveOperationException e) {
            throw new IllegalStateException("PointerIcon's fields", e);
        } catch (UnsatisfiedLinkError e) {
            // a plain JVM (a test): no window to show it
        }
    }

    private static Object field(PointerIcon icon, String name) throws ReflectiveOperationException {
        java.lang.reflect.Field f = PointerIcon.class.getDeclaredField(name);
        f.setAccessible(true);
        return f.get(icon);
    }

    public void requestPointerCapture(IBinder inputChannelToken, boolean enabled) {}
}
