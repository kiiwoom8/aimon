// scrollpick.h - pure rules for picking which scrollable area a redirected wheel
// or top/bottom jump aims at (uia.c scroll_area_answer, scroll_end_pick).
// No Windows headers, so tools/scrollpick_test.c compiles and runs on Linux CI too.
#ifndef SCROLLPICK_H
#define SCROLLPICK_H

#define SP_SIDE_REACH   64   // px a redirect may reach across the scroll axis
#define SP_DOMINANT_PCT 40   // % of window rect needed to redirect across panels
#define SP_INSET_MAX    24   // max px inset from target rect edges
#define SP_MIN_SIZE     16   // minimum usable rect width / height

typedef struct {
    int l, t, r, b;
} SpRect;

typedef struct {
    SpRect rc;
    int    vertical;
    int    horizontal;
} SpArea;

enum {
    SP_STAY_NONE     = 0,  // nothing to redirect to; wheel stays at pointer
    SP_STAY_INSIDE   = 1,  // pointer is already inside an area scrolling that way
    SP_STAY_SMALL    = 2,  // far area exists but covers < SP_DOMINANT_PCT% of window
    SP_PICK_NEAR     = 3,  // nearest area in line / <= SP_SIDE_REACH px beside (or pointer outside window)
    SP_PICK_DOMINANT = 4,  // largest area scrolling that way covering >= SP_DOMINANT_PCT% of window
    SP_PICK_CLIENT   = 5,  // no scrollable areas at all and pointer outside client rect -> client centre
    SP_PICK_FORCED   = 6   // the pointer's scroller does not move (autoalt.h T3): another one
};

typedef struct {
    int    redirect;   // 1 = redirect to (x, y) inside rc; 0 = keep wheel at pointer
    int    reason;     // SP_*
    int    index;      // index in areas[] for NEAR / DOMINANT / STAY_INSIDE, or -1
    int    x, y;       // picked target point (valid when redirect == 1)
    SpRect rc;         // picked area rect (valid when redirect == 1 or STAY_INSIDE)
} SpPick;

static inline int sp_rect_valid(SpRect r)
{
    return r.r > r.l && r.b > r.t;
}

static inline long long sp_rect_area(SpRect r)
{
    if (!sp_rect_valid(r))
        return 0;
    return (long long)(r.r - r.l) * (long long)(r.b - r.t);
}

static inline int sp_pt_in_rect(int x, int y, SpRect r)
{
    return x >= r.l && x < r.r && y >= r.t && y < r.b;
}

// How far r lies beside (px, py) across the scroll direction: 0 when it is
// directly above or below the pointer (left or right when scrolling sideways).
static inline int sp_side_gap(int px, int py, SpRect r, int vertical)
{
    int p  = vertical ? px : py;
    int lo = vertical ? r.l : r.t;
    int hi = vertical ? r.r : r.b;

    if (p < lo)
        return lo - p;
    if (p >= hi)
        return p - (hi - 1);
    return 0;
}

static inline long long sp_dist2(int px, int py, SpRect r)
{
    long long dx = 0, dy = 0;

    if (px < r.l)
        dx = (long long)r.l - px;
    else if (px >= r.r)
        dx = (long long)px - (r.r - 1);
    if (py < r.t)
        dy = (long long)r.t - py;
    else if (py >= r.b)
        dy = (long long)py - (r.b - 1);
    return dx * dx + dy * dy;
}

// The point in r nearest to (px, py), kept a little inside the edge so it lands
// on the scrolling area itself and not on its border or scroll bar.
static inline void sp_point_into_rect(int px, int py, SpRect r, int *ox, int *oy)
{
    int inset_x = (r.r - r.l) / 4;
    int inset_y = (r.b - r.t) / 4;
    int x = px, y = py;

    if (inset_x > SP_INSET_MAX)
        inset_x = SP_INSET_MAX;
    if (inset_y > SP_INSET_MAX)
        inset_y = SP_INSET_MAX;
    if (x < r.l + inset_x)
        x = r.l + inset_x;
    if (x > r.r - 1 - inset_x)
        x = r.r - 1 - inset_x;
    if (y < r.t + inset_y)
        y = r.t + inset_y;
    if (y > r.b - 1 - inset_y)
        y = r.b - 1 - inset_y;
    *ox = x;
    *oy = y;
}

static inline SpPick scrollpick_choose(const SpArea *areas, int count,
                                       int px, int py, int vertical,
                                       SpRect win, int has_win,
                                       SpRect client, int has_client)
{
    SpPick out = { 0, SP_STAY_NONE, -1, px, py, { 0, 0, 0, 0 } };
    long long win_area = (has_win && sp_rect_valid(win)) ? sp_rect_area(win) : 0;
    int over_window = win_area > 0 && sp_pt_in_rect(px, py, win);
    long long inside_area = -1;
    int inside_idx = -1;
    long long near_dist = -1;
    int near_idx = -1;
    long long big_area = -1;
    int big_idx = -1;
    int any_area = 0;
    int i;

    for (i = 0; i < count; ++i) {
        const SpArea *a = &areas[i];
        long long area;

        if (!sp_rect_valid(a->rc))
            continue;
        if (a->vertical || a->horizontal)
            any_area = 1;
        if (!(vertical ? a->vertical : a->horizontal))
            continue;
        area = sp_rect_area(a->rc);
        if (sp_pt_in_rect(px, py, a->rc)) {
            if (inside_area < 0 || area < inside_area) {
                inside_area = area;
                inside_idx = i;
            }
        } else {
            if (!over_window || sp_side_gap(px, py, a->rc, vertical) <= SP_SIDE_REACH) {
                long long d = sp_dist2(px, py, a->rc);
                if (near_dist < 0 || d < near_dist) {
                    near_dist = d;
                    near_idx = i;
                }
            }
            if (area > big_area) {
                big_area = area;
                big_idx = i;
            }
        }
    }

    // 1. Pointer is already inside an area scrolling that way -> stay at pointer.
    if (inside_idx >= 0) {
        out.redirect = 0;
        out.reason = SP_STAY_INSIDE;
        out.index = inside_idx;
        out.rc = areas[inside_idx].rc;
        return out;
    }

    // 2. Nearest area in line or <= SP_SIDE_REACH px beside (or pointer outside window).
    if (near_idx >= 0) {
        out.redirect = 1;
        out.reason = SP_PICK_NEAR;
        out.index = near_idx;
        out.rc = areas[near_idx].rc;
        sp_point_into_rect(px, py, out.rc, &out.x, &out.y);
        return out;
    }

    // 3. Largest area scrolling that way covering >= 40% of the window rect
    // (Chrome side panel -> page, Explorer details pane -> file list). Smaller
    // areas stay at the pointer (Teams: the pane under the pointer may scroll
    // without UIA saying so).
    if (big_idx >= 0) {
        if (win_area > 0 && big_area * 100 >= win_area * SP_DOMINANT_PCT) {
            out.redirect = 1;
            out.reason = SP_PICK_DOMINANT;
            out.index = big_idx;
            out.rc = areas[big_idx].rc;
            sp_point_into_rect(px, py, out.rc, &out.x, &out.y);
        } else {
            out.redirect = 0;
            out.reason = SP_STAY_SMALL;
        }
        return out;
    }

    // 4. No scrollable areas at all in the list and pointer outside client rect
    // (caption, border, or root came from foreground fallback) -> client centre.
    if (!any_area && has_client && sp_rect_valid(client) &&
        client.r - client.l >= SP_MIN_SIZE &&
        client.b - client.t >= SP_MIN_SIZE &&
        !sp_pt_in_rect(px, py, client)) {
        out.redirect = 1;
        out.reason = SP_PICK_CLIENT;
        out.index = -1;
        out.rc = client;
        out.x = client.l + (client.r - client.l) / 2;
        out.y = client.t + (client.b - client.t) / 2;
        return out;
    }

    return out;
}

// The scroller under the pointer does not move (autoalt.h T3): the nearest other area scrolling that way, whatever
// its size, ties to the larger. Areas holding the pointer are the dead one or around it and are left out; an area
// outside the window is not looked at. No other area: no redirect.
static inline SpPick scrollpick_choose_force(const SpArea *areas, int count,
                                             int px, int py, int vertical,
                                             SpRect win, int has_win)
{
    SpPick out = { 0, SP_STAY_NONE, -1, px, py, { 0, 0, 0, 0 } };
    long long best_dist = -1, best_area = -1;
    int i;

    for (i = 0; i < count; ++i) {
        const SpArea *a = &areas[i];
        long long dist, area;

        if (!sp_rect_valid(a->rc) || !(vertical ? a->vertical : a->horizontal) || sp_pt_in_rect(px, py, a->rc))
            continue;
        if (has_win && sp_rect_valid(win) &&
            (a->rc.r <= win.l || a->rc.l >= win.r || a->rc.b <= win.t || a->rc.t >= win.b))
            continue;
        dist = sp_dist2(px, py, a->rc);
        area = sp_rect_area(a->rc);
        if (best_dist < 0 || dist < best_dist || (dist == best_dist && area > best_area)) {
            best_dist = dist;
            best_area = area;
            out.index = i;
        }
    }
    if (out.index >= 0) {
        out.redirect = 1;
        out.reason = SP_PICK_FORCED;
        out.rc = areas[out.index].rc;
        sp_point_into_rect(px, py, out.rc, &out.x, &out.y);
    }
    return out;
}

// Guess: Win32 child-window scrollbar geometry heuristic, used only when UIA
// returns 0 scroll areas for a window (e.g. KakaoTalk's custom scrollbars).
// Returns a bitmask: 1 = vertical bar, 2 = horizontal bar, 0 = neither.
#define SP_BAR_MAX_96 40   // max scrollbar thickness in px at 96 DPI (guess)

static inline int sp_bar_max_px(int dpi)
{
    int d = dpi > 0 ? dpi : 96;
    int m = (SP_BAR_MAX_96 * d + 48) / 96;
    return m > 0 ? m : 1;
}

static inline int sp_bar_kind(SpRect parent, SpRect bar, int dpi)
{
    int pw, ph, bw, bh, lim;
    int kind = 0;

    if (!sp_rect_valid(parent) || !sp_rect_valid(bar))
        return 0;
    pw = parent.r - parent.l;
    ph = parent.b - parent.t;
    bw = bar.r - bar.l;
    bh = bar.b - bar.t;
    if (pw < SP_MIN_SIZE || ph < SP_MIN_SIZE)
        return 0;
    lim = sp_bar_max_px(dpi);
    if (bw <= lim && bh > bw && bh * 2 >= ph)
        kind |= 1;  // vertical
    if (bh <= lim && bw > bh && bw * 2 >= pw)
        kind |= 2;  // horizontal
    return kind;
}

// Reasoned (not tried on a real chat room): whether a Win32 standard scrollbar
// (GetScrollInfo SB_VERT/SB_HORZ) has content beyond one page to scroll right
// now. Positions span [min_pos, max_pos] inclusive, so a page of `page` items
// covers the whole range unless page <= max_pos - min_pos (page == 0 with a
// non-empty range counts as scrollable).
static inline int sp_range_scrolls(int min_pos, int max_pos, unsigned int page)
{
    long long span;

    if (max_pos <= min_pos)
        return 0;
    span = (long long)max_pos - (long long)min_pos;
    if (page == 0)
        return 1;
    return (long long)page <= span;
}

#endif
