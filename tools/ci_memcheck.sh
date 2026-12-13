#!/usr/bin/env bash
# Memory checks for the C code (memcheck.yml; HISTORY "C stays C"). Advisory: the jobs are continue-on-error
# and never part of a release. What each finds goes into the run's annotations, which can be read without a GitHub sign-in.
#
#   tools/ci_memcheck.sh sanitize        the tests that build with native gcc (the pet core's sims, notes, popup, picture
#                                        scan, handoff), built with AddressSanitizer and UBSan, then run; exit 1 on a finding
#   tools/ci_memcheck.sh analyze [CC]    every root *.c compiled once with GCC's -fanalyzer (default i686-w64-mingw32-gcc);
#                                        findings are listed, never fatal: the analyzer also reports what cannot happen
set -u
export LC_ALL=C   # ASCII quotes in GCC's messages

# One annotation: level (warning | notice), title, a file of lines (the first 25, 200 characters each).
note() {
  [ -s "$3" ] || return 0
  echo "::$1 title=$2::$(head -25 "$3" | cut -c1-200 | awk '{printf "%s%%0A", $0}')"
}

sanitize() {
  local san="-std=gnu11 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -I."
  export ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1
  bad=0

  build() {   # program, then its sources and libraries
    local out=$1; shift
    if ! gcc $san -o "$out" "$@" 2> "san_$out.build"; then
      bad=1; cat "san_$out.build"; note warning "Memory check: $out does not build" "san_$out.build"; return 1
    fi
  }
  run() {     # name, then the command
    local name=$1 code; shift
    "$@" > "san_$name.out" 2> "san_$name.err"; code=$?
    grep -E "ERROR: (Address|Leak)Sanitizer|SUMMARY: |runtime error:" "san_$name.err" | sort | uniq -c | sort -rn > "san_$name.found"
    if [ -s "san_$name.found" ] || [ $code -ne 0 ]; then
      bad=1; echo "exit code $code: $*" >> "san_$name.found"
      note warning "Memory check: $name" "san_$name.found"
      echo "== $name: exit $code"; head -150 "san_$name.err"
    else
      echo "ok  $name"
    fi
  }

  if build core_sim tools/core_sim.c tailmon_core.c -lz -lm; then
    run core_sim ./core_sim
    run core_sim_right ./core_sim --face-right
    run core_sim_touch ./core_sim --touch
    run core_sim_touch_right ./core_sim --touch --face-right
  fi
  build away_sim tools/away_sim.c tailmon_core.c -lz -lm && run away_sim ./away_sim
  build notes_core_test tools/notes_core_test.c -lm && run notes_core_test ./notes_core_test
  build popup_test tools/popup_test.c && run popup_test ./popup_test
  build visscan_test tools/visscan_test.c && run visscan_test ./visscan_test
  build handoff_test tools/handoff_test.c && run handoff_test ./handoff_test
  if build species_sim tools/species_sim.c tailmon_core.c -lz -lm; then
    while read -r species form _; do
      case "$species" in ""|"#"*) continue;; esac
      run "species_sim_$form" ./species_sim "$(dirname "$species")/pack/$form" --hours 3
    done < assets/species/packs.list
  fi
  return $bad
}

analyze() {
  local cc=${1:-i686-w64-mingw32-gcc} objs total
  objs=$(ls ./*.c | sed -e 's|^\./||' -e 's|\.c$|.o|')
  # The Makefile's own rule and flags, plus the analyzer. 40 minutes at most, so the list below is written even if one file runs away.
  # shellcheck disable=SC2086
  timeout 40m make -k -j"$(nproc)" CC="$cc" CFLAGS="-Wall -Wextra -O2 -std=gnu11 -fanalyzer" $objs > analyze.log 2>&1
  echo "make ended with $?" | tee analyze.end

  grep -E "warning: .*\[-Wanalyzer-[a-z-]+\]$" analyze.log | sort -u > analyze.found
  total=$(wc -l < analyze.found)
  sed -E 's/.*\[-Wanalyzer-([a-z-]+)\]$/\1/' analyze.found | sort | uniq -c | sort -rn > analyze.kinds
  grep -E "(error:|\*\*\*|Killed|internal compiler error)" analyze.log | sort -u > analyze.errors
  # The kinds that were real bugs here before (HISTORY: a8bbe25 double free, a69d3db NULL list), first.
  grep -E "\[-Wanalyzer-(double-free|use-after-free|free-of-non-heap|out-of-bounds|null-dereference|use-of-uninitialized-value|mismatching-deallocation)\]$" analyze.found > analyze.first

  note notice "Analyzer ($cc): $total findings, by kind" analyze.kinds
  note warning "Analyzer ($cc): free, bounds, NULL and uninitialized findings" analyze.first
  note warning "Analyzer ($cc): files that did not compile" analyze.errors
  [ "$total" = 0 ] && [ ! -s analyze.errors ] && echo "::notice title=Analyzer ($cc)::no findings ($(cat analyze.end))"

  echo "== by kind"; cat analyze.kinds
  echo "== all $total findings"; cat analyze.found
  echo "== errors"; cat analyze.errors
  return 0
}

case "${1:-}" in
  sanitize) sanitize ;;
  analyze)  analyze "${2:-}" ;;
  *) echo "usage: $0 sanitize | analyze [CC]" >&2; exit 2 ;;
esac
