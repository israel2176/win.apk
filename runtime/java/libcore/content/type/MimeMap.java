// libcore.content.type.MimeMap -- libcore's map between MIME types and file extensions, as AOSP's
// framework reads it (com.android.internal.util.MimeIconUtils, behind ContentResolver.getTypeInfo).
// The one map here is android.webkit.MimeTypeMap's, which on a device answers from this class.
package libcore.content.type;

import android.webkit.MimeTypeMap;

public final class MimeMap {
    private static final MimeMap DEFAULT = new MimeMap();

    private MimeMap() {}

    public static MimeMap getDefault() { return DEFAULT; }

    public boolean hasExtension(String extension) {
        return MimeTypeMap.getSingleton().hasExtension(extension);
    }

    public String guessMimeTypeFromExtension(String extension) {
        return MimeTypeMap.getSingleton().getMimeTypeFromExtension(extension);
    }

    public boolean hasMimeType(String mimeType) {
        return MimeTypeMap.getSingleton().hasMimeType(mimeType);
    }

    public String guessExtensionFromMimeType(String mimeType) {
        return MimeTypeMap.getSingleton().getExtensionFromMimeType(mimeType);
    }
}
