package com.kiiwoom8.aimon;

import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/* The Keep-like parts of a note that need no screen (docs/ANDROID.md "메모", the contract of docs/SERVER.md "메모"): the twelve colours,
   the checklist lines and the #labels live in the note's text and `c`, so the PC, the web page and the phone read them the same
   way. Pure Java (no Android class), so a plain JVM can run it. */
final class NoteStyle {
    private NoteStyle() {}

    static final int COLORS = 12;

    /* Keep's own colours (index: 0 none, 1 coral, 2 peach, 3 sand, 4 mint, 5 sage, 6 fog, 7 storm, 8 dusk, 9 blossom, 10 clay,
       11 chalk), light and dark */
    private static final int[] LIGHT = {0, 0xfffaafa8, 0xfff39f76, 0xfffff8b8, 0xffe2f6d3, 0xffb4ddd3, 0xffd4e4ed, 0xffaeccdc,
            0xffd3bfdb, 0xfff6e2dd, 0xffe9e3d4, 0xffefeff1};
    private static final int[] DARK = {0, 0xff77172e, 0xff692b17, 0xff7c4a03, 0xff264d3b, 0xff0c625d, 0xff256377, 0xff284255,
            0xff472e5b, 0xff6c394f, 0xff4b443a, 0xff232427};
    static final int INK_ON_LIGHT = 0xff202124, INK_ON_DARK = 0xffe8eaed;

    /** the fill of colour `c` (0 = none: 0), for a light or a dark sheet */
    static int fill(int c, boolean dark) {
        return c <= 0 || c >= COLORS ? 0 : (dark ? DARK : LIGHT)[c];
    }

    /** a coloured note's row or field: its colour (the deep table) mixed 12 % (light) / 18 % (dark) into the sheet's `surface`; the text
     *  stays ink (docs/DESIGN.md "Colour card"). The full colour shows only in the picker dot (`fill`). 0 = no colour */
    static int tint(int c, boolean dark, int surface) {
        return c <= 0 || c >= COLORS ? 0 : mix(DARK[c], surface, dark ? 18 : 12);
    }

    /** the text colour on a fill: dark ink on a light fill, light ink on a dark one, whichever reads better (contrast >= 4.5 for
     *  every colour of both tables) */
    static int inkOn(int fill) {
        return contrast(INK_ON_LIGHT, fill) >= contrast(INK_ON_DARK, fill) ? INK_ON_LIGHT : INK_ON_DARK;
    }

    /** `ink` toned down toward `fill` (a caption) as far as it still reads at 4.5 : 1 */
    static int mute(int ink, int fill) {
        for (int pct = 70; pct <= 100; pct += 5) {
            int m = mix(ink, fill, pct);
            if (contrast(m, fill) >= 4.5) return m;
        }
        return ink;
    }

    /** `accent` as a text colour on `fill` when it reads (4.5 : 1), else `ink` */
    static int accentOn(int accent, int fill, int ink) {
        return contrast(accent, fill) >= 4.5 ? accent : ink;
    }

    /** pct % of a, the rest of b (both opaque) */
    static int mix(int a, int b, int pct) {
        int r = 0xff000000;
        for (int sh = 16; sh >= 0; sh -= 8) {
            int x = (a >> sh) & 255, y = (b >> sh) & 255;
            r |= ((x * pct + y * (100 - pct)) / 100) << sh;
        }
        return r;
    }

    static double luminance(int c) {
        double[] v = new double[3];
        for (int i = 0; i < 3; i++) {
            double x = ((c >> (16 - 8 * i)) & 255) / 255.0;
            v[i] = x <= 0.03928 ? x / 12.92 : Math.pow((x + 0.055) / 1.055, 2.4);
        }
        return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2];
    }

    static double contrast(int a, int b) {
        double x = luminance(a), y = luminance(b);
        return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05);
    }

    /* ------------------------------------------------------------ checklist lines */

    private static final Pattern CHECK = Pattern.compile("^(\\s*)\\[( |x|X)\\] (.*)$");

    /** a line `[ ] text` / `[x] text` (the pattern of the contract: `^\s*\[( |x|X)\] (.*)$`) */
    static boolean isCheck(String line) {
        return CHECK.matcher(line).matches();
    }

    static boolean checked(String line) {
        Matcher m = CHECK.matcher(line);
        return m.matches() && !m.group(2).equals(" ");
    }

    /** the words of a checklist line, without its `[ ] ` */
    static String checkText(String line) {
        Matcher m = CHECK.matcher(line);
        return m.matches() ? m.group(3) : line;
    }

    /** `text` with the checklist line number `index` (0-based among all lines) ticked or unticked; the text itself when that line is not one */
    static String toggleLine(String text, int index) {
        String[] lines = text.split("\n", -1);
        if (index < 0 || index >= lines.length) return text;
        Matcher m = CHECK.matcher(lines[index]);
        if (!m.matches()) return text;
        lines[index] = m.group(1) + (m.group(2).equals(" ") ? "[x] " : "[ ] ") + m.group(3);
        return String.join("\n", lines);
    }

    /** {done, all} of the checklist lines of a text */
    static int[] progress(String text) {
        int done = 0, all = 0;
        for (String l : text.split("\n", -1)) {
            Matcher m = CHECK.matcher(l);
            if (!m.matches()) continue;
            all++;
            if (!m.group(2).equals(" ")) done++;
        }
        return new int[]{done, all};
    }

    /** the result of a text edit: the new text and the selection */
    static final class Edit {
        final String text;
        final int start, end;
        Edit(String text, int start, int end) { this.text = text; this.start = start; this.end = end; }
    }

    /** The composer's checklist button: `[ ] ` at the start of the line of the caret, or of every selected line; when every one of
     *  those lines already is a checklist line it takes the `[ ] ` off (a ticked `[x] ` too). */
    static Edit toggleChecklist(String text, int selStart, int selEnd) {
        int a = Math.max(0, Math.min(selStart, selEnd)), b = Math.min(text.length(), Math.max(selStart, selEnd));
        int from = text.lastIndexOf('\n', Math.max(0, a) - 1) + 1;
        if (a == 0) from = 0;
        int to = b;
        int nl = b > a && b > 0 && text.charAt(b - 1) == '\n' ? b - 1 : b;   // a selection that ends at a line's end does not take the next line
        int lineEnd = text.indexOf('\n', nl);
        to = lineEnd < 0 ? text.length() : lineEnd;
        String block = text.substring(from, to);
        String[] lines = block.split("\n", -1);
        boolean allCheck = true;
        for (String l : lines) if (!isCheck(l)) allCheck = false;
        StringBuilder sb = new StringBuilder();
        int delta = 0, firstDelta = 0;
        for (int i = 0; i < lines.length; i++) {
            String l = lines[i], out;
            if (allCheck) {
                Matcher m = CHECK.matcher(l);
                out = m.matches() ? m.group(1) + m.group(3) : l;
            } else out = isCheck(l) ? l : "[ ] " + l;
            if (i == 0) firstDelta = out.length() - l.length();
            delta += out.length() - l.length();
            if (i > 0) sb.append('\n');
            sb.append(out);
        }
        String res = text.substring(0, from) + sb + text.substring(to);
        int ns = Math.max(from, a + firstDelta), ne = Math.max(ns, b + delta);
        return new Edit(res, Math.min(ns, res.length()), Math.min(ne, res.length()));
    }

    /** Enter was pressed and `text` now holds the new line at `caret` (the character before it is the newline): on a checklist
     *  line the next line starts with `[ ] `; on an empty one the list ends (its `[ ] ` and the new line go). null = nothing to do. */
    static Edit afterEnter(String text, int caret) {
        if (caret < 1 || caret > text.length() || text.charAt(caret - 1) != '\n') return null;
        int start = text.lastIndexOf('\n', caret - 2) + 1;
        String prev = text.substring(start, caret - 1);
        Matcher m = CHECK.matcher(prev);
        if (!m.matches()) return null;
        if (m.group(3).trim().isEmpty()) {   // an empty checklist line: Enter ends the list
            String res = text.substring(0, start) + text.substring(caret);
            return new Edit(res, start, start);
        }
        String add = m.group(1) + "[ ] ";
        String res = text.substring(0, caret) + add + text.substring(caret);
        return new Edit(res, caret + add.length(), caret + add.length());
    }

    /* ------------------------------------------------------------ labels */

    private static final Pattern LABEL = Pattern.compile("(^|\\s)#([\\p{L}\\p{N}_-]{1,30})");

    /** the `#word` spans of a text as {start, end} (the # included, the space before it not); a word of digits only is no label */
    static List<int[]> labelSpans(String text) {
        List<int[]> out = new ArrayList<>();
        Matcher m = LABEL.matcher(text);
        while (m.find()) {
            if (m.group(2).matches("\\p{N}+")) continue;
            out.add(new int[]{m.start(2) - 1, m.end(2)});
        }
        return out;
    }

    /** the labels of a text, as written, once each (a label is the same in any letter case) */
    static List<String> labels(String text) {
        List<String> out = new ArrayList<>();
        for (int[] s : labelSpans(text)) {
            String w = text.substring(s[0] + 1, s[1]);
            boolean have = false;
            for (String o : out) if (o.equalsIgnoreCase(w)) have = true;
            if (!have) out.add(w);
        }
        return out;
    }

    static boolean hasLabel(String text, String label) {
        for (String w : labels(text)) if (w.equalsIgnoreCase(label)) return true;
        return false;
    }
}
