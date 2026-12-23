// RuntimeLoadLibraryTest -- libcore's Runtime.loadLibrary0(ClassLoader, String), which code written
// for Android calls by reflection (Firebase Sessions), is there and loads for the loader it is
// given (windows/java/java_base_patch/java/lang/Runtime.java). Run with the java.base patch and
// --add-opens java.base/java.lang=ALL-UNNAMED. Prints ALL PASSED when every check holds.
import java.io.File;
import java.io.InputStream;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;

public class RuntimeLoadLibraryTest {
    static int failures = 0;

    static void check(String what, boolean ok, String detail) {
        System.out.println("  [" + (ok ? "PASS" : "FAIL") + "] " + what + (ok ? "" : ": " + detail));
        if (!ok) failures++;
    }

    /** A loader of its own, as an app's is: it defines Caller and finds "winapktest" as a DLL
     *  every Windows has. */
    static final class Loader extends ClassLoader {
        volatile String asked;

        Loader() { super(RuntimeLoadLibraryTest.class.getClassLoader()); }

        @Override protected Class<?> loadClass(String name, boolean resolve) throws ClassNotFoundException {
            if (!name.equals(Caller.class.getName())) return super.loadClass(name, resolve);
            synchronized (getClassLoadingLock(name)) {
                Class<?> c = findLoadedClass(name);
                if (c != null) return c;
                try (InputStream in = getParent().getResourceAsStream(name.replace('.', '/') + ".class")) {
                    byte[] b = in.readAllBytes();
                    return defineClass(name, b, 0, b.length);
                } catch (java.io.IOException e) {
                    throw new ClassNotFoundException(name, e);
                }
            }
        }

        @Override protected String findLibrary(String libname) {
            asked = libname;
            return "winapktest".equals(libname)
                ? new File(System.getenv("SystemRoot"), "System32\\version.dll").getAbsolutePath() : null;
        }
    }

    /** Defined by Loader: the app's code asking for a library for its own loader. */
    public static final class Caller implements java.util.function.Function<String, Throwable> {
        @Override public Throwable apply(String libname) {
            try {
                loadLibrary0().invoke(Runtime.getRuntime(), getClass().getClassLoader(), libname);
                return null;
            } catch (InvocationTargetException e) {
                return e.getCause();
            } catch (ReflectiveOperationException e) {
                return e;
            }
        }
    }

    public static Method loadLibrary0() throws NoSuchMethodException {
        Method m = Runtime.class.getDeclaredMethod("loadLibrary0", ClassLoader.class, String.class);
        m.setAccessible(true);
        return m;
    }

    @SuppressWarnings("unchecked")
    public static void main(String[] args) throws Exception {
        Method m = null;
        try {
            m = loadLibrary0();
        } catch (NoSuchMethodException e) {
            check("Runtime declares loadLibrary0(ClassLoader, String)", false, e.toString());
        }
        if (m != null) {
            check("Runtime declares loadLibrary0(ClassLoader, String)", true, "");

            Loader loader = new Loader();
            java.util.function.Function<String, Throwable> caller = (java.util.function.Function<String, Throwable>)
                loader.loadClass(Caller.class.getName()).getDeclaredConstructor().newInstance();
            Throwable t = caller.apply("winapktest");
            check("a library the loader finds loads for it", t == null, String.valueOf(t));
            check("the loader's findLibrary was asked", "winapktest".equals(loader.asked), loader.asked);

            t = caller.apply("winapk-no-such-library");
            check("a library the loader cannot find is an UnsatisfiedLinkError",
                t instanceof UnsatisfiedLinkError, String.valueOf(t));

            // A loader none of whose classes asks: libcore's answer for a loader that cannot find it.
            try {
                m.invoke(Runtime.getRuntime(), new Loader(), "winapktest");
                check("a loader with no class on the stack is refused", false, "loaded");
            } catch (InvocationTargetException e) {
                check("a loader with no class on the stack is refused",
                    e.getCause() instanceof UnsatisfiedLinkError
                        && String.valueOf(e.getCause().getMessage()).contains("couldn't find \"libwinapktest.so\""),
                    String.valueOf(e.getCause()));
            }
        }
        if (failures == 0) {
            System.out.println("ALL PASSED");
        } else {
            System.out.println(failures + " failure(s)");
            System.exit(1);
        }
    }
}
