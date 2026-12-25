package dev.winapk.animations;

import android.app.Activity;
import android.app.Dialog;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.os.Bundle;
import android.os.Handler;
import android.os.SystemClock;
import android.util.Log;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;

/**
 * What the window manager animates: this activity (red) opens SecondActivity (blue) and gets back from it with
 * the platform's transitions, shows and dismisses a dialog, then opens SecondActivity with animations that hold
 * still, for the last frame to be looked at. The `ANIMATIONS` lines are when the lifecycle calls came.
 */
public class FirstActivity extends Activity {
    static final String TAG = "ANIMATIONS";
    static long started;
    private int resumes;

    static void log(String what) { Log.i(TAG, what); }

    static View plain(Activity a, int color) {
        View v = new View(a);
        v.setBackgroundColor(color);
        a.setContentView(v);
        a.getWindow().getDecorView().setBackgroundColor(color);
        return v;
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        plain(this, Color.RED);
    }

    @Override protected void onResume() {
        super.onResume();
        resumes++;
        if (resumes == 1) new Handler().postDelayed(() -> open(false), 1000);
        if (resumes == 2) new Handler().postDelayed(this::dialog, 1500);
    }

    private void open(boolean hold) {
        log("start");
        started = SystemClock.uptimeMillis();
        startActivity(new Intent(this, SecondActivity.class).putExtra("hold", hold));
        if (hold) overridePendingTransition(R.anim.hold_right, R.anim.hold_half);
    }

    private void dialog() {
        Dialog d = new Dialog(this);
        d.requestWindowFeature(Window.FEATURE_NO_TITLE);
        View v = new View(this);
        d.setContentView(v, new ViewGroup.LayoutParams(200, 200));
        d.getWindow().setBackgroundDrawable(new ColorDrawable(Color.WHITE));
        d.show();
        new Handler().postDelayed(d::dismiss, 1000);
        new Handler().postDelayed(() -> open(true), 2000);
    }

    @Override protected void onStop() {
        super.onStop();
        // It is drawn under the one opening until the transition's end.
        log("first stopped, after the transition " + (SystemClock.uptimeMillis() - SecondActivity.shown >= 400));
    }
}
