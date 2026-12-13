package com.kiiwoom8.aimon;

import android.app.Activity;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/* 캡처's editor: the frozen picture full screen with a card at the bottom (사각형, 자유형, 전체 화면; 취소, 완료). The phone has no windows, so
   the PC's 창 is not here (snip_mode=window opens as the whole screen). Back and 취소 close it and keep nothing. 완료 hands the
   picture and the selection to Snip.complete (crop, clipboard, Pictures/Aimon, notification); the editor closes after the clipboard is set. */
public final class SnipActivity extends Activity {
    private Bitmap bmp;
    private boolean handedOff;
    private SnipView view;
    private TextView hint, done;
    private LinearLayout controls;
    private TextView[] tools = new TextView[3];
    private String shownMode;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        Tx.init(this);
        bmp = b == null ? Snip.take() : null;   // recreated by the system: the picture is gone
        if (bmp == null) { finish(); return; }
        Window win = getWindow();
        win.addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS);
        if (Build.VERSION.SDK_INT >= 28) win.getAttributes().layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        hideBars();
        shownMode = Snip.mode(this);

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        view = new SnipView(this, bmp);
        root.addView(view, new FrameLayout.LayoutParams(-1, -1));

        // All controls sit in one card at the bottom: a top bar ran under the camera hole (완료 was on it) and pushed ✕ off the
        // right edge. Every button takes an equal share of its row, so no label can push another one out.
        LinearLayout modes = row(), actions = row();
        String[] names = {Tx.t("SN_RECT"), Tx.t("SN_FREE"), Tx.t("SN_SCREEN")};
        for (int i = 0; i < 3; i++) {
            final int tool = i;
            tools[i] = button(names[i], v -> pick(tool));
            modes.addView(tools[i], share());
        }
        TextView cancel = button(Tx.t("SN_CANCEL"), v -> finish());
        cancel.setBackground(round(0xFF3C4043, dp(10)));
        done = button(Tx.t("SN_DONE_BTN"), v -> finishWithResult());
        done.setBackground(round(0xFF4F8CFF, dp(10)));
        actions.addView(cancel, share());
        actions.addView(done, share());

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.VERTICAL);
        bar.setPadding(dp(4), dp(4), dp(4), dp(4));
        bar.setBackground(round(0xF2202124, dp(14)));
        bar.addView(modes);
        bar.addView(actions);

        hint = new TextView(this);
        hint.setTextColor(Color.WHITE);
        hint.setTextSize(14);
        hint.setGravity(Gravity.CENTER);
        hint.setPadding(dp(12), dp(6), dp(12), dp(6));
        hint.setBackground(round(0xB3000000, dp(10)));

        controls = new LinearLayout(this);
        controls.setOrientation(LinearLayout.VERTICAL);
        controls.setGravity(Gravity.CENTER_HORIZONTAL);
        LinearLayout.LayoutParams hlp = new LinearLayout.LayoutParams(-2, -2);
        hlp.bottomMargin = dp(8);
        controls.addView(hint, hlp);
        controls.addView(bar, new LinearLayout.LayoutParams(-1, -2));
        int width = Math.min(getResources().getDisplayMetrics().widthPixels - dp(16), dp(420));
        final FrameLayout.LayoutParams clp = new FrameLayout.LayoutParams(width, -2, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        clp.bottomMargin = dp(24);
        root.addView(controls, clp);
        root.setOnApplyWindowInsetsListener((v, ins) -> {
            clp.bottomMargin = dp(24) + ins.getSystemWindowInsetBottom();
            controls.setLayoutParams(clp);
            return ins;
        });
        setContentView(root);
        view.setListener(this::refresh);
        view.setTool(SnipGeometry.toolOf(shownMode));
        refresh();
    }

    private void pick(int tool) {
        view.setTool(tool);
        String m = SnipGeometry.modeOf(tool);
        if (!m.equals(shownMode)) {   // the next snip opens in it (on the PC too): only when it changed
            shownMode = m;
            Snip.saveMode(this, m);
        }
        refresh();
    }

    private void refresh() {
        int t = view.tool();
        for (int i = 0; i < 3; i++) {
            tools[i].setBackground(i == t ? round(0xFF5F6368, dp(10)) : null);
            tools[i].setSelected(i == t);
        }
        hint.setText(t == SnipGeometry.RECT ? Tx.t("SN_HINT_RECT") : t == SnipGeometry.FREE ? Tx.t("SN_HINT_FREE") : Tx.t("SN_HINT_SCREEN"));
        boolean ok = view.ready();
        done.setEnabled(ok);
        done.setAlpha(ok ? 1f : 0.4f);
        controls.setVisibility(view.dragging() ? View.INVISIBLE : View.VISIBLE);   // what is under the card can be selected too
    }

    private void finishWithResult() {
        if (!view.ready() || handedOff) return;
        handedOff = true;
        int tool = view.tool();
        int[] box = view.box();
        float[] xs = view.lassoX(), ys = view.lassoY();
        int n = view.lassoN();
        controls.setVisibility(View.GONE);
        view.release();   // the worker recycles the bitmap
        Snip.complete(this, bmp, tool, box, xs, ys, n, this::finish);
    }

    @Override public void onBackPressed() {
        if (!handedOff) super.onBackPressed();
    }

    @Override protected void onDestroy() {
        if (view != null) view.release();
        if (!handedOff && bmp != null) bmp.recycle();   // closed: nothing is kept
        bmp = null;
        super.onDestroy();
    }

    @Override public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        if (focus) hideBars();
    }

    @SuppressWarnings("deprecation")
    private void hideBars() {
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
    }

    /** the editor is never left on screen with the user's attention elsewhere */
    @Override protected void onStop() {
        super.onStop();
        if (!isFinishing()) finish();
    }

    private LinearLayout row() {
        LinearLayout r = new LinearLayout(this);
        r.setBaselineAligned(false);
        return r;
    }

    /** an equal share of a row */
    private LinearLayout.LayoutParams share() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, -1, 1);
        lp.setMargins(dp(4), dp(4), dp(4), dp(4));
        return lp;
    }

    private TextView button(String label, View.OnClickListener l) {
        TextView t = new TextView(this);
        t.setText(label);
        t.setTextColor(Color.WHITE);
        t.setTextSize(15);
        t.setGravity(Gravity.CENTER);
        t.setMinHeight(dp(44));
        t.setMinWidth(dp(44));
        t.setPadding(dp(4), dp(6), dp(4), dp(6));
        t.setClickable(true);
        t.setOnClickListener(l);
        return t;
    }

    private static GradientDrawable round(int color, int radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(radius);
        return g;
    }

    private int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    /* ------------------------------------------------------------ the picture and its selection */

    /** The picture drawn over the whole view (the picture is the screen) and the selection on it. All selection numbers are in
     *  the picture's pixels; a touch is turned into them. */
    private static final class SnipView extends View {
        interface Listener { void changed(); }

        private Bitmap bmp;
        private final Paint dim = new Paint(), line = new Paint(Paint.ANTI_ALIAS_FLAG), edge = new Paint(Paint.ANTI_ALIAS_FLAG), dot = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Rect all = new Rect();
        private final float slop;
        private Listener listener;
        private int tool = SnipGeometry.RECT;
        private int[] sel;                       // rectangle {l, t, r, b} in picture pixels
        private int grab = SnipGeometry.NONE;    // the corner or body being dragged
        private float anchorX, anchorY, lastX, lastY;
        private boolean fresh;                   // a new rectangle is being drawn from the anchor
        private float[] xs = new float[256], ys = new float[256];
        private int n;
        private boolean closed;
        private boolean dragging;                // a finger is drawing or moving the selection
        private int[] box;                       // the lasso's box once it is closed

        SnipView(Context c, Bitmap bmp) {
            super(c);
            this.bmp = bmp;
            float d = c.getResources().getDisplayMetrics().density;
            slop = 30 * d;
            dim.setColor(0x99000000);
            line.setColor(Color.WHITE);
            line.setStyle(Paint.Style.STROKE);
            line.setStrokeWidth(2 * d);
            edge.setColor(0xFF1A73E8);
            edge.setStyle(Paint.Style.STROKE);
            edge.setStrokeWidth(4 * d);
            dot.setColor(Color.WHITE);
            setContentDescription(Tx.t("SN_SNIP"));
        }

        void setListener(Listener l) { listener = l; }

        /** the picture belongs to someone else now: draw nothing and take no touch */
        void release() { bmp = null; invalidate(); }

        int tool() { return tool; }

        boolean dragging() { return dragging; }

        void setTool(int t) {
            tool = t;
            sel = null;
            n = 0;
            closed = false;
            box = null;
            grab = SnipGeometry.NONE;
            invalidate();
        }

        boolean ready() { return tool == SnipGeometry.SCREEN || (tool == SnipGeometry.RECT && SnipGeometry.usable(sel)) || (tool == SnipGeometry.FREE && closed && box != null); }

        /** the selection in picture pixels: the rectangle, the lasso's box, null for the whole screen */
        int[] box() { return tool == SnipGeometry.RECT ? sel : tool == SnipGeometry.FREE ? box : null; }

        float[] lassoX() { return xs; }

        float[] lassoY() { return ys; }

        int lassoN() { return n; }

        private float bx(float x) { return x * bmp.getWidth() / Math.max(1, getWidth()); }

        private float by(float y) { return y * bmp.getHeight() / Math.max(1, getHeight()); }

        private float vx(float x) { return x * getWidth() / (float) bmp.getWidth(); }

        private float vy(float y) { return y * getHeight() / (float) bmp.getHeight(); }

        @Override protected void onDraw(Canvas c) {
            if (bmp == null) return;
            all.set(0, 0, getWidth(), getHeight());
            c.drawBitmap(bmp, null, all, null);
            if (tool == SnipGeometry.RECT && sel != null) {
                RectF r = new RectF(vx(sel[0]), vy(sel[1]), vx(sel[2]), vy(sel[3]));
                c.save();
                c.clipOutRect(r);
                c.drawPaint(dim);
                c.restore();
                c.drawRect(r, line);
                float k = 8 * getResources().getDisplayMetrics().density;
                float[] px = {r.left, r.right, r.left, r.right}, py = {r.top, r.top, r.bottom, r.bottom};
                for (int i = 0; i < 4; i++) {
                    c.drawCircle(px[i], py[i], k, dot);
                    c.drawCircle(px[i], py[i], k, edge);
                }
            } else if (tool == SnipGeometry.FREE && n > 1) {
                Path p = new Path();
                p.moveTo(vx(xs[0]), vy(ys[0]));
                for (int i = 1; i < n; i++) p.lineTo(vx(xs[i]), vy(ys[i]));
                if (closed) {
                    p.close();
                    c.save();
                    c.clipOutPath(p);
                    c.drawPaint(dim);
                    c.restore();
                }
                c.drawPath(p, edge);
                c.drawPath(p, line);
            } else if (tool == SnipGeometry.SCREEN) {
                c.drawRect(2, 2, getWidth() - 2, getHeight() - 2, edge);
            }
        }

        @Override public boolean onTouchEvent(MotionEvent e) {
            if (bmp == null || tool == SnipGeometry.SCREEN) return false;
            float x = bx(e.getX()), y = by(e.getY());
            int w = bmp.getWidth(), h = bmp.getHeight();
            dragging = e.getActionMasked() == MotionEvent.ACTION_MOVE;
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    lastX = x;
                    lastY = y;
                    if (tool == SnipGeometry.FREE) {
                        n = 0;
                        closed = false;
                        box = null;
                        add(x, y);
                    } else {
                        grab = sel == null ? SnipGeometry.NONE : SnipGeometry.handleAt(sel, x, y, slop * bmp.getWidth() / Math.max(1, getWidth()));
                        fresh = grab == SnipGeometry.NONE;
                        anchorX = x;
                        anchorY = y;
                        if (fresh) sel = null;
                    }
                    break;
                case MotionEvent.ACTION_MOVE:
                    if (tool == SnipGeometry.FREE) {
                        float dx = vx(x) - vx(xs[n - 1]), dy = vy(y) - vy(ys[n - 1]);
                        if (dx * dx + dy * dy >= 16) add(x, y);
                    } else if (fresh) {
                        sel = SnipGeometry.rect(anchorX, anchorY, x, y, w, h);
                    } else if (grab != SnipGeometry.NONE && sel != null) {
                        sel = SnipGeometry.drag(sel, grab, x, y, x - lastX, y - lastY, w, h);
                        lastX = x;
                        lastY = y;
                    }
                    break;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    if (tool == SnipGeometry.FREE) {
                        box = SnipGeometry.bounds(xs, ys, n, w, h);
                        closed = box != null;
                        if (!closed) n = 0;
                    } else {
                        if (sel != null && !SnipGeometry.usable(sel)) sel = null;
                        fresh = false;
                        grab = SnipGeometry.NONE;
                    }
                    break;
                default:
                    break;
            }
            invalidate();
            if (listener != null) listener.changed();
            return true;
        }

        private void add(float x, float y) {
            if (n == xs.length && n < 8192) {
                xs = java.util.Arrays.copyOf(xs, n * 2);
                ys = java.util.Arrays.copyOf(ys, n * 2);
            }
            if (n < xs.length) { xs[n] = x; ys[n] = y; n++; }
        }
    }
}
