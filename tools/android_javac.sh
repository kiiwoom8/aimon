#!/bin/bash
# Compile-check the phone's Java on a PC without the Android SDK (HISTORY section 4 rows 173 and 259: javac errors that
# only CI could see). Downloads once into %LOCALAPPDATA%/aimon-javac: a JDK 17 (Adoptium), android.jar of API 34 and
# androidx.core's classes; then runs javac over android/app/src/main/java with stub R and BuildConfig classes made from
# the names the sources use, then over the emulator tests (android/app/src/androidTest, against junit and androidx.test:
# 2026-12-08, a NoteSheet.Listener method the test's stub lacked failed only on CI). It checks names and types only: no
# resources, no manifest, and it runs no test (CI does those). The downloads are shared; each run compiles in its own
# folder (run-<pid>, removed at exit), so sessions checking different worktrees at once do not wipe each other's classes.
#   bash tools/android_javac.sh          -> "javac: PASS" or the compiler's errors
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ROOT="$(cygpath -m "$ROOT" 2>/dev/null || echo "$ROOT")"   # javac is a Windows program: C:/..., not Git Bash's /c/...
CACHE="${LOCALAPPDATA:-$HOME/.cache}/aimon-javac"
CACHE="$(cygpath -m "$CACHE" 2>/dev/null || echo "$CACHE")"
mkdir -p "$CACHE"
cd "$CACHE"
if [ ! -x jdk/bin/javac ] && [ ! -x jdk/bin/javac.exe ]; then
  echo "downloading JDK 17..."
  curl -fsSL -o jdk.zip "https://api.adoptium.net/v3/binary/latest/17/ga/windows/x64/jdk/hotspot/normal/eclipse"
  rm -rf jdk jdk-tmp && mkdir jdk-tmp && (cd jdk-tmp && unzip -q ../jdk.zip) && mv jdk-tmp/* jdk && rmdir jdk-tmp && rm jdk.zip
fi
if [ ! -f android.jar ]; then
  echo "downloading android.jar (API 34)..."
  curl -fsSL -o platform.zip "https://dl.google.com/android/repository/platform-34-ext7_r03.zip"
  unzip -q -o -j platform.zip "*/android.jar" -d . && rm platform.zip
fi
if [ ! -f core.jar ]; then
  echo "downloading androidx.core 1.13.1..."
  curl -fsSL -o core.aar "https://dl.google.com/dl/android/maven2/androidx/core/core/1.13.1/core-1.13.1.aar"
  unzip -q -o -j core.aar classes.jar -d . && mv classes.jar core.jar && rm core.aar
fi
# the emulator tests' libraries (android/app/build.gradle.kts androidTestImplementation, and junit under them)
aar() {   # aar <name> <maven path>: its classes.jar as <name>.jar
  if [ ! -f "$1.jar" ]; then
    echo "downloading $2..."
    curl -fsSL -o "$1.aar" "https://dl.google.com/dl/android/maven2/$2"
    unzip -q -o -j "$1.aar" classes.jar -d . && mv classes.jar "$1.jar" && rm "$1.aar"
  fi
}
aar test-ext androidx/test/ext/junit/1.2.1/junit-1.2.1.aar
aar test-monitor androidx/test/monitor/1.7.2/monitor-1.7.2.aar
aar uiautomator androidx/test/uiautomator/uiautomator/2.3.0/uiautomator-2.3.0.aar
[ -f junit.jar ] || { echo "downloading junit 4.13.2..."; curl -fsSL -o junit.jar "https://repo1.maven.org/maven2/junit/junit/4.13.2/junit-4.13.2.jar"; }
[ -f hamcrest.jar ] || curl -fsSL -o hamcrest.jar "https://repo1.maven.org/maven2/org/hamcrest/hamcrest-core/1.3/hamcrest-core-1.3.jar"
SRC="$ROOT/android/app/src/main/java"
W="run-$$"
trap 'rm -rf "$CACHE/$W"' EXIT
rm -rf "$W" && mkdir -p "$W/stub/com/kiiwoom8/aimon" "$W/out" "$W/out-test"
{
  echo "package com.kiiwoom8.aimon; public final class R {"
  grep -rhoE "\bR\.[a-z]+\.[A-Za-z0-9_]+" "$SRC" | grep -v "android\.R\." | sort -u | awk -F. '
    { names[$2] = names[$2] " " $3 }
    END { for (k in names) { printf "  public static final class %s {", k; n = split(names[k], a, " ");
          for (i = 1; i <= n; i++) printf " public static final int %s = %d;", a[i], i; print " }" } }'
  echo "}"
} > "$W/stub/com/kiiwoom8/aimon/R.java"
echo "package com.kiiwoom8.aimon; public final class BuildConfig { public static final boolean SELF_UPDATE = Boolean.parseBoolean(\"true\"); public static final boolean PAGE_ACCESS = Boolean.parseBoolean(\"true\"); public static final boolean DEBUG = false; }" > "$W/stub/com/kiiwoom8/aimon/BuildConfig.java"
find "$SRC" "$W/stub" -name "*.java" > "$W/sources.txt"
if ! jdk/bin/javac -nowarn -proc:none -encoding UTF-8 --release 17 -Xlint:-options -cp "android.jar;core.jar" -d "$W/out" "@$W/sources.txt" 2> "$W/javac.log"; then
  grep -v "^Note:" "$W/javac.log" | sed "s#$(cygpath -m "$SRC" 2>/dev/null || echo "$SRC")/##g"
  echo "javac: FAIL"
  exit 1
fi
TEST="$ROOT/android/app/src/androidTest/java"
find "$TEST" "$ROOT/android/app/src/debug/java" -name "*.java" > "$W/tests.txt"   # the tests run on the debug build
if ! jdk/bin/javac -nowarn -proc:none -encoding UTF-8 --release 17 -Xlint:-options \
    -cp "$W/out;android.jar;core.jar;junit.jar;hamcrest.jar;test-ext.jar;test-monitor.jar;uiautomator.jar" -d "$W/out-test" "@$W/tests.txt" 2> "$W/javac.log"; then
  grep -v "^Note:" "$W/javac.log" | sed "s#$(cygpath -m "$TEST" 2>/dev/null || echo "$TEST")/##g"
  echo "javac: FAIL (the emulator tests)"
  exit 1
fi
echo "javac: PASS ($(grep -c . "$W/sources.txt") files, $(grep -c . "$W/tests.txt") tests)"
# bash tools/android_javac.sh --run-quiet: the JVM tests of the alarm's quiet changes (AlarmQuietTest: Alarms.quietView on JSON,
# no device) and of the alarms' trail (AlarmTraceTest: a made clock and a file of its own). org.json is fetched once (the phone's own org.json is a stub on a PC; this one is the real library).
if [ "${1:-}" = "--run-quiet" ]; then
  [ -f orgjson.jar ] || curl -fsSL -o orgjson.jar "https://repo1.maven.org/maven2/org/json/json/20240303/json-20240303.jar"
  # Alarms' static MAIN handler is the only Android object the quiet changes' static setup touches: a no-op Handler and Looper
  # stand in for it here (this run's classes only, never the app's)
  mkdir -p "$W/stub-android/android/os" "$W/out-stub"
  printf '%s\n' 'package android.os; public class Handler { public Handler(Looper l) {} public boolean post(Runnable r) { return true; } }' > "$W/stub-android/android/os/Handler.java"
  printf '%s\n' 'package android.os; public final class Looper { public static Looper getMainLooper() { return null; } }' > "$W/stub-android/android/os/Looper.java"
  jdk/bin/javac -nowarn -encoding UTF-8 --release 17 -d "$W/out-stub" "$W/stub-android/android/os/Handler.java" "$W/stub-android/android/os/Looper.java" \
    && jdk/bin/java -cp "$W/out-stub;$W/out-test;$W/out;orgjson.jar;android.jar;junit.jar;hamcrest.jar" org.junit.runner.JUnitCore com.kiiwoom8.aimon.AlarmQuietTest com.kiiwoom8.aimon.AlarmTraceTest
fi
