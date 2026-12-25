package org.robolectric.util;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;

/** The few of Robolectric's reflection helpers the tests call. */
public class ReflectionHelpers {
    public static class ClassParameter<V> {
        final Class<? extends V> type;
        final V value;

        private ClassParameter(Class<? extends V> type, V value) {
            this.type = type;
            this.value = value;
        }

        public static <V> ClassParameter<V> from(Class<? extends V> type, V value) {
            return new ClassParameter<>(type, value);
        }
    }

    private static Class<?>[] types(ClassParameter<?>... parameters) {
        Class<?>[] types = new Class<?>[parameters.length];
        for (int i = 0; i < types.length; i++) types[i] = parameters[i].type;
        return types;
    }

    private static Object[] values(ClassParameter<?>... parameters) {
        Object[] values = new Object[parameters.length];
        for (int i = 0; i < values.length; i++) values[i] = parameters[i].value;
        return values;
    }

    @SuppressWarnings("unchecked")
    public static <R> R getField(Object object, String name) {
        for (Class<?> c = object.getClass(); c != null; c = c.getSuperclass()) {
            try {
                Field field = c.getDeclaredField(name);
                field.setAccessible(true);
                return (R) field.get(object);
            } catch (NoSuchFieldException e) {
                // its superclass's, then
            } catch (IllegalAccessException e) {
                throw new RuntimeException(e);
            }
        }
        throw new RuntimeException(new NoSuchFieldException(name));
    }

    public static <T> T callConstructor(Class<? extends T> type, ClassParameter<?>... parameters) {
        try {
            Constructor<? extends T> constructor = type.getDeclaredConstructor(types(parameters));
            constructor.setAccessible(true);
            return constructor.newInstance(values(parameters));
        } catch (ReflectiveOperationException e) {
            throw new RuntimeException(e);
        }
    }

    @SuppressWarnings("unchecked")
    public static <R> R callInstanceMethod(Object object, String name, ClassParameter<?>... parameters) {
        for (Class<?> c = object.getClass(); c != null; c = c.getSuperclass()) {
            try {
                Method method = c.getDeclaredMethod(name, types(parameters));
                method.setAccessible(true);
                return (R) method.invoke(object, values(parameters));
            } catch (NoSuchMethodException e) {
                // its superclass's, then
            } catch (ReflectiveOperationException e) {
                throw new RuntimeException(e);
            }
        }
        throw new RuntimeException(new NoSuchMethodException(name));
    }
}
