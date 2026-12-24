package com.kiiwoom8.aimon;

import android.content.Context;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.Calendar;
import java.util.List;
import java.util.Locale;
import java.util.TimeZone;

/* The 세계 시계 tab: this phone's time and the account's cities (up to 20, the same on the PC, the phone and the web page), each with
   its time, the day against here and the hours it is from here; 삭제 takes one off. The line at the foot searches the time zones by name
   ("tokyo", "서울", "pacific") and a tap on a result adds it. The server keeps IANA names (Asia/Tokyo); the name shown is the city
   part, the zone's own name in the phone's language is the second line. Draws and reports; the list is the account's (ClockState). */
final class ClockWorld extends ClockUi.Stack implements ClockSheet.Page {
    private static final int RESULTS = 8;
    private static final String[] REGIONS = {"Africa/", "America/", "Antarctica/", "Asia/", "Atlantic/", "Australia/", "Europe/", "Indian/", "Pacific/"};

    private final ClockSheet sheet;
    private final ClockSheet.Listener listener;
    private final ClockUi ui;
    private final LinearLayout rows;
    private ClockComposer composer;

    private List<String> cities;             // null = not read yet
    private boolean loadFailed;
    private String query = "";
    private final List<TextView> times = new ArrayList<>(), days = new ArrayList<>();
    private final List<String> zones = new ArrayList<>();
    private boolean ticking;
    private static List<String> all;

    ClockWorld(Context c, ClockSheet sheet, ClockSheet.Listener l) {
        super(c);
        this.sheet = sheet;
        listener = l;
        ui = sheet.ui();
        ClockUi.MaxScroll scroll = new ClockUi.MaxScroll(c);
        scroll.setOverScrollMode(View.OVER_SCROLL_IF_CONTENT_SCROLLS);
        rows = new LinearLayout(c);
        rows.setOrientation(LinearLayout.VERTICAL);
        rows.setPadding(0, ui.px(2), 0, ui.px(8));
        scroll.addView(rows, new android.widget.ScrollView.LayoutParams(android.widget.ScrollView.LayoutParams.MATCH_PARENT,
                android.widget.ScrollView.LayoutParams.WRAP_CONTENT));
        addView(scroll, ui.fill());
        flex = scroll;
        minFlex = ui.px(64);
        addView(ui.rule(), new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Math.max(1, ui.px(1))));
        composer = new ClockComposer(c, ui, Tx.t("CK_CITY_HINT"), InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS, 40, text -> {
            if (cities == null) return;
            List<String> found = search(text, cities, 1);   // the keyboard's send key takes the first result
            if (!found.isEmpty()) addCity(found.get(0));
        });
        composer.field().addTextChangedListener(new android.text.TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int n) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int n) {}
            @Override public void afterTextChanged(android.text.Editable s) {
                query = s.toString().trim();
                render();
            }
        });
        addView(composer, ui.fill());
        render();
    }

    /** the account's cities (null = not read yet) */
    void setCities(List<String> list) {
        loadFailed = false;
        cities = list == null ? null : new ArrayList<>(list);
        if (list != null) composer.clearProblem();
        render();
    }

    void loadFailed() {
        if (cities != null) return;
        loadFailed = true;
        render();
    }

    void failed(String why) { composer.problem(why); }

    @Override public void shown() { render(); }

    @Override public boolean back() {
        if (query.isEmpty()) return false;
        composer.field().setText("");   // the search closes first
        return true;
    }

    @Override public void picked(int minuteOfDay) {}

    @Override public void flush() {}

    /* ------------------------------------------------------------ names */

    /** "Asia/Ho_Chi_Minh" -> "Ho Chi Minh" */
    static String city(String zone) {
        int i = zone.lastIndexOf('/');
        return (i < 0 ? zone : zone.substring(i + 1)).replace('_', ' ');
    }

    /** the zone's own name in the phone's language ("한국 표준시") */
    static String zoneName(String zone) {
        TimeZone z = TimeZone.getTimeZone(zone);
        return z.getDisplayName(z.inDaylightTime(new java.util.Date()), TimeZone.LONG, Locale.getDefault());
    }

    /** "UTC+9", "UTC-3:30" */
    static String utc(TimeZone z, long at) {
        int m = z.getOffset(at) / 60000, a = Math.abs(m);
        return "UTC" + (m < 0 ? "-" : "+") + a / 60 + (a % 60 == 0 ? "" : String.format(Locale.ROOT, ":%02d", a % 60));
    }

    /** the zones the search may find: a city of a region (Asia/Tokyo) and UTC; the names Java keeps for old callers are left out */
    static synchronized List<String> available() {
        if (all == null) {
            all = new ArrayList<>();
            for (String id : TimeZone.getAvailableIDs()) {
                for (String r : REGIONS) if (id.startsWith(r) && id.indexOf('/', r.length()) < 0) { all.add(id); break; }
            }
            java.util.Collections.sort(all);
            all.add("UTC");
        }
        return all;
    }

    /** the zones whose city, id or own name holds what was typed, not yet in the list; the city's start first */
    static List<String> search(String query, List<String> have, int max) {
        String q = query.toLowerCase(Locale.ROOT).replace('_', ' ').trim();
        List<String> first = new ArrayList<>(), rest = new ArrayList<>();
        if (q.isEmpty()) return first;
        for (String id : available()) {
            if (have.contains(id)) continue;
            String name = city(id).toLowerCase(Locale.ROOT);
            if (name.startsWith(q)) first.add(id);
            else if (id.toLowerCase(Locale.ROOT).replace('_', ' ').contains(q) || zoneName(id).toLowerCase(Locale.ROOT).contains(q)) rest.add(id);
            if (first.size() >= max) break;
        }
        first.addAll(rest);
        return first.size() > max ? new ArrayList<>(first.subList(0, max)) : first;
    }

    /* ------------------------------------------------------------ drawing */

    private void render() {
        rows.removeAllViews();
        times.clear();
        days.clear();
        zones.clear();
        if (cities == null) {
            rows.addView(loadFailed ? ui.retry(Tx.t("CK_LOAD_FAIL"), () -> { loadFailed = false; render(); listener.reload(); })
                    : ui.message(Tx.t("CK_LOADING"), null));
            sheet.setCount(this, "");
            return;
        }
        if (!query.isEmpty()) {
            List<String> found = search(query, cities, RESULTS);
            if (found.isEmpty()) rows.addView(ui.message(Tx.t("CK_CITY_NONE"), null));
            for (String id : found) rows.addView(result(id));
            sheet.setCount(this, "");
            return;
        }
        String mine = TimeZone.getDefault().getID();
        rows.addView(row(mine, Tx.t("CK_THIS_PHONE"), false));
        for (String id : cities) rows.addView(row(id, city(id), true));
        if (cities.isEmpty()) {
            TextView hint = ui.note(Tx.t("CK_WORLD_HINT"), ui.t.ink3);
            hint.setPadding(ui.px(24), ui.px(12), ui.px(24), ui.px(12));
            rows.addView(hint);
        }
        sheet.setCount(this, cities.isEmpty() ? "" : Tx.t("CK_CITIES_N", cities.size()));
        paint();
        startTick();
    }

    private View row(String zone, String title, boolean removable) {
        Context c = getContext();
        PetBubble.Theme t = ui.t;
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(ui.px(20), ui.px(8), removable ? ui.px(4) : ui.px(20), ui.px(8));
        r.setMinimumHeight(ui.px(60));
        LinearLayout body = new LinearLayout(c);
        body.setOrientation(LinearLayout.VERTICAL);
        body.addView(ui.text(title, 16, t.ink, true));
        TextView day = ui.text("", 12.5f, t.ink3, false);
        day.setPadding(0, ui.px(3), 0, 0);
        body.addView(day);
        r.addView(body, ui.weight(1));
        TextView time = ui.text("", 24, t.ink, true);
        time.setFontFeatureSettings("tnum");
        r.addView(time);
        if (removable) {
            TextView x = ui.text(Tx.t("NT_DELETE"), 13, t.ink2, false);
            x.setPadding(ui.px(12), ui.px(12), ui.px(12), ui.px(12));
            x.setBackground(ui.ripple(0, 18));
            x.setContentDescription(Tx.t("NT_DELETE") + " " + title);
            x.setOnClickListener(v -> {
                List<String> next = new ArrayList<>(cities);
                next.remove(zone);
                listener.cities(next);
            });
            r.addView(x);
        }
        zones.add(zone);
        times.add(time);
        days.add(day);
        return r;
    }

    private View result(String id) {
        Context c = getContext();
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.VERTICAL);
        r.setPadding(ui.px(20), ui.px(10), ui.px(20), ui.px(10));
        r.setMinimumHeight(ui.px(56));
        r.setBackground(ui.ripple(0, 0));
        r.addView(ui.text(city(id), 16, ui.t.ink, true));
        TextView b = ui.text(zoneName(id) + " · " + utc(TimeZone.getTimeZone(id), System.currentTimeMillis()), 12.5f, ui.t.ink3, false);
        b.setPadding(0, ui.px(3), 0, 0);
        r.addView(b);
        r.setOnClickListener(v -> addCity(id));
        return r;
    }

    private void addCity(String id) {
        if (cities == null || cities.contains(id)) return;
        if (cities.size() >= ClockState.MAX_CITIES) { composer.problem(Tx.t("CK_CITIES_FULL", ClockState.MAX_CITIES)); return; }
        List<String> next = new ArrayList<>(cities);
        next.add(id);
        composer.field().setText("");
        listener.cities(next);
    }

    /* the clocks: one per row, set from the phone's clock (a time zone's time needs no server) */
    private void paint() {
        long now = System.currentTimeMillis();
        TimeZone here = TimeZone.getDefault();
        boolean h24 = android.text.format.DateFormat.is24HourFormat(getContext());
        for (int i = 0; i < zones.size(); i++) {
            TimeZone z = TimeZone.getTimeZone(zones.get(i));
            Calendar cal = Calendar.getInstance(z);
            cal.setTimeInMillis(now);
            int hh = cal.get(Calendar.HOUR_OF_DAY), mm = cal.get(Calendar.MINUTE);
            times.get(i).setText(h24 ? String.format(Locale.ROOT, "%02d:%02d", hh, mm)
                    : (hh < 12 ? Tx.t("CK_AM") : Tx.t("CK_PM")) + " " + (hh % 12 == 0 ? 12 : hh % 12) + String.format(Locale.ROOT, ":%02d", mm));
            Calendar mine = Calendar.getInstance(here);
            mine.setTimeInMillis(now);
            int dn = cal.get(Calendar.YEAR) * 1000 + cal.get(Calendar.DAY_OF_YEAR) - (mine.get(Calendar.YEAR) * 1000 + mine.get(Calendar.DAY_OF_YEAR));
            if (cal.get(Calendar.YEAR) != mine.get(Calendar.YEAR)) dn = cal.get(Calendar.YEAR) > mine.get(Calendar.YEAR) ? 1 : -1;
            String when = dn == 0 ? Tx.t("CK_TODAY") : dn > 0 ? Tx.t("CK_TOMORROW") : Tx.t("CK_YESTERDAY");
            int diff = (z.getOffset(now) - here.getOffset(now)) / 60000;
            String hours = diff == 0 ? "" : " · " + Tx.t("CK_HOURS_FROM", (diff > 0 ? "+" : "-") + hoursText(Math.abs(diff)));
            days.get(i).setText(when + " · " + utc(z, now) + hours);
        }
    }

    private static String hoursText(int minutes) {
        return minutes % 60 == 0 ? String.valueOf(minutes / 60) : String.format(Locale.ROOT, "%d:%02d", minutes / 60, minutes % 60);
    }

    private final Runnable tick = new Runnable() {
        @Override public void run() {
            ticking = false;
            paint();
            startTick();
        }
    };

    private void startTick() {
        if (ticking || zones.isEmpty() || !isAttachedToWindow()) return;
        ticking = true;
        postDelayed(tick, 60000 - System.currentTimeMillis() % 60000 + 50);   // on the minute
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        paint();
        startTick();
    }

    @Override protected void onDetachedFromWindow() {
        removeCallbacks(tick);
        ticking = false;
        super.onDetachedFromWindow();
    }
}
