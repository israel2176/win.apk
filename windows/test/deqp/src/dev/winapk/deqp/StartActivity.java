package dev.winapk.deqp;

import android.app.Activity;
import android.app.NativeActivity;
import android.content.Intent;
import android.os.Bundle;
import android.util.Log;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/** What dEQP's instrumentation does: starts the test activity with a command line, here cmdline.txt's. */
public class StartActivity extends Activity {
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        try {
            File file = new File(getExternalFilesDir(null), "cmdline.txt");
            String line = new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8).trim();
            Log.i("DEQP", "deqp " + line);
            startActivity(new Intent(this, NativeActivity.class).putExtra("cmdLine", line));
        } catch (Exception e) {
            Log.e("DEQP", "no command line", e);
        }
        finish();
    }
}
