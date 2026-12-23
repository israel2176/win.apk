// android.util.TimeFormatException -- thrown by android.text.format.Time
// when parsing a malformed time string. AOSP:
// frameworks/base/core/java/android/util/TimeFormatException.java
package android.util;

public class TimeFormatException extends RuntimeException {
    /** @hide */
    public TimeFormatException(String s) {
        super(s);
    }
}
