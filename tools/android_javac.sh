#!/bin/bash
# Compile-check the phone's Java on a PC without the Android SDK (HISTORY section 4 rows 173 and 259: javac errors that
# only CI could see). Downloads once into %LOCALAPPDATA%/aimon-javac: a JDK 17 (Adoptium), android.jar of API 34 and
# androidx.core's classes; then runs javac over android/app/src/main/java with stub R and BuildConfig classes made from
# the names the sources use. It checks names and types only: no resources, no manifest, no tests (CI does those).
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
SRC="$ROOT/android/app/src/main/java"
rm -rf stub out && mkdir -p stub/com/kiiwoom8/aimon out
{
  echo "package com.kiiwoom8.aimon; public final class R {"
  grep -rhoE "\bR\.[a-z]+\.[A-Za-z0-9_]+" "$SRC" | grep -v "android\.R\." | sort -u | awk -F. '
    { names[$2] = names[$2] " " $3 }
    END { for (k in names) { printf "  public static final class %s {", k; n = split(names[k], a, " ");
          for (i = 1; i <= n; i++) printf " public static final int %s = %d;", a[i], i; print " }" } }'
  echo "}"
} > stub/com/kiiwoom8/aimon/R.java
echo "package com.kiiwoom8.aimon; public final class BuildConfig { public static final boolean SELF_UPDATE = Boolean.parseBoolean(\"true\"); public static final boolean DEBUG = false; }" > stub/com/kiiwoom8/aimon/BuildConfig.java
find "$SRC" stub -name "*.java" > sources.txt
if jdk/bin/javac -nowarn -proc:none -encoding UTF-8 --release 17 -Xlint:-options -cp "android.jar;core.jar" -d out @sources.txt 2> javac.log; then
  echo "javac: PASS ($(grep -c . sources.txt) files)"
else
  grep -v "^Note:" javac.log | sed "s#$(cygpath -m "$SRC" 2>/dev/null || echo "$SRC")/##g"
  echo "javac: FAIL"
  exit 1
fi
