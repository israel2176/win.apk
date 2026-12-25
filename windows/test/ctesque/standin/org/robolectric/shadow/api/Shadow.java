package org.robolectric.shadow.api;

import org.junit.AssumptionViolatedException;

/** There are no shadows here: a test that asks for one is skipped at that point. */
public class Shadow {
    public static <T> T extract(Object instance) {
        throw new AssumptionViolatedException("asks for Robolectric's shadow of " + instance.getClass().getName());
    }

    public static <T> T newInstanceOf(Class<T> type) {
        return org.robolectric.util.ReflectionHelpers.callConstructor(type);
    }
}
