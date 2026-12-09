package com.kiiwoom8.aimon;

import android.content.Context;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.util.DisplayMetrics;
import android.view.Gravity;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;

/* Whether the on-screen keyboard is up, for the overlay service (Kim 2026-12-03: "on mobile, disable aimon with effect
   on typing, reappear with termination of typing. make this smoothly"). A service has no window the keyboard would
   resize, so this adds one of its own: an invisible column 1 px wide and the screen's height that never takes a touch
   or the focus, placed behind the keyboard, with SOFT_INPUT_ADJUST_RESIZE. Android 11 and later report the keyboard in its insets
   (WindowInsets.Type.ime(), whoever has the focus); every version also shrinks its frame above the keyboard, which the
   layout sees. Either says "typing", reported at once; "done" waits DOWN_MS, so a keyboard that closes and opens again
   between two text fields does not bring her back for a moment (Kim 2026-12-09: she reacted "slowly rather than
   immediately" with 90 ms before a fade and 260 ms before the return). Main thread only. */
final class KeyboardWatch {
    interface Listener { void typing(boolean on); }

    private static final long DOWN_MS = 80;                // the wait before "done": the keyboard stayed down
    private static final float SHRUNK = 0.8f;              // the column below this share of its tallest: a keyboard

    private final Context context;
    private final WindowManager wm;
    private final Listener listener;
    private final Handler main = new Handler(Looper.getMainLooper());
    private View probe;
    private boolean added;
    private boolean byInsets, bySize;      // what each signal says now
    private boolean reported;              // what the listener was told last
    private int refScreen, tallest;        // the screen height the column was measured on, its tallest there

    KeyboardWatch(Context c, WindowManager wm, Listener listener) {
        this.context = c;
        this.wm = wm;
        this.listener = listener;
    }

    /** the keyboard as the listener last heard it */
    boolean typing() { return reported; }

    /** adds the column (once; needs the overlay permission) */
    void start() {
        if (added || !Settings.canDrawOverlays(context)) return;
        probe = new View(context);
        // FLAG_ALT_FOCUSABLE_IM with FLAG_NOT_FOCUSABLE: the column goes BEHIND the keyboard (it may be the keyboard's
        // layering target; the focused app stays its input target and keeps typing). Without it an overlay sits above
        // the keyboard and Android gives it no keyboard insets and never resizes it: on the API 34 emulator the first
        // version of this watch never saw a keyboard (CI, cb6a7fe)
        WindowManager.LayoutParams lp = new WindowManager.LayoutParams(1, WindowManager.LayoutParams.MATCH_PARENT,
                WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM
                        | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE,
                PixelFormat.TRANSPARENT);
        lp.gravity = Gravity.TOP | Gravity.START;
        lp.softInputMode = WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE;
        // Android 12+ drops a touch that passes through another app's overlay unless the overlay is see-through to
        // the system (window alpha at most 0.8): the column draws nothing and is fully transparent
        lp.alpha = 0f;
        lp.setTitle("AimonKeyboard");
        if (Build.VERSION.SDK_INT >= 30) {
            probe.setOnApplyWindowInsetsListener((v, insets) -> {
                byInsets = insets.isVisible(WindowInsets.Type.ime());
                changed();
                return insets;
            });
        }
        probe.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            // against the tallest the column has been on this screen size (a rotation starts again), never against a
            // guess of the bars' height: a column that starts short (the keyboard already up, or a system that never
            // gives an overlay the full height) never reads as typing, so she can only stay, never vanish for good
            int h = b - t, s = screenHeight();
            if (s != refScreen) { refScreen = s; tallest = 0; }
            if (h > tallest) tallest = h;
            bySize = h > 0 && h < tallest * SHRUNK;
            changed();
        });
        try {
            wm.addView(probe, lp);
            added = true;
        } catch (RuntimeException e) {   // the permission went away in between: no typing signal, she just stays
            android.util.Log.w("Aimon", "keyboard watch: " + e.getMessage());
            probe = null;
        }
    }

    void stop() {
        main.removeCallbacksAndMessages(null);
        if (added) {
            try { wm.removeView(probe); } catch (RuntimeException ignored) {}
        }
        added = false;
        probe = null;
        byInsets = bySize = false;
        refScreen = tallest = 0;
        if (reported) {
            reported = false;
            listener.typing(false);
        }
    }

    private void changed() {
        main.removeCallbacksAndMessages(null);
        boolean now = byInsets || bySize;
        if (now == reported) return;
        if (now) {
            reported = true;
            listener.typing(true);
            return;
        }
        main.postDelayed(() -> {
            if (byInsets || bySize || !reported) return;
            reported = false;
            listener.typing(false);
        }, DOWN_MS);
    }

    private int screenHeight() {
        if (Build.VERSION.SDK_INT >= 30) {
            Rect b = wm.getMaximumWindowMetrics().getBounds();
            return b.height();
        }
        DisplayMetrics m = new DisplayMetrics();
        wm.getDefaultDisplay().getRealMetrics(m);
        return m.heightPixels;
    }
}
