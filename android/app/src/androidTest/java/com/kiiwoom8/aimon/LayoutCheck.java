package com.kiiwoom8.aimon;

import android.text.Layout;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/* Looks at a laid-out view tree for the three things that make a native sheet look broken (2026-12-12, "text overlap"): a text
   cut off ("..."), a text wider or taller than its box, and a view that leaves its parent or lies over its neighbour. It reads
   what the framework already measured, so the caller measures and lays the tree out first (the tests' layout()). Scrolling
   parents are allowed to hold children larger than themselves; an EditText scrolls its own text, so it is not read. */
final class LayoutCheck {
    private static final int SLACK = 2;   // px: rounding of dp, line spacing

    private LayoutCheck() {}

    static List<String> problems(View root) {
        List<String> out = new ArrayList<>();
        walk(root, "", out);
        return out;
    }

    private static String name(View v) {
        String s = v.getClass().getSimpleName();
        if (v instanceof TextView) {
            CharSequence t = ((TextView) v).getText();
            String x = t == null ? "" : t.toString().replace('\n', ' ');
            s += "\"" + (x.length() > 24 ? x.substring(0, 24) + "..." : x) + "\"";
        } else if (v.getContentDescription() != null) s += "(" + v.getContentDescription() + ")";
        return s;
    }

    private static void walk(View v, String path, List<String> out) {
        if (v.getVisibility() != View.VISIBLE) return;
        String at = path + "/" + name(v);
        if (v instanceof TextView && !(v instanceof EditText)) text((TextView) v, at, out);
        if (!(v instanceof ViewGroup)) return;
        ViewGroup g = (ViewGroup) v;
        boolean scrolls = g instanceof ScrollView || g instanceof HorizontalScrollView;
        boolean stacked = !(g instanceof android.widget.FrameLayout) && !(g instanceof android.widget.RelativeLayout);
        List<View> kids = new ArrayList<>();
        for (int i = 0; i < g.getChildCount(); i++) {
            View c = g.getChildAt(i);
            if (c.getVisibility() != View.VISIBLE) continue;
            kids.add(c);
            if (!scrolls && g.getWidth() > 0 && g.getHeight() > 0 && c.getWidth() > 0 && c.getHeight() > 0) {
                if (c.getLeft() < -SLACK || c.getTop() < -SLACK || c.getRight() > g.getWidth() + SLACK || c.getBottom() > g.getHeight() + SLACK) {
                    out.add(at + " is left by " + name(c) + " [" + c.getLeft() + "," + c.getTop() + "," + c.getRight() + "," + c.getBottom()
                            + " in " + g.getWidth() + "x" + g.getHeight() + "]");
                }
            }
            walk(c, at, out);
        }
        if (!stacked || scrolls) return;
        for (int i = 0; i < kids.size(); i++) {
            for (int j = i + 1; j < kids.size(); j++) {
                View a = kids.get(i), b = kids.get(j);
                int w = Math.min(a.getRight() + (int) a.getTranslationX(), b.getRight() + (int) b.getTranslationX())
                        - Math.max(a.getLeft() + (int) a.getTranslationX(), b.getLeft() + (int) b.getTranslationX());
                int h = Math.min(a.getBottom() + (int) a.getTranslationY(), b.getBottom() + (int) b.getTranslationY())
                        - Math.max(a.getTop() + (int) a.getTranslationY(), b.getTop() + (int) b.getTranslationY());
                if (w > SLACK && h > SLACK && a.getWidth() > 0 && b.getWidth() > 0 && a.getHeight() > 0 && b.getHeight() > 0) {
                    out.add(at + ": " + name(a) + " overlaps " + name(b) + " by " + w + "x" + h);
                }
            }
        }
    }

    private static void text(TextView v, String at, List<String> out) {
        Layout l = v.getLayout();
        CharSequence t = v.getText();
        if (l == null || t == null || t.length() == 0 || v.getWidth() <= 0) return;
        int room = v.getWidth() - v.getCompoundPaddingLeft() - v.getCompoundPaddingRight();
        int tall = v.getHeight() - v.getCompoundPaddingTop() - v.getCompoundPaddingBottom();
        for (int i = 0; i < l.getLineCount(); i++) {
            if (l.getEllipsisCount(i) > 0) {
                out.add(at + " is cut off (...) at line " + (i + 1));
                return;
            }
            if (l.getLineWidth(i) > room + SLACK) {
                out.add(at + " line " + (i + 1) + " is " + Math.round(l.getLineWidth(i)) + " px in a box of " + room);
                return;
            }
        }
        if (l.getHeight() > tall + SLACK) out.add(at + " is " + l.getHeight() + " px tall in a box of " + tall);
    }
}
