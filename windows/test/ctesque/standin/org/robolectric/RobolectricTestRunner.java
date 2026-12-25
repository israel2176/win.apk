package org.robolectric;

import org.junit.runners.BlockJUnit4ClassRunner;
import org.junit.runners.model.InitializationError;

/** The nativegraphics tests' runner: here they run in the app's own process, as they are. */
public class RobolectricTestRunner extends BlockJUnit4ClassRunner {
    public RobolectricTestRunner(Class<?> testClass) throws InitializationError {
        super(testClass);
    }
}
