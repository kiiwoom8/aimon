#ifndef AIMON_DRAW_H
#define AIMON_DRAW_H

/* Include after windows.h, objbase.h and gdiplus.h. */
void aimon_draw_fillrr(GpGraphics *, GpSolidFill *, const RECT *, int, unsigned int);
void aimon_draw_strokerr(GpGraphics *, const RECT *, int, double, unsigned int);
void aimon_draw_drawtext(GpGraphics *, GpSolidFill *, GpFont *, GpStringFormat *, const WCHAR *, const RECT *, unsigned int);

#endif
