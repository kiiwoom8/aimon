// aimon_cal.h - the 달력 tab of the notes panel (aimon_cal.c; docs/SERVER.md "달력"). The notes panel (aimon_notes.c) owns the window, the
// tabs and the keyboard focus; this pane is a child window that covers its body while the 달력 tab is on.
#ifndef AIMON_CAL_H
#define AIMON_CAL_H

#include "common.h"

// What the pane needs from the panel (copied; call cal_pane_style again when any of it changes: theme, dpi, text size).
typedef struct {
    SecretaryPalette pal;
    UINT dpi;
    double tsc;                       // text scale: 1.0 + 0.15 * the text size step
    WCHAR face[32];                   // the panel's font face ("Malgun Gothic" or "Segoe UI")
    HFONT edit_font;                  // the panel's EDIT font (not owned)
    BOOL motion;
    long long (*today)(void);         // the local day (days since 1970-01-01), the panel's own clock
    void (*tab_step)(int dir);        // Ctrl+Tab (+1) / Ctrl+Shift+Tab (-1), Ctrl+PageDown (+1) / PageUp (-1): another tab
    void (*close)(void);              // Esc on the grid: the panel closes
    void (*todo_done)(const char *id);   // the tick of a to-do shown on its day (the 할 일 list's own job)
} CalHost;

// A to-do with a time (k 0, due > 0, not done): shown on its day in the day list.
typedef struct { char id[16]; WCHAR text[208]; long long day; int minute; } CalTodo;

HWND cal_pane_create(HWND parent, const CalHost *host);        // hidden; NULL on failure
void cal_pane_style(HWND pane, const CalHost *host);           // theme, dpi, text size or font changed
void cal_pane_place(HWND pane, int x, int y, int w, int h);
void cal_pane_show(HWND pane, BOOL on);                        // on: shown, read again, focus on the grid; off: hidden, its editor closed
void cal_pane_todos(HWND pane, const CalTodo *todos, int n);   // the panel's open timed to-dos
int  cal_pane_targets(HWND pane, const RECT *monitor, ClickTarget *out, int room);   // click hints: the pane's buttons, days and rows
void cal_pane_goto(HWND pane, const char *day);                // the day (YYYY-MM-DD) is the selected one (a reminder card's 열기)
void cal_pane_feed(HWND pane, const char *answer);              // tools only: a canned calList answer read as if it had come
BOOL cal_pane_leave(HWND pane);                                // saves an open editor before the tab or the panel is left; FALSE: refused, stay
BOOL cal_pane_editing(HWND pane);                              // tools only: an event's editor is open
enum { CAL_SPOT_ROW, CAL_SPOT_SAVE, CAL_SPOT_NEXT };
BOOL cal_pane_spot(HWND pane, int what, int n, POINT *pt);     // tools only: the click point of the n-th event row, 저장 or ›; FALSE: not on the pane
void cal_pane_destroy(HWND pane);                              // the panel closes: a delete waiting for its 되돌리기 is sent now

#endif
