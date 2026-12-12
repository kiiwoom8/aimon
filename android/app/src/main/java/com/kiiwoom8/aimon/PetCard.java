package com.kiiwoom8.aimon;

import android.app.Activity;
import android.app.Dialog;
import android.content.Context;
import android.content.DialogInterface;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.view.Gravity;
import android.view.Window;
import android.view.WindowManager;
import android.view.View;
import android.widget.DatePicker;
import android.widget.TimePicker;
import android.widget.LinearLayout;
import java.time.LocalDate;
import java.util.function.Consumer;
import java.util.function.IntConsumer;
import android.widget.ScrollView;
import android.widget.TextView;

final class PetCard {
    private static int dp(Context c, int n) {
        return Math.round(c.getResources().getDisplayMetrics().density * n);
    }

    private static GradientDrawable round(Context c, int color, int radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(dp(c, Math.round(Ui.role(radius))));
        return g;
    }

    private static TextView label(Context c, String text, int ink, int size) {
        TextView v = new TextView(c);
        v.setText(text);
        v.setTextColor(ink);
        v.setTextSize(size);
        v.setGravity(Gravity.CENTER_VERTICAL);
        v.setPadding(dp(c, 14), dp(c, 10), dp(c, 14), dp(c, 10));
        return v;
    }

    static Dialog show(Activity a, String title, String message, String[] choices, DialogInterface.OnClickListener pick) {
        return show(a, title, message, choices, pick, false);
    }

    static Dialog show(Activity a, String title, String message, String[] choices, DialogInterface.OnClickListener pick, boolean danger) {
        Dialog dialog = card(a, title, message, null, choices, pick, danger);
        dialog.setOnCancelListener(d -> a.finish());
        return dialog;
    }

    static void time(Context c, int minute, IntConsumer picked) {
        TimePicker time = new TimePicker(c);
        time.setIs24HourView(android.text.format.DateFormat.is24HourFormat(c));
        time.setHour(minute / 60);
        time.setMinute(minute % 60);
        card(c, Tx.t("PICK_TIME"), null, time, new String[]{Tx.t("N_DONE"), Tx.t("NT_CANCEL")},
                (dialog, index) -> {
                    if (index == 0) {
                        time.clearFocus();
                        picked.accept(time.getHour() * 60 + time.getMinute());
                    }
                });
    }

    static void date(Context c, LocalDate base, boolean allowEmpty, Consumer<String> picked) {
        DatePicker date = new DatePicker(c);
        date.init(base.getYear(), base.getMonthValue() - 1, base.getDayOfMonth(), null);
        String[] choices = allowEmpty ? new String[]{Tx.t("N_DONE"), Tx.t("CAL_NO_END"), Tx.t("NT_CANCEL")}
                : new String[]{Tx.t("N_DONE"), Tx.t("NT_CANCEL")};
        card(c, Tx.t("PICK_DATE"), null, date, choices, (dialog, index) -> {
            if (index == 0) {
                date.clearFocus();
                picked.accept(LocalDate.of(date.getYear(), date.getMonth() + 1, date.getDayOfMonth()).toString());
            } else if (allowEmpty && index == 1) picked.accept("");
        });
    }

    private static Dialog card(Context a, String title, String message, View picker, String[] choices,
                               DialogInterface.OnClickListener pick) {
        return card(a, title, message, picker, choices, pick, false);
    }

    private static Dialog card(Context a, String title, String message, View picker, String[] choices,
                               DialogInterface.OnClickListener pick, boolean danger) {
        Dialog dialog = build(a, title, message, picker, choices, pick, danger);
        dialog.show();
        int width = Math.min(dp(a, 380), a.getResources().getDisplayMetrics().widthPixels - dp(a, 32));
        dialog.getWindow().setLayout(width, WindowManager.LayoutParams.WRAP_CONTENT);
        return dialog;
    }

    /** the card's dialog with its content, not shown (UiShotsTest draws its decor view; a Dialog on a plain Context cannot be shown) */
    static Dialog build(Context a, String title, String message, View picker, String[] choices,
                        DialogInterface.OnClickListener pick) {
        return build(a, title, message, picker, choices, pick, false);
    }

    /** `danger`: the first choice destroys something, so it is filled `bad` with `surface` text */
    static Dialog build(Context a, String title, String message, View picker, String[] choices,
                        DialogInterface.OnClickListener pick, boolean danger) {
        PetBubble.Theme t = PetBubble.themeOf(a);
        // A tap outside the card closes it. Dialog's own test measures against the decor view, which a translucent
        // activity's theme can leave screen-sized (Kim 2026-12-12: PageAccessActivity's card stayed): test the card itself.
        final View[] cardView = new View[1];
        Dialog dialog = new Dialog(a) {
            @Override public boolean onTouchEvent(android.view.MotionEvent e) {
                View c = cardView[0];
                if (e.getActionMasked() == android.view.MotionEvent.ACTION_DOWN && c != null && c.isShown()) {
                    int[] at = new int[2];
                    c.getLocationOnScreen(at);
                    float x = e.getRawX(), y = e.getRawY();
                    if (x < at[0] || y < at[1] || x >= at[0] + c.getWidth() || y >= at[1] + c.getHeight()) {
                        cancel();
                        return true;
                    }
                }
                return super.onTouchEvent(e);
            }
        };
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        dialog.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        dialog.setCanceledOnTouchOutside(true);
        ScrollView scroll = new ScrollView(a);
        scroll.setBackground(round(a, t.surface, Ui.R_LG));
        scroll.setClipToOutline(true);
        cardView[0] = scroll;
        LinearLayout card = new LinearLayout(a);
        card.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(a, 12);
        card.setPadding(pad, pad, pad, pad);
        scroll.addView(card);
        TextView head = label(a, title, t.ink, Ui.T_TITLE);
        head.setTypeface(Typeface.DEFAULT_BOLD);
        card.addView(head);
        if (picker != null) card.addView(picker);
        if (message != null) card.addView(label(a, message, t.ink2, Ui.T_BODY));
        for (int i = 0; i < choices.length; i++) {
            final int index = i;
            TextView row = label(a, choices[i], t.ink, Ui.T_BODY);
            boolean confirm = message != null || picker != null;   // a confirm card: the first choice is the action (filled), the rest ghost
            row.setMinHeight(dp(a, 40));
            row.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            row.setGravity(Gravity.CENTER);
            row.setTextColor(confirm ? (i == 0 ? (danger ? t.surface : t.accInk) : t.ink2) : t.ink);
            row.setBackground(new RippleDrawable(ColorStateList.valueOf(t.ripple),
                    confirm && i > 0 ? null : round(a, confirm ? (danger ? t.bad : t.acc) : t.surface2, Ui.R_SM), null));
            row.setOnClickListener(v -> {
                if (!dialog.isShowing()) return;
                dialog.dismiss();
                pick.onClick(dialog, index);
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
            lp.topMargin = dp(a, 6);
            card.addView(row, lp);
        }
        dialog.setContentView(scroll);
        return dialog;
    }

    static TextView hint(Context c, WindowManager wm, WindowManager.LayoutParams pet, String text) {
        PetBubble.Theme t = PetBubble.themeOf(c);
        TextView v = label(c, text, t.surface, Ui.T_SM);   // the toast: inverse, ink ground, surface text
        v.setBackground(round(c, t.ink, Ui.R_SM));
        int width = Math.min(dp(c, 260), c.getResources().getDisplayMetrics().widthPixels);
        WindowManager.LayoutParams lp = new WindowManager.LayoutParams(width, -2, pet.type,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN, PixelFormat.TRANSLUCENT);
        lp.alpha = 0.8f;
        lp.gravity = Gravity.TOP | Gravity.START;
        lp.x = Math.max(0, Math.min(pet.x + (pet.width - width) / 2, c.getResources().getDisplayMetrics().widthPixels - width));
        v.measure(android.view.View.MeasureSpec.makeMeasureSpec(width, android.view.View.MeasureSpec.EXACTLY), 0);
        int above = pet.y - v.getMeasuredHeight() - dp(c, 6);
        lp.y = above >= 0 ? above : pet.y + pet.height + dp(c, 6);
        try {
            wm.addView(v, lp);
        } catch (WindowManager.BadTokenException | SecurityException e) { return null; }
        return v;
    }
}
