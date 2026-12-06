// A Bitmap through a Parcel and back (Bitmap.writeToParcel, Bitmap.CREATOR), as a device's: the
// same size, config, density, alpha, premultiplication, mutability, color space and pixels. hwui's host
// build only threw ("Cannot use parcels outside of Android"); the natives are now
// windows/java/aosp_gfx's MissingNatives (Maps' BitmapDescriptorFactory.fromBitmap parcels every
// marker's picture). Needs AOSP's graphics bound: run in winapk-runtime --java-test. Prints ALL PASSED.
//
//   winapk-runtime --java-test "<android-framework.jar>;<this test's classes>" BitmapParcelTest
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.ColorSpace;
import android.os.Parcel;

public class BitmapParcelTest {
    static int failures;

    static void check(boolean ok, String what) {
        if (!ok) {
            failures++;
            System.out.println("FAIL " + what);
        } else {
            System.out.println("ok   " + what);
        }
    }

    static Bitmap roundTrip(Bitmap b) {
        Parcel p = Parcel.obtain();
        try {
            b.writeToParcel(p, 0);
            p.writeInt(0x5eed);  // what follows the bitmap is read where it was written
            p.setDataPosition(0);
            Bitmap r = Bitmap.CREATOR.createFromParcel(p);
            check(p.readInt() == 0x5eed, "the parcel read to the bitmap's end");
            return r;
        } finally {
            p.recycle();
        }
    }

    static void same(Bitmap a, Bitmap b, String what) {
        check(b != null && a.getWidth() == b.getWidth() && a.getHeight() == b.getHeight(), what + ": size");
        check(a.getConfig() == b.getConfig(), what + ": config " + b.getConfig());
        check(a.getDensity() == b.getDensity(), what + ": density " + b.getDensity());
        check(a.hasAlpha() == b.hasAlpha(), what + ": alpha");
        check(a.isPremultiplied() == b.isPremultiplied(), what + ": premultiplied");
        check(a.isMutable() == b.isMutable(), what + ": mutable " + b.isMutable());
        check(java.util.Objects.equals(a.getColorSpace(), b.getColorSpace()), what + ": color space");
        check(a.sameAs(b), what + ": pixels");
    }

    public static void main(String[] args) {
        Bitmap argb = Bitmap.createBitmap(7, 5, Bitmap.Config.ARGB_8888);
        for (int y = 0; y < 5; y++) {
            for (int x = 0; x < 7; x++) argb.setPixel(x, y, Color.argb(40 * y + 10, 30 * x, 200 - 20 * x, 50 * y));
        }
        argb.setDensity(320);
        same(argb, roundTrip(argb), "ARGB_8888, mutable");

        Bitmap opaque = Bitmap.createBitmap(3, 9, Bitmap.Config.RGB_565, false);
        opaque.eraseColor(Color.rgb(200, 100, 50));
        Bitmap immutable = opaque.copy(Bitmap.Config.RGB_565, false);
        same(immutable, roundTrip(immutable), "RGB_565, immutable");

        Bitmap alpha = Bitmap.createBitmap(4, 4, Bitmap.Config.ALPHA_8);
        alpha.eraseColor(Color.argb(77, 0, 0, 0));
        same(alpha, roundTrip(alpha), "ALPHA_8");

        Bitmap p3 = Bitmap.createBitmap(6, 2, Bitmap.Config.ARGB_8888, true,
                ColorSpace.get(ColorSpace.Named.DISPLAY_P3));
        p3.eraseColor(Color.argb(255, 10, 220, 30));
        same(p3, roundTrip(p3), "ARGB_8888 in Display P3");

        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        if (failures != 0) System.exit(1);
    }
}
