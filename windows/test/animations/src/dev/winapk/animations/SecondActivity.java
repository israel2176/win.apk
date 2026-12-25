package dev.winapk.animations;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.os.Bundle;
import android.os.Handler;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;

/** Opened by FirstActivity: goes back by itself, or stays with a dialog dismissed while it is still coming in. */
public class SecondActivity extends Activity {
    static long shown;
    private long finished;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        View v = FirstActivity.plain(this, Color.BLUE);
        shown = SystemClock.uptimeMillis();
        if (getIntent().getBooleanExtra("hold", false)) {
            v.postDelayed(this::dialog, 500);
        } else {
            new Handler().postDelayed(() -> {
                finished = SystemClock.uptimeMillis();
                finish();
            }, 2000);
        }
    }

    /** A green band over the lower quarter; dismissed, it stays with its activity until that one is in place. */
    private void dialog() {
        Dialog d = new Dialog(this);
        d.requestWindowFeature(Window.FEATURE_NO_TITLE);
        d.setContentView(new View(this));
        Window w = d.getWindow();
        w.setBackgroundDrawable(new ColorDrawable(Color.GREEN));
        w.setGravity(Gravity.BOTTOM);
        w.clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
        w.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, getResources().getDisplayMetrics().heightPixels / 4);
        d.show();
        new Handler().postDelayed(() -> {
            d.dismiss();
            FirstActivity.log("dialog dismissed in the transition");
        }, 500);
    }

    @Override protected void onDestroy() {
        super.onDestroy();
        FirstActivity.log("second destroyed, after the transition " + (SystemClock.uptimeMillis() - finished >= 400));
    }
}
