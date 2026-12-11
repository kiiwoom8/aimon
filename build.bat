@echo off
rem build.bat - double-click to build Aimon.exe with 32-bit MinGW.
rem Extra arguments go to mingw32-make (e.g. "build.bat probe").
setlocal
cd /d "%~dp0"

where mingw32-make >nul 2>nul || where gcc >nul 2>nul || (
    if exist "C:\MinGW\bin\gcc.exe" set "PATH=C:\MinGW\bin;%PATH%"
)
where mingw32-make >nul 2>nul || where gcc >nul 2>nul || (
    if exist "C:\msys64\mingw32\bin\gcc.exe" set "PATH=C:\msys64\mingw32\bin;%PATH%"
)

where mingw32-make >nul 2>nul
if not errorlevel 1 (
    rem -j: the sources compile side by side (a cold build is 8 times faster than one by one)
    mingw32-make -j%NUMBER_OF_PROCESSORS% %*
    goto done
)

where gcc >nul 2>nul
if not errorlevel 1 (
    windres -O coff -i vim.rc -o vim.res.o
    if errorlevel 1 goto done
    gcc -Wall -Wextra -O2 -std=gnu11 -o Aimon.exe main.c config.c input.c hint.c tray.c uia.c snippet.c update.c shutdown.c touchpad.c zoom.c secretary.c secretary_motion.c tailmon_core.c zsync.c tailmon_presence.c aimon_net.c aimon_pair.c recorder.c aimon_packs.c aimon_widget.c aimon_report.c aimon_parcel.c aimon_handoff.c aimon_snap.c aimon_text.c aimon_aware.c aimon_notes.c aimon_cal.c aimon_calrem.c aimon_alarm.c aimon_alarm_owner.c aimon_alarm_ring.c aimon_alarm_guard.c aimon_alarm_sched.c aimon_clock.c aimon_web.c notice.c stuck.c zlinks.c snip.c vim.res.o -mwindows -lgdi32 -luser32 -lshell32 -ladvapi32 -lwtsapi32 -lwinmm -lole32 -loleaut32 -luuid -lcomdlg32 -lwininet -lgdiplus
    goto done
)

echo MinGW was not found. Install 32-bit MinGW (C:\MinGW) or MSYS2 (C:\msys64),
echo or download a ready-built Aimon.exe from:
echo   https://github.com/kiiwoom8/aimon-releases/releases/latest
set "RC=1"
goto finish

:done
set "RC=%ERRORLEVEL%"
if "%RC%"=="0" echo Build succeeded: Aimon.exe
if not "%RC%"=="0" echo Build failed.

:finish
if not defined CI pause
exit /b %RC%
