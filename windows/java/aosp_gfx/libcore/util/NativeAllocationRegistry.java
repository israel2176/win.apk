package libcore.util;
import java.lang.ref.Cleaner;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.function.LongConsumer;
// libcore's registry runs the native free function through sun.misc.Cleaner, which HotSpot does not
// have; java.lang.ref.Cleaner does the same job. applyFreeFunction is bound by the native runtime.
// A free function of 0 is never called. A free function registered here as Java code
// (registerJavaFreeFunction) runs in place of a C one: AOSP's resources (-Dwinapk.aosp.res=1) keep
// their themes in a Java registry, and a Theme's entry is dropped there once the Theme is
// unreachable, as ART frees the native theme (windows/java/aosp_res, NativeAssetManager).
// The size a registry is made with (a Bitmap's pixels) is counted with VMRuntime for each
// allocation and given back when its free function has run, as libcore's does, so that native
// memory held by unreachable objects brings a collection. libcore counts a malloced registry's
// through mallinfo instead of its size; there is no one malloc heap to ask here, so the size
// stands for both kinds.
public class NativeAllocationRegistry {
  private static final Cleaner CLEANER = Cleaner.create();
  private static final Map<Long, LongConsumer> JAVA_FREE = new ConcurrentHashMap<>();
  private final long freeFunction;
  private final long size;
  public static NativeAllocationRegistry createNonmalloced(ClassLoader l, long f, long s) { return new NativeAllocationRegistry(l, f, s); }
  public static NativeAllocationRegistry createMalloced(ClassLoader l, long f, long s) { return new NativeAllocationRegistry(l, f, s); }
  public static NativeAllocationRegistry createMalloced(ClassLoader l, long f) { return new NativeAllocationRegistry(l, f, 0); }
  public NativeAllocationRegistry(ClassLoader l, long f, long s) { freeFunction = f; size = s; }
  /** A free function that is Java code, under a token a "native" free-function getter answers. */
  public static void registerJavaFreeFunction(long token, LongConsumer free) { JAVA_FREE.put(token, free); }
  public Runnable registerNativeAllocation(Object referent, long ptr) {
    final long fn = freeFunction;
    if (fn == 0) return () -> {};
    final LongConsumer javaFree = JAVA_FREE.get(fn);
    final long bytes = size;
    Cleaner.Cleanable c = CLEANER.register(referent, () -> {
      try {
        if (javaFree != null) javaFree.accept(ptr); else applyFreeFunction(fn, ptr);
      } finally {
        if (bytes > 0) dalvik.system.VMRuntime.getRuntime().registerNativeFree(bytes);
      }
    });
    if (bytes > 0) dalvik.system.VMRuntime.getRuntime().registerNativeAllocation(bytes);
    return c::clean;
  }
  public static native void applyFreeFunction(long f, long p);
}
