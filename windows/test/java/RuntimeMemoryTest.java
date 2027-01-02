// RuntimeMemoryTest -- Runtime.maxMemory() answers ART's heap growth limit once one is set, and
// totalMemory() and freeMemory() stay inside it (windows/java/java_base_patch/java/lang/Runtime.java).
// Run with the java.base patch, --add-opens java.base/java.lang=ALL-UNNAMED and a heap that starts
// above 64 MB (-Xms128m -Xmx1g, as winapk-runtime's). Prints ALL PASSED when every check holds.
import java.lang.reflect.Method;

public class RuntimeMemoryTest {
    static int failures = 0;

    static void check(String what, boolean ok, String detail) {
        System.out.println("  [" + (ok ? "PASS" : "FAIL") + "] " + what + (ok ? "" : ": " + detail));
        if (!ok) failures++;
    }

    static final long MB = 1024 * 1024;

    public static void main(String[] args) throws Exception {
        Runtime rt = Runtime.getRuntime();
        java.lang.management.MemoryUsage heap =
            java.lang.management.ManagementFactory.getMemoryMXBean().getHeapMemoryUsage();

        // No limit: HotSpot's own answers, as the JDK's Runtime gives them.
        long max = rt.maxMemory(), total = rt.totalMemory(), free = rt.freeMemory();
        check("with no limit maxMemory is HotSpot's", max == heap.getMax(), max + " != " + heap.getMax());
        check("with no limit free <= total <= max", free >= 0 && free <= total && total <= max,
            free + " " + total + " " + max);
        check("the heap starts above 64 MB (-Xms128m)", total > 64 * MB, String.valueOf(total));

        Method set = Runtime.class.getDeclaredMethod("setGrowthLimit", long.class);
        set.setAccessible(true);

        // A limit above the heap as it is: only maxMemory changes.
        long above = total + 64 * MB;
        set.invoke(null, above);
        check("maxMemory is the growth limit", rt.maxMemory() == above, String.valueOf(rt.maxMemory()));
        check("a heap below the limit is reported as it is", rt.totalMemory() == total,
            rt.totalMemory() + " != " + total);

        // A limit below the heap as it is: the heap is the limit, and what is in use is unchanged.
        byte[] held = new byte[(int) (8 * MB)];
        long used = heap().getUsed();
        long limit = 64 * MB;
        set.invoke(null, limit);
        max = rt.maxMemory(); total = rt.totalMemory(); free = rt.freeMemory();
        check("maxMemory is the smaller limit", max == limit, String.valueOf(max));
        check("totalMemory is no more than the limit", total == limit, String.valueOf(total));
        check("free <= total <= max under the limit", free >= 0 && free <= total, free + " " + total);
        long reported = total - free;
        check("total - free is what is in use", Math.abs(reported - used) < 4 * MB && reported >= held.length,
            reported + " != " + used);

        // More in use than the limit: nothing is free, and nothing is negative.
        set.invoke(null, 4 * MB);
        check("a heap in use past the limit has no free memory",
            rt.freeMemory() == 0 && rt.totalMemory() == 4 * MB && rt.maxMemory() == 4 * MB,
            rt.freeMemory() + " " + rt.totalMemory());

        // No limit again: HotSpot's.
        set.invoke(null, 0L);
        check("a limit of 0 is HotSpot's maxMemory again", rt.maxMemory() == heap.getMax(),
            String.valueOf(rt.maxMemory()));
        if (held.length == 0) throw new AssertionError();

        if (failures == 0) {
            System.out.println("ALL PASSED");
        } else {
            System.out.println(failures + " failure(s)");
            System.exit(1);
        }
    }

    static java.lang.management.MemoryUsage heap() {
        return java.lang.management.ManagementFactory.getMemoryMXBean().getHeapMemoryUsage();
    }
}
