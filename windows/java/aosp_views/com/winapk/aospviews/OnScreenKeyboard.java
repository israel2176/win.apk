// The on-screen keyboard: the input method's window of a phone, for an app whose details page in the
// library says "Show an on-screen keyboard" (WINAPK_ON_SCREEN_KEYBOARD=1). It is Android's own setting
// for a device with a keyboard attached ("Show on-screen keyboard", show_ime_with_hard_keyboard), off
// unless chosen, as there: without it an app is told what a phone with a hardware keyboard tells it.
//
// ImeService shows and hides it as InputMethodManagerService does its input method. While it is up it is
// what an app sees of any keyboard: a TYPE_INPUT_METHOD window at the bottom of the display and the
// ime() insets source of its frame (AospWindows.fillInsets), so adjustResize, adjustPan,
// getWindowVisibleDisplayFrame and WindowInsets.isVisible(ime()) answer as on a phone. Its keys work on
// the focused editor's InputConnection. The PC's own keyboard types beside it.
//
// The height is AOSP LatinIME's (config_default_keyboard_height and the suggestions strip's), here with
// the strip a bar that closes it. The letters are English, and Hebrew when the device's languages have
// it. Main thread only.
package com.winapk.aospviews;

import android.content.Context;
import android.content.res.Configuration;
import android.graphics.Rect;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.LocaleList;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.widget.LinearLayout;
import android.widget.TextView;

final class OnScreenKeyboard {
    private OnScreenKeyboard() {}

    static final boolean ENABLED = "1".equals(System.getenv("WINAPK_ON_SCREEN_KEYBOARD"));

    /** LatinIME's config_default_keyboard_height (205.6dp; 176dp in landscape) and suggestions strip (40dp). */
    private static final float KEYS_DP = 205.6f, KEYS_LAND_DP = 176f, BAR_DP = 40f;
    /** LatinIME's key repeat: the first after 400 ms, then every 50. */
    private static final int REPEAT_START_MS = 400, REPEAT_MS = 50;

    private static final String SHIFT = "\u21e7", DELETE = "\u232b", ENTER = "\u21b5", CLOSE = "\u25be", SYMBOLS = "?123",
            LETTERS = "ABC", LANGUAGE = "\u05d0/A", SPACE = " ";

    private static final String[][] ENGLISH = {
        {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p"},
        {"a", "s", "d", "f", "g", "h", "j", "k", "l"},
        {SHIFT, "z", "x", "c", "v", "b", "n", "m", DELETE},
    };
    private static final String[][] HEBREW = {
        {"'", "-", "\u05e7", "\u05e8", "\u05d0", "\u05d8", "\u05d5", "\u05df", "\u05dd", "\u05e4"},
        {"\u05e9", "\u05d3", "\u05d2", "\u05db", "\u05e2", "\u05d9", "\u05d7", "\u05dc", "\u05da", "\u05e3"},
        {"\u05d6", "\u05e1", "\u05d1", "\u05d4", "\u05e0", "\u05de", "\u05e6", "\u05ea", "\u05e5", DELETE},
    };
    private static final String[][] SIGNS = {
        {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"},
        {"@", "#", "$", "%", "&", "-", "+", "(", ")", "/"},
        {"*", "\"", "'", ":", ";", "!", "?", "_", "=", DELETE},
    };
    private static final String[][] NUMBER = {
        {"1", "2", "3", "-"}, {"4", "5", "6", ","}, {"7", "8", "9", DELETE}, {".", "0", SPACE, ENTER},
    };
    private static final String[][] PHONE = {
        {"1", "2", "3", "-"}, {"4", "5", "6", "+"}, {"7", "8", "9", DELETE}, {"*", "0", "#", ENTER},
    };

    private static View sWindow;
    private static LinearLayout sKeys;
    private static int sHeight;
    private static boolean sSigns, sShift;
    private static boolean sHebrew = LocaleList.getDefault().get(0).getLanguage().matches("he|iw");
    private static final boolean sTwoLanguages = hebrewListed();

    private static boolean hebrewListed() {
        LocaleList l = LocaleList.getDefault();
        for (int i = 0; i < l.size(); i++) {
            if (l.get(i).getLanguage().matches("he|iw")) return true;
        }
        return false;
    }

    static boolean shown() { return sWindow != null; }

    /** The ime() source's frame: the window's, empty while it is hidden. */
    static Rect frame() {
        int h = shown() ? sHeight : 0;
        return new Rect(0, AospWindows.heightPx() - h, AospWindows.widthPx(), AospWindows.heightPx());
    }

    static void show() {
        if (sWindow != null) return;
        Context c = AospWindows.context();
        if (c == null) return;
        c = new android.view.ContextThemeWrapper(c, android.R.style.Theme_DeviceDefault_Light);
        LinearLayout root = new LinearLayout(c);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setLayoutDirection(View.LAYOUT_DIRECTION_LTR);
        root.setBackground(new ColorDrawable(night() ? 0xff202124 : 0xffe8eaed));
        TextView close = key(c, CLOSE);
        close.setBackground(null);
        close.setGravity(Gravity.CENTER_VERTICAL | Gravity.END);
        close.setPadding(0, 0, px(20), 0);
        boolean land = AospWindows.widthPx() > AospWindows.heightPx();
        root.addView(close, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(BAR_DP)));
        sKeys = new LinearLayout(c);
        sKeys.setOrientation(LinearLayout.VERTICAL);
        root.addView(sKeys, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));
        sHeight = Math.min(px((land ? KEYS_LAND_DP : KEYS_DP) + BAR_DP), AospWindows.heightPx());
        sSigns = sShift = false;
        sWindow = root;
        layKeys();
        WindowManager.LayoutParams a = new WindowManager.LayoutParams(WindowManager.LayoutParams.MATCH_PARENT, sHeight,
                WindowManager.LayoutParams.TYPE_INPUT_METHOD, WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                        | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED, android.graphics.PixelFormat.OPAQUE);
        a.gravity = Gravity.BOTTOM;
        a.setFitInsetsTypes(0);
        a.setTitle("InputMethod");
        c.getSystemService(WindowManager.class).addView(root, a);
        AospWindows.sendInsets();
        tellFocused(true);
    }

    static void hide() {
        View w = sWindow;
        if (w == null) return;
        sWindow = null;
        sKeys = null;
        w.getContext().getSystemService(WindowManager.class).removeViewImmediate(w);
        AospWindows.sendInsets();
        tellFocused(false);
    }

    /** The window with the focus asked for ime() or not from now on, as the input method's window coming and
     *  going tells its target (IWindow.showInsets / hideInsets): WindowInsetsController.hide(ime()) does
     *  nothing in a window that has not asked. */
    private static void tellFocused(boolean shown) {
        AospWindows.Win f = InputRouter.focused();
        if (f == null) return;
        try {
            if (shown) f.window.showInsets(WindowInsets.Type.ime(), true, null);
            else f.window.hideInsets(WindowInsets.Type.ime(), true, null);
        } catch (android.os.RemoteException | RuntimeException e) {
            System.err.println(AospWindows.TAG + "the keyboard to " + f.attrs.getTitle() + ": " + e);
        }
    }

    /** The display has another size or density: the window is made anew for it. */
    static void displayChanged() {
        if (sWindow == null) return;
        hide();
        show();
    }

    /** Another editor: the keys for it. */
    static void update() {
        if (sWindow == null) return;
        sSigns = sShift = false;
        layKeys();
    }

    private static boolean night() {
        return (AospWindows.configuration().uiMode & Configuration.UI_MODE_NIGHT_MASK) == Configuration.UI_MODE_NIGHT_YES;
    }

    private static int px(float dp) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, dp, AospWindows.metrics()));
    }

    private static void layKeys() {
        EditorInfo e = ImeService.editor();
        int kind = e != null ? e.inputType & InputType.TYPE_MASK_CLASS : InputType.TYPE_NULL;
        String[][] rows;
        if (kind == InputType.TYPE_CLASS_NUMBER || kind == InputType.TYPE_CLASS_DATETIME) {
            rows = NUMBER;
        } else if (kind == InputType.TYPE_CLASS_PHONE) {
            rows = PHONE;
        } else {
            String[][] three = sSigns ? SIGNS : sHebrew ? HEBREW : ENGLISH;
            String mode = sSigns ? LETTERS : SYMBOLS;
            String[] last = sTwoLanguages ? new String[] {mode, LANGUAGE, ",", SPACE, ".", ENTER}
                    : new String[] {mode, ",", SPACE, ".", ENTER};
            rows = new String[][] {three[0], three[1], three[2], last};
        }
        sKeys.removeAllViews();
        for (String[] row : rows) {
            LinearLayout line = new LinearLayout(sKeys.getContext());
            for (String k : row) {
                LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT,
                        k.equals(SPACE) && rows != NUMBER ? 4f : k.length() > 1 || k.equals(SHIFT) ? 1.5f : 1f);
                p.setMargins(px(2), px(3), px(2), px(3));
                line.addView(key(sKeys.getContext(), k), p);
            }
            sKeys.addView(line, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));
        }
    }

    private static TextView key(Context c, String k) {
        TextView v = new TextView(c);
        boolean letter = !sHebrew && k.length() == 1 && Character.isLetter(k.charAt(0));
        v.setText(sShift && letter ? k.toUpperCase(java.util.Locale.ROOT) : k);
        v.setTextSize(TypedValue.COMPLEX_UNIT_PX, px(k.length() > 1 ? 14 : 20));
        v.setTextColor(night() ? 0xffe8eaed : 0xff202124);
        v.setGravity(Gravity.CENTER);
        v.setSingleLine();
        v.setClickable(true);
        v.setContentDescription(spoken(k));
        boolean plain = letter || k.equals(SPACE) || Character.isDigit(k.charAt(0));
        StateListDrawable bg = new StateListDrawable();
        bg.addState(new int[] {android.R.attr.state_pressed}, cap(night() ? 0xff80868b : 0xffbdc1c6));
        bg.addState(new int[0], cap(night() ? (plain ? 0xff3c4043 : 0xff2d2e31) : plain ? 0xffffffff : 0xffdadce0));
        v.setBackground(bg);
        if (k.equals(DELETE)) {
            v.setOnTouchListener(new Repeat());
            v.setOnClickListener(view -> press(DELETE));  // a screen reader's click
        } else {
            v.setOnClickListener(view -> press(k));
        }
        return v;
    }

    private static GradientDrawable cap(int color) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(px(5));
        return d;
    }

    private static String spoken(String k) {
        return switch (k) {
            case SHIFT -> "Shift";
            case DELETE -> "Delete";
            case ENTER -> "Enter";
            case CLOSE -> "Close the keyboard";
            case SYMBOLS -> "Symbols";
            case LETTERS -> "Letters";
            case LANGUAGE -> "Language";
            case SPACE -> "Space";
            default -> k;
        };
    }

    /** A key held repeats. */
    private static final class Repeat implements View.OnTouchListener, Runnable {
        private View mView;

        @Override public boolean onTouch(View v, MotionEvent e) {
            mView = v;
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN -> {
                    v.setPressed(true);
                    press(DELETE);
                    v.postDelayed(this, REPEAT_START_MS);
                }
                case MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                    v.setPressed(false);
                    v.removeCallbacks(this);
                }
                default -> { }
            }
            return true;
        }

        @Override public void run() {
            if (!mView.isAttachedToWindow()) return;
            press(DELETE);
            mView.postDelayed(this, REPEAT_MS);
        }
    }

    private static void press(String k) {
        switch (k) {
            case CLOSE -> hide();
            case SHIFT -> { sShift = !sShift; layKeys(); }
            case SYMBOLS -> { sSigns = true; layKeys(); }
            case LETTERS -> { sSigns = false; layKeys(); }
            case LANGUAGE -> { sHebrew = !sHebrew; sSigns = sShift = false; layKeys(); }
            default -> {
                InputConnection ic = ImeService.connection();
                if (ic == null) return;
                if (k.equals(DELETE)) {
                    sendKey(ic, KeyEvent.KEYCODE_DEL);
                } else if (k.equals(ENTER)) {
                    enter(ic);
                } else {
                    boolean shifted = sShift && Character.isLetter(k.charAt(0));
                    ic.commitText(shifted ? k.toUpperCase(java.util.Locale.ROOT) : k, 1);
                    if (shifted) { sShift = false; layKeys(); }
                }
            }
        }
    }

    /** InputMethodService.sendKeyChar('\n'): the editor's action, or the Enter key. */
    private static void enter(InputConnection ic) {
        EditorInfo e = ImeService.editor();
        if (e != null && e.actionLabel != null) {
            ic.performEditorAction(e.actionId);
            return;
        }
        int action = e != null ? e.imeOptions & EditorInfo.IME_MASK_ACTION : EditorInfo.IME_ACTION_NONE;
        if (e != null && (e.imeOptions & EditorInfo.IME_FLAG_NO_ENTER_ACTION) == 0
                && action != EditorInfo.IME_ACTION_NONE && action != EditorInfo.IME_ACTION_UNSPECIFIED) {
            ic.performEditorAction(action);
        } else {
            sendKey(ic, KeyEvent.KEYCODE_ENTER);
        }
    }

    /** InputMethodService.sendDownUpKeyEvents. */
    private static void sendKey(InputConnection ic, int code) {
        long now = android.os.SystemClock.uptimeMillis();
        int flags = KeyEvent.FLAG_SOFT_KEYBOARD | KeyEvent.FLAG_KEEP_TOUCH_MODE;
        for (int action : new int[] {KeyEvent.ACTION_DOWN, KeyEvent.ACTION_UP}) {
            ic.sendKeyEvent(new KeyEvent(now, now, action, code, 0, 0, android.view.KeyCharacterMap.VIRTUAL_KEYBOARD, 0,
                    flags));
        }
    }

    /** Back while the keyboard is up closes it, after the focused view had it (onKeyPreIme), as the input
     *  method takes it on a phone. */
    static boolean back(KeyEvent ev, View focusedRoot) {
        if (sWindow == null || ev.getKeyCode() != KeyEvent.KEYCODE_BACK) return false;
        if (focusedRoot != null && focusedRoot.dispatchKeyEventPreIme(ev)) return true;
        if (ev.getAction() == KeyEvent.ACTION_UP && !ev.isCanceled()) hide();
        return true;
    }
}
