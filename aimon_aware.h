// aimon_aware.h - what is around her (aimon_aware.c): full-screen windows, screen sharing, the text caret, music, a busy
// CPU, finished downloads and the night's tint. The pet settings behind it: hide_fullscreen, dodge_caret, aware, night_tint.
#ifndef AIMON_AWARE_H
#define AIMON_AWARE_H

#include <windows.h>

// A poll thread (never the keyboard hook, never the UI thread) fills a few atomics; the pet's frame reads them.
void aware_start(void);                      // idempotent
void aware_stop(void);

// 전체 화면에서 숨기: a full-screen window covers the monitor `center` is on, or the system says a full-screen app, a
// presentation or Direct3D full screen is running, or a screen-sharing window is up (a heuristic).
BOOL aware_hide_wanted(const POINT *center);
// 커서 피하기: the text caret's rectangle in screen pixels, seen in the last second and a half
BOOL aware_caret(RECT *screen);
// 주변에 반응: sound is playing on the default output, the CPU has been above 85 % for 30 s
BOOL aware_music(void);
BOOL aware_tired(void);
// a finished download since the last call (the name and the full path); FALSE when there is none
BOOL aware_take_download(WCHAR *name, int name_cch, WCHAR *path, int path_cch);
void aware_open_download(void);              // Explorer shows the last finished download

// The pure parts (tools/aware_test.c)
// 밤에는 어둡게: 0..256 for a local time in minutes of the day; 21:00-06:00, fading in over the hour from 21:00, out over the hour to 06:00
int aware_night_level(int minutes);
// the factors (out of 256) for the red, green and blue channel at a night level 0..256 (darker, warmer)
void aware_night_factors(int level, int *r, int *g, int *b);
// she stands in the caret's zone: the shift of her box that clears it (nearest side, inside the work area), FALSE if she is clear
// or there is no room
BOOL aware_dodge_target(const RECT *box, const RECT *caret, int zone, const RECT *work, int margin, POINT *shift);
// a file name that counts as a finished download (not .crdownload, .part, .tmp ...)
BOOL aware_download_name_ok(const WCHAR *name);
// the CPU rule: feed the load in percent and the time; TRUE while she should look tired
typedef struct { DWORD above_since, below_since; BOOL tired; } AwareCpu;
BOOL aware_cpu_step(AwareCpu *s, int percent, DWORD now);
// a window that means a screen is being shared: class name, title and size against the built-in rules and `extra`
// (`class:Name|title:text|...`, config.c secretary_share)
BOOL aware_share_window(const WCHAR *cls, const WCHAR *title, int width, int height, const WCHAR *extra);

// 배고픔: whoami says she has not eaten for a day (secretary.c; mood only)
void secretary_set_hungry(BOOL hungry);

#endif
