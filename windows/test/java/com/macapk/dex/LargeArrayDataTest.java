// LargeArrayDataTest -- a fill-array-data payload that stored element by element would be over the JVM's
// 65535 bytes of code (JVMS 4.9.1) converts, and fills the array with the same values: Yango 5.105.0
// keeps 28,450 bytes in a method of four instructions, which was replaced by one that throws (#440).
//
//   javac -cp macapk-loader.jar -d out LargeArrayDataTest.java
//   java  -cp "macapk-loader.jar;android-framework.jar;out" com.macapk.dex.LargeArrayDataTest
package com.macapk.dex;

import java.io.ByteArrayInputStream;
import java.lang.reflect.Array;
import java.util.Base64;
import java.util.zip.GZIPInputStream;

public final class LargeArrayDataTest {
    // smali of a class with one method per element type, `return new T[] {...}`: element i has every
    // byte equal to i's low byte (booleans: i & 1). 28,450 bytes, 300 booleans, 10,000 of the others.
    static final String BIG_ARRAYS_DEX_GZ = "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z23Hbb9tt22vbadtn22XbY9th21/bXdtb21nbV9tV21PbUdtP203bS9tJ20fbRdtD20Hbf9s92zvbOds32zXbM9sx2y/bLdsr2ynbJ9sl2yPbIdsf2x3bG9sZ2xfbFdsT2xHbD9sN2wvbCdsH2wXbA9sB+z5b899e97bc96e7/Zct+e5Pcft+W3PbXte23Pans/2XLbnsT2H7flrz1173tpz1p6v9ly156k9R+35ac9Ne17ac9Kej/ZctOehPQft+WfPPXve2XPOnm/2XLPnmT3H7Pllzy17XuE//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uM//uP///Xf43whU3nHCXGCQh0npePnpHF83ceCzV94+3x6lLOGs4azhrMG//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef//Ef/7/473G+UH6G44Q4QaGOk9Lxd9I4vu5jweYvvAM+PWrxCC/hLXyEr/AT/iJABIooIqqIJqKLGCKmCBLBIpaILUJEHBFXxBPxxTcigUgoEonEIolIKpKJ5CKFSClSidQijQgVacW3Ip1ILzKIjCKTyCyyiKwim8gucoicIpfILfKI70RekU/kFwXE96Kg+EEUEoVFEVFUFBPFRQlRUpQSpUUZUVaUE+VFBVFRVBKVRRVRVVQT1UUNUVPUErVFHVFX1BP1RQPRUISJRqKxaCKaimaiuWghWopWorUIF21EWxEh2on2ooOIFB1FJ9FZdBFdRTfRXfQQPUUv0Vv0EX3Fj6Kf6C8GiIFikBgshoihYpgYLkaIkWKUGC3GiLFinBgvJoiJYpKYLKaIqWKamC5miJlilpgt5oi5Yp6YLxaIhWKRWCyWiKVimfhJLBcrxEqxSqwWP4tfxBqxVqwT68UGsVFsEpvFFrFVbBPbxQ6xU+wSu8UesVfsE/vFAXFQHBKHxRFxVBwTx8UJcVKcEr+K38Rp8bs4I86Kc+K8uCAuikvisrgiropr4rq4IW6KW+K2uCPuinviD/GnuC/+Eg/EQ/FIPBZPxFPxTDwXL8RL8Uq8Fm/EW/FOvBcfxEfxt6D/9J/+03/6T//pP/2n//Sf/tN/+k//6T/9p//0n/7Tf/pP/+k//af/9J/+03/6T//pP/2n//Sf/tN/+k//6T/9p//0n/7Tf/pP/+k//af/9J/+03/6T//pP/2n//Sf/tN/+k//6T/9p//0n/7Tf/pP/+k//af/9J/+03/6T//pP/2n//Sf/tN/+k//6T/9p//0n/7Tf/pP/+k//af/9J/+03/6T//pP/2n//Sf/tN/+k//6T/9p//0n/7Tf/pP/+k//af/9J/+03/6T//pP/2n//Sf/tN/+k//6T/9p//0n/7Tf/pP/+k//af/9J/+03/6T//pP/2n//Sf/tN/+k//6T/9p//0n/7Tf/pP/+k//af/9J/+03/6T//pP/2n//Sf/tN/+k//6T/9p//0n/7Tf/pP/+k//af/9J/+03/6T//pP/2n//Sf/tN/+k//6T/9p//0n/7Tf/pP/+k//af/9J/+03/6T//pP/2n//Sf/tN/+k//6T/9p//0n/7Tf/pP/+k//af/9J/+03/6T//pP/2n//Sf/tN/+k//6T/9p//0n/7Tf/pP/+k//af/9J/+03/6T//pP/2n//Sf/tN/+k//6T/9p//0n/7Tf/pP/+k//af/9J/+03/6T//pP/2n//Sf/tN/+k///03/Pc4XkoQ6TogT5P6e0glw0ji+7mPB5i+8vT49al6leWXm1ZhXYJ7VPJP57OYzmrsIc+dg7hbMHYK5KzB3Aqb+pvim8qbspuam4KbaptSmzqbIpsKmvKa2prCmqqakpp6mmKaSpoymhqaApnqmdKZupmimYqZcplamUKZKpkSmPqY4pjKmLKYmpiCmGqYUpg6mCKYC5uQ3p7054c2pbk5yc3qbE9uc0uZkNqexOYHNqWtOWnO6mhPVnKLm5DSnpTkhzaloTkJz+pkTz5xy5mQzp5k5wcypZU4qczqZE8mcQubkMaeNOWHMqWJOEnN6mBPDnBLmZDCngTkBjPXGdGO3MdpYbMw1thpDjZXGRGOfMc5YZswyNhmDjDXGFGOHMcJYYL7zzXe7+Q4339XmO9l895rvWPbP/tk/+2f/7J/9s3/2z/7ZP/tn/+yf/bN/9s/+2T/7Z//sn/2zf/bP/tk/+2f/7J/9s3/2z/7ZP/tn/+yf/bN/9s/+2T/7Z//sn/2zf/bP/tk/+2f/7J/9s3/2z/7ZP/tn/+yf/bN/9s/+2T/7Z//sn/2zf/bP/tn//87+HSfAcQKX+3gCB/h7Ak/f9ngC5/Tz9gQefeb+cePyKJ7ABbejeQJPngl2nKj259599Ta2e7VzLy/3iuJeW82PnnM+fVbnlnv56v2i7gf76f8Z4P7mlezz/7vAfd876PPjad1P4kn2+eMzmE+Y7PPjMzb5OI4+5qD7/n8Aas7PSFC6BAA=";

    static int failures;

    static void check(String name, boolean ok) {
        System.out.println((ok ? "PASS " : "FAIL ") + name);
        if (!ok) failures++;
    }

    public static void main(String[] args) throws Exception {
        byte[] dex = new GZIPInputStream(new ByteArrayInputStream(Base64.getDecoder().decode(BIG_ARRAYS_DEX_GZ)))
                .readAllBytes();
        byte[] cls = DexConverter.convertClass(dex, "BigArrays");
        Class<?> c = new ClassLoader(LargeArrayDataTest.class.getClassLoader()) {
            Class<?> define() { return defineClass("BigArrays", cls, 0, cls.length); }
        }.define();
        String[] methods = {"bytes", "booleans", "shorts", "chars", "ints", "floats", "longs", "doubles"};
        int[] counts = {28450, 300, 10000, 10000, 10000, 10000, 10000, 10000};
        for (int m = 0; m < methods.length; m++) {
            String wrong = null;
            try {
                Object a = c.getMethod(methods[m]).invoke(null);
                if (Array.getLength(a) != counts[m]) wrong = "length " + Array.getLength(a);
                for (int i = 0; wrong == null && i < counts[m]; i++) {
                    if (!right(a, i)) wrong = "element " + i + " is " + Array.get(a, i);
                }
            } catch (java.lang.reflect.InvocationTargetException e) {
                wrong = String.valueOf(e.getCause());
            }
            check(methods[m] + (wrong == null ? "" : ": " + wrong), wrong == null);
        }
        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        if (failures != 0) System.exit(1);
    }

    static boolean right(Object a, int i) {
        long all = (i & 0xffL) * 0x0101010101010101L;
        if (a instanceof byte[] b) return b[i] == (byte) all;
        if (a instanceof boolean[] z) return z[i] == ((i & 1) != 0);
        if (a instanceof short[] s) return s[i] == (short) all;
        if (a instanceof char[] c) return c[i] == (char) all;
        if (a instanceof int[] n) return n[i] == (int) all;
        if (a instanceof float[] f) return Float.floatToRawIntBits(f[i]) == (int) all;
        if (a instanceof long[] l) return l[i] == all;
        if (a instanceof double[] d) return Double.doubleToRawLongBits(d[i]) == all;
        return false;
    }
}
