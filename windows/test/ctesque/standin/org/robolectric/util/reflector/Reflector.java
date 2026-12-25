package org.robolectric.util.reflector;

import java.lang.annotation.Annotation;
import java.lang.reflect.Field;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

/** Robolectric's reflector (an interface over a class's private members) on a plain Proxy. */
public class Reflector {
    public static <T> T reflector(Class<T> type) {
        return reflector(type, null);
    }

    public static <T> T reflector(Class<T> type, Object target) {
        return type.cast(Proxy.newProxyInstance(type.getClassLoader(), new Class<?>[] {type}, (proxy, method, args) -> {
            ForType forType = type.getAnnotation(ForType.class);
            Class<?> real = forType.className().isEmpty() ? forType.value() : Class.forName(forType.className());
            Accessor accessor = method.getAnnotation(Accessor.class);
            if (accessor != null) {
                Field field = real.getDeclaredField(accessor.value());
                field.setAccessible(true);
                if (args == null) return field.get(target);
                field.set(target, args[0]);
                return null;
            }
            Class<?>[] types = method.getParameterTypes();
            for (int i = 0; i < types.length; i++) {
                for (Annotation a : method.getParameterAnnotations()[i]) {
                    if (a instanceof WithType) types[i] = Class.forName(((WithType) a).value());
                }
            }
            Method realMethod = real.getDeclaredMethod(method.getName(), types);
            realMethod.setAccessible(true);
            try {
                return realMethod.invoke(target, args);
            } catch (InvocationTargetException e) {
                throw e.getCause();
            }
        }));
    }
}
