// NativeAllocationGcTest -- native memory that unreachable Java objects hold brings a collection,
// as on ART: libcore's NativeAllocationRegistry counts each allocation's size with VMRuntime, and
// VMRuntime asks for a collection once what was registered since the last one passes its watermark
// (windows/java/aosp_gfx/libcore/util/NativeAllocationRegistry.java,
// runtime/java/dalvik/system/VMRuntime.java). Run on the staged aosp-graphics.jar and
// android-framework.jar with -Xms128m -Xmx1g: the objects here are a few bytes each, so the Java
// heap alone never fills. Prints ALL PASSED when every check holds.
import java.util.concurrent.atomic.AtomicInteger;
import libcore.util.NativeAllocationRegistry;

public class NativeAllocationGcTest {
    static int failures = 0;

    static void check(String what, boolean ok, String detail) {
        System.out.println("  [" + (ok ? "PASS" : "FAIL") + "] " + what + (ok ? "" : ": " + detail));
        if (!ok) failures++;
    }

    static long collections() {
        long n = 0;
        for (java.lang.management.GarbageCollectorMXBean gc
                : java.lang.management.ManagementFactory.getGarbageCollectorMXBeans()) {
            n += Math.max(0, gc.getCollectionCount());
        }
        return n;
    }

    static boolean await(java.util.function.BooleanSupplier done) throws InterruptedException {
        for (int i = 0; i < 200 && !done.getAsBoolean(); i++) Thread.sleep(50);
        return done.getAsBoolean();
    }

    public static void main(String[] args) throws Exception {
        final long MB = 1024 * 1024;
        final long token = 0x7fff0001L;          // a free function that is Java code
        final AtomicInteger freed = new AtomicInteger();
        NativeAllocationRegistry.registerJavaFreeFunction(token, ptr -> freed.incrementAndGet());

        // A registry of small allocations: far below the watermark, no collection is asked for.
        NativeAllocationRegistry small = NativeAllocationRegistry.createMalloced(null, token, 64);
        long before = collections();
        for (int i = 0; i < 1000; i++) small.registerNativeAllocation(new Object(), i + 1);
        Thread.sleep(300);
        check("small allocations ask for no collection", collections() == before && freed.get() == 0,
            (collections() - before) + " collections, " + freed.get() + " freed");

        // Dropped 8 MB allocations, as bitmaps are: the watermark is 3/8 of the heap (128 MB at
        // the start), so well before 64 of them a collection frees the ones before it.
        NativeAllocationRegistry large = NativeAllocationRegistry.createMalloced(null, token, 8 * MB);
        freed.set(0);
        before = collections();
        for (int i = 0; i < 64; i++) large.registerNativeAllocation(new Object(), i + 1);
        check("dropped native allocations are freed with no collection of the Java heap's own",
            await(() -> freed.get() > 0), "none freed");
        check("a collection was asked for", collections() > before, "none");
        long asked = collections() - before;
        check("one request at a time, not one per allocation", asked < 16, asked + " collections");

        // The same for as long as it goes on: each collection counts from what the one before
        // left, so what is held unfreed stays near one watermark (6 of these at a 128 MB heap)
        // however many came before.
        final int freedBefore = freed.get();
        int peak = 0;
        for (int i = 0; i < 600; i++) {
            large.registerNativeAllocation(new Object(), i + 1);
            peak = Math.max(peak, i + 1 - (freed.get() - freedBefore));
            Thread.sleep(2);
        }
        check("what dropped allocations hold does not grow from one collection to the next", peak < 40,
            peak + " allocations of 8 MB unfreed at once");

        // An allocation freed by hand is counted back once, and its free function runs once.
        freed.set(0);
        Object held = new Object();
        Runnable free = large.registerNativeAllocation(held, 1);
        free.run();
        free.run();
        check("an explicit free runs the free function once", freed.get() == 1, String.valueOf(freed.get()));
        if (held.hashCode() == 0) System.out.println();

        if (failures == 0) {
            System.out.println("ALL PASSED");
        } else {
            System.out.println(failures + " failure(s)");
            System.exit(1);
        }
    }
}
