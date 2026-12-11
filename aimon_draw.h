#ifndef AIMON_DRAW_H
#define AIMON_DRAW_H

/* Include after windows.h, objbase.h and gdiplus.h. */
void aimon_draw_fillrr(GpGraphics *, GpSolidFill *, const RECT *, int, unsigned int);
void aimon_draw_strokerr(GpGraphics *, const RECT *, int, double, unsigned int);
void aimon_draw_drawtext(GpGraphics *, GpSolidFill *, GpFont *, GpStringFormat *, const WCHAR *, const RECT *, unsigned int);

/* Google's own icons (as they are, never redrawn or recoloured; embedded in aimon_google_icons.h) and the Aimon mark.
   `col` and `eyes` are only for AI_MARK (the face and the eyes). Drawn smoothly into dst. */
enum { AI_G = 0, AI_KEEP, AI_CAL, AI_MARK };
void aimon_draw_icon(GpGraphics *, GpSolidFill *, int which, const RECT *dst, unsigned int col, unsigned int eyes);

/* Layout check for the tools (Kim 2026-12-12: "no text may overlap or spill out of its box"). While on, every aimon_draw_drawtext
   records its box and where the text really lands (measured with the same font and format); aimon_draw_trace_problems then lists
   a label of ours wider or taller than its box and two texts whose areas meet. The window is painted once, between on and the call.
   `why` gets one UTF-8 line per problem (up to cap bytes); the answer is the number of problems. */
void aimon_draw_trace(BOOL on);
void aimon_draw_surface(void);   /* a window starts painting (right after its GdipCreateFromHDC): texts of another paint never meet these */
int aimon_draw_trace_problems(char *why, int cap);

#endif
