#ifndef AIMON_EMPTY_H
#define AIMON_EMPTY_H

/* The empty state of a list (docs/DESIGN.md "Empty state"): art 160 px tall (4:3) centred, 16 gap, a title in title-s / ink, 4 gap, one
   sm line in ink-2, centred in the empty area, 320 px wide at most; the art is dropped (the text stays) when the whole block does not fit with
   24 px above and below; no card, no border. The art is a PNG resource (RCDATA EMPTY_NOTES, EMPTY_ALARMS, EMPTY_CALENDAR, EMPTY_OFFLINE, 1.5x = 320x240) drawn
   scaled with its alpha; a build without the resource shows the text alone. Include after windows.h, objbase.h and gdiplus.h
   (and aimon_draw.h). */
enum { AE_NOTES, AE_ALARMS, AE_CALENDAR, AE_OFFLINE, AE_COUNT };

typedef struct {
    GpFont *title;       /* title-s, bold */
    GpFont *line;        /* sm */
    unsigned int ink;    /* the title */
    unsigned int ink2;   /* the line */
    double s;            /* px per design px (the panel's dpi and text size; 1.0 = 96 dpi) */
} AeStyle;

/* hint may be NULL. Returns TRUE when the art was drawn. */
BOOL aimon_draw_empty(GpGraphics *g, GpSolidFill *br, int which, const RECT *area, const AeStyle *st, const WCHAR *title, const WCHAR *hint);

/* For the preview tools only (they have no resources): every view gets assets/ui/pc/empty-*.png from the current folder, or, when
   that file is missing, a flat 320x240 translucent grey block (a stand-in for the room, never art). */
void aimon_empty_use_placeholders(void);

#endif
