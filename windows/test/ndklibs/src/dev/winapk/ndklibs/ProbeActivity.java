package dev.winapk.ndklibs;

import android.app.Activity;
import android.content.ComponentName;
import android.content.Intent;
import android.content.ServiceConnection;
import android.graphics.Bitmap;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.Parcel;
import android.os.RemoteException;
import android.util.Log;
import java.util.Arrays;

/** The NDK's libbinder_ndk, libjnigraphics and libneuralnetworks beside Java's side of them: a "NDKLIBS ok" or
 *  "NDKLIBS FAIL" line for each check (jni/ndklibs.c has the native half), "NDKLIBS done" at the end. */
public class ProbeActivity extends Activity {
    static { System.loadLibrary("ndklibs"); }

    static final String DESCRIPTOR = "dev.winapk.ndklibs.IProbe";
    static final int SUM = 1, FAIL = 2, DIE = 3;

    static native IBinder nativeBinder();
    static native boolean sameBinder(IBinder b);
    static native int alive();
    static native void callJava(IBinder javaBinder);
    static native void parcels(Parcel written, Parcel empty);
    static native void linkRemote(IBinder far);
    static native void images(Bitmap bitmap);
    static native void networks();

    static void check(String what, boolean ok) { Log.i("NDKLIBS", "NDKLIBS " + (ok ? "ok   " : "FAIL ") + what); }

    /** A Java binder that native code calls: the sum of an array, or an exception. */
    static class Sum extends Binder {
        @Override
        protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
            if (code == INTERFACE_TRANSACTION) {
                reply.writeString(DESCRIPTOR);
                return true;
            }
            if (code != SUM && code != FAIL) return super.onTransact(code, data, reply, flags);
            data.enforceInterface(DESCRIPTOR);
            if (code == FAIL) throw new IllegalStateException("not now");
            int sum = 0;
            for (int i : data.createIntArray()) sum += i;
            reply.writeNoException();
            reply.writeInt(sum);
            return true;
        }

        @Override public String getInterfaceDescriptor() { return DESCRIPTOR; }
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        try {
            fromJava();
            collected();
        } catch (RemoteException e) {
            check("a native binder called from Java: " + e, false);
        }
        callJava(new Sum());

        Parcel written = Parcel.obtain(), empty = Parcel.obtain();
        written.writeInt(7);
        written.writeString("\u05e9\u05dc\u05d5\u05dd \ud83d\ude00");
        written.writeString(null);
        written.writeIntArray(new int[] {1, -2, 3});
        written.writeByteArray(new byte[] {1, 2, 3, 4, 5});
        written.writeCharArray(new char[] {'a', '\u05d0'});
        written.writeBooleanArray(new boolean[] {true, false, true});
        written.writeStringArray(new String[] {"one", null, "three"});
        written.writeDoubleArray(null);
        written.writeException(new SecurityException("no"));
        written.setDataPosition(0);
        parcels(written, empty);
        empty.setDataPosition(0);
        check("Java reads what native code wrote: a long, a string, arrays",
                empty.readLong() == 1L << 40 && "\u05e9\u05dc\u05d5\u05dd".equals(empty.readString())
                        && empty.readString() == null
                        && Arrays.equals(empty.createFloatArray(), new float[] {0.5f, -1f})
                        && Arrays.equals(empty.createByteArray(), new byte[] {9, 8, 7})
                        && Arrays.equals(empty.createStringArray(), new String[] {"x", null}));
        try {
            empty.readException();
            check("Java reads a native status", false);
        } catch (RuntimeException e) {
            check("Java reads a native status: " + e, e instanceof UnsupportedOperationException
                    && "later".equals(e.getMessage()));
        }

        Bitmap bitmap = Bitmap.createBitmap(4, 2, Bitmap.Config.ARGB_8888);
        bitmap.eraseColor(0xffff0000);
        images(bitmap);
        networks();

        bindService(new Intent(this, FarService.class), new ServiceConnection() {
            @Override public void onServiceConnected(ComponentName name, IBinder far) { linkRemote(far); }
            @Override public void onServiceDisconnected(ComponentName name) {}
        }, BIND_AUTO_CREATE);
    }

    private static void fromJava() throws RemoteException {
        IBinder b = nativeBinder();
        check("a native binder: its descriptor, alive, no local interface",
                DESCRIPTOR.equals(b.getInterfaceDescriptor()) && b.isBinderAlive() && b.pingBinder()
                        && b.queryLocalInterface(DESCRIPTOR) == null);
        check("the same object each time, and the same native binder back", nativeBinder() == b && sameBinder(b));
        Parcel data = Parcel.obtain(), reply = Parcel.obtain();
        data.writeInterfaceToken(DESCRIPTOR);
        data.writeIntArray(new int[] {1, 2, 39});
        check("transact", b.transact(SUM, data, reply, 0));
        reply.readException();
        check("its answer", reply.readInt() == 42);
        data = Parcel.obtain();
        data.writeInterfaceToken("another.Interface");
        try {
            b.transact(SUM, data, Parcel.obtain(), 0);
            check("another interface's token is refused", false);
        } catch (IllegalArgumentException e) {
            check("another interface's token is refused", true);  // BAD_TYPE
        }
        data = Parcel.obtain();
        data.writeInterfaceToken(DESCRIPTOR);
        reply = Parcel.obtain();
        b.transact(FAIL, data, reply, 0);
        try {
            reply.readException();
            check("a service's own error", false);
        } catch (RuntimeException e) {
            // ServiceSpecificException, hidden from apps.
            check("a service's own error: " + e, e.getClass().getSimpleName().equals("ServiceSpecificException")
                    && "broken".equals(e.getMessage()));
        }
        data = Parcel.obtain();
        data.writeInterfaceToken(DESCRIPTOR);
        check("an unknown code answers false", !b.transact(77, data, Parcel.obtain(), 0));
    }

    /** After fromJava, whose frame held the binder. */
    private static void collected() {
        final int before = alive();
        for (int i = 0; i < 100 && alive() == before; i++) {
            System.gc();
            try {
                Thread.sleep(20);
            } catch (InterruptedException e) {
                break;
            }
        }
        check("a binder nobody holds is destroyed", before == 1 && alive() == 0);
    }
}
