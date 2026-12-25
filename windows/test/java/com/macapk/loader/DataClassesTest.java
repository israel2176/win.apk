// DataClassesTest -- the classes that hold or format data and are AOSP's (aosp_app_take.sh, DATA_TAKE),
// as an app calls them: org.json's tokener and error texts, ErrnoException's message, JobWorkItem's
// extras, MediaFormat's key sets, MacAddress and AudioFormat in a Parcel, ScanRecord, ExifInterface
// reading and saving a JPEG; every OsConstants constant read as an app reads it; and that a file whose
// descriptor native code was given can be deleted once its stream is closed.
//
//   winapk-runtime --java-test <class path> com.macapk.loader.DataClassesTest <scratch dir>
//
// Prints PASS/FAIL per check and "ALL PASSED" at the end; exits 1 on a failure.
package com.macapk.loader;

import android.app.job.JobWorkItem;
import android.bluetooth.le.ScanRecord;
import android.content.Intent;
import android.media.AudioFormat;
import android.media.ExifInterface;
import android.media.MediaFormat;
import android.net.MacAddress;
import android.os.Parcel;
import android.os.PersistableBundle;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.file.Files;
import java.util.Objects;
import java.util.Set;
import java.util.concurrent.Callable;
import org.json.JSONArray;
import org.json.JSONObject;
import org.json.JSONTokener;

public class DataClassesTest {
    static int failures;

    static void eq(String name, Object want, Object got) {
        boolean ok = Objects.equals(want, got);
        System.out.println((ok ? "PASS " : "FAIL ") + name + " (want " + want + ", got " + got + ")");
        if (!ok) failures++;
    }

    /** The exception `c` throws, as "Class: message", or what it returns. */
    static Object outcome(Callable<?> c) {
        try {
            return c.call();
        } catch (Throwable t) {
            return t.getClass().getSimpleName() + ": " + t.getMessage();
        }
    }

    static void json() throws Exception {
        JSONTokener t = new JSONTokener("a, b c");
        eq("JSONTokener.next", 'a', t.next());
        eq("JSONTokener.nextClean", ',', t.nextClean());
        eq("JSONTokener.nextTo", "b", t.nextTo('c'));
        eq("JSONTokener.dehexchar", 15, JSONTokener.dehexchar('f'));
        eq("a null name", "JSONException: Names must be non-null", outcome(() -> new JSONObject().put((String) null, 1)));
        eq("names() of an empty object", null, new JSONObject().names());
        eq("a number for an object", "JSONException: Value 1 of type java.lang.Integer cannot be converted to JSONObject",
                outcome(() -> new JSONObject("1")));
        eq("an index past the end", "JSONException: Index 3 out of range [0..0)", outcome(() -> new JSONArray().get(3)));
    }

    static void errno() throws Exception {
        ErrnoException e = new ErrnoException("open", OsConstants.ENOENT);
        eq("ErrnoException's message", "open failed: ENOENT (No such file or directory)", e.getMessage());
        eq("rethrowAsIOException", "IOException: " + e.getMessage(), outcome(() -> {
            throw e.rethrowAsIOException();
        }));
        eq("Os.strerror", "Permission denied", Os.strerror(OsConstants.EACCES));
        eq("Os.strerror of no error", "Unknown error 4000", Os.strerror(4000));
        eq("SO_REUSEADDR", 2, OsConstants.class.getField("SO_REUSEADDR").getInt(null));
        // Bionic's are calls, not numbers in a header: the first real-time signal it leaves an app, and the last.
        eq("SIGRTMIN", 41, OsConstants.class.getField("SIGRTMIN").getInt(null));
        eq("SIGRTMAX", 64, OsConstants.class.getField("SIGRTMAX").getInt(null));
        eq("SIGTERM", 15, OsConstants.class.getField("SIGTERM").getInt(null));
        eq("MAP_SHARED", 1, OsConstants.class.getField("MAP_SHARED").getInt(null));
        eq("gaiName", "EAI_NONAME", OsConstants.gaiName(OsConstants.EAI_NONAME));
        eq("WEXITSTATUS", 3, OsConstants.WEXITSTATUS(3 << 8));
        eq("WIFSIGNALED", true, OsConstants.WIFSIGNALED(9));
    }

    static void records() {
        PersistableBundle extras = new PersistableBundle();
        extras.putInt("k", 7);
        JobWorkItem item = new JobWorkItem.Builder().setIntent(new Intent("a.b.C")).setExtras(extras).build();
        Parcel p = Parcel.obtain();
        item.writeToParcel(p, 0);
        MacAddress mac = MacAddress.fromString("02:11:22:33:44:55");
        mac.writeToParcel(p, 0);
        AudioFormat audio = new AudioFormat.Builder().setSampleRate(48000)
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT).setChannelMask(AudioFormat.CHANNEL_OUT_STEREO).build();
        audio.writeToParcel(p, 0);
        p.setDataPosition(0);
        JobWorkItem back = JobWorkItem.CREATOR.createFromParcel(p);
        eq("JobWorkItem's extras from a Parcel", 7, back.getExtras().getInt("k"));
        eq("JobWorkItem's intent from a Parcel", "a.b.C", back.getIntent().getAction());
        eq("MacAddress from a Parcel", mac, MacAddress.CREATOR.createFromParcel(p));
        eq("AudioFormat from a Parcel", audio, AudioFormat.CREATOR.createFromParcel(p));
        eq("AudioFormat's frame size", 4, audio.getFrameSizeInBytes());
        eq("a sample rate out of range", "IllegalArgumentException: Invalid sample rate 1",
                outcome(() -> new AudioFormat.Builder().setSampleRate(1)));
        MediaFormat f = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, 640, 480);
        f.setFeatureEnabled("secure-playback", true);
        eq("MediaFormat.getKeys", Set.of("mime", "width", "height"), Set.copyOf(f.getKeys()));
        eq("MediaFormat.getFeatures", Set.of("secure-playback"), Set.copyOf(f.getFeatures()));
        ScanRecord r = ScanRecord.parseFromBytes(new byte[] {2, 1, 6, 5, 9, 'n', 'a', 'm', 'e'});
        eq("ScanRecord's name", "name", r.getDeviceName());
        eq("ScanRecord's flags", 6, r.getAdvertiseFlags());
    }

    /** The smallest file ExifInterface takes as a JPEG: SOI, a JFIF segment, SOS and EOI. */
    static byte[] jpeg() throws IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        for (int v : new int[] {0xff, 0xd8, 0xff, 0xe0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0,
                0xff, 0xda, 0, 8, 1, 1, 0, 0, 0x3f, 0, 0x55, 0xff, 0xd9}) {
            b.write(v);
        }
        return b.toByteArray();
    }

    static void files(File dir) throws Exception {
        dir.mkdirs();
        File photo = new File(dir, "photo.jpg");
        Files.write(photo.toPath(), jpeg());
        ExifInterface exif = new ExifInterface(photo.getPath());
        eq("no orientation yet", 0, exif.getAttributeInt(ExifInterface.TAG_ORIENTATION, 0));
        exif.setAttribute(ExifInterface.TAG_ORIENTATION, "6");
        exif.setAttribute(ExifInterface.TAG_MAKE, "Win.apk");
        exif.saveAttributes();
        ExifInterface again = new ExifInterface(photo.getPath());
        eq("the orientation saved", 6, again.getAttributeInt(ExifInterface.TAG_ORIENTATION, 0));
        eq("the maker saved", "Win.apk", again.getAttribute(ExifInterface.TAG_MAKE));
        eq("the photo deletes after its tags were read", true, photo.delete());

        File plain = new File(dir, "plain.bin");
        Files.write(plain.toPath(), new byte[8]);
        try (FileInputStream in = new FileInputStream(plain)) {
            eq("lseek on a stream's descriptor", 8L, Os.lseek(in.getFD(), 0, OsConstants.SEEK_END));
        }
        // Through libcore's own Os, BlockGuardOs around Win.apk's Linux, as reflection reaches it.
        java.io.FileDescriptor fd = libcore.io.Libcore.os.open(plain.getPath(), OsConstants.O_RDONLY, 0);
        eq("Libcore.os.open", true, fd.valid());
        libcore.io.Libcore.os.close(fd);
        eq("the file deletes once its stream is closed", true, plain.delete());
    }

    public static void main(String[] args) throws Exception {
        json();
        errno();
        records();
        files(new File(args[0]));
        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }
}
