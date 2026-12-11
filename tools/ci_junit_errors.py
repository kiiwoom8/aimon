"""Android CI, on an emulator test failure: each failed test and the app's crash as a GitHub annotation.

The job's log can be read only when signed in, but a check run's annotations are public (the REST API serves them with no
token), so an agent without GitHub access still sees which test failed and why (2026-12-08: a NoteSheetTest run failed
and nothing said why). GitHub keeps 10 error annotations a step: the failures come first, then the first crash.
    python3 tools/ci_junit_errors.py <androidTest-results folder> [logcat file]
"""
import glob
import os
import sys
import xml.etree.ElementTree as ET


def one_line(text, limit=900):
    lines = [l.strip() for l in (text or '').strip().splitlines() if l.strip()]
    return ' | '.join(lines[:4])[:limit].replace('%', '%25').replace('\r', '').replace('\n', ' ')


def main():
    folder = sys.argv[1] if len(sys.argv) > 1 else '.'
    print()   # the step printed the JUnit XML cut at 6000 bytes, with no line end: a command counts only at a line's start
    shown = 0
    for path in sorted(glob.glob(os.path.join(folder, '**', '*.xml'), recursive=True)):
        try:
            root = ET.parse(path).getroot()
        except (ET.ParseError, OSError):
            continue
        for case in root.iter('testcase'):
            for bad in case.findall('failure') + case.findall('error'):
                name = case.get('classname', '').split('.')[-1] + '.' + case.get('name', '')
                why = one_line(bad.get('message') or bad.text)   # empty when the emulator died mid-test, and GitHub drops an empty annotation
                print('::error title=%s::%s' % (name, why or 'no message: the app or the emulator died during this test'))
                shown += 1
    if len(sys.argv) > 2 and os.path.exists(sys.argv[2]):
        with open(sys.argv[2], encoding='utf-8', errors='replace') as f:
            log = f.read().splitlines()
        for i, line in enumerate(log):
            if 'FATAL EXCEPTION' in line:
                crash = [l.split(': ', 1)[-1] for l in log[i + 1:i + 8]]
                print('::error title=App crash::%s' % one_line('\n'.join(crash)))
                shown += 1
                break
    if not shown and len(sys.argv) > 2 and os.path.exists(sys.argv[2]):   # what the test runner said last
        said = [l for l in log if 'TestRunner' in l or 'kiiwoom8' in l and (' E ' in l or ' W ' in l)][-40:]
        for i in range(0, len(said), 4):
            if i < 32:
                print('::error title=Emulator log::%s' % one_line('\n'.join(said[i:i + 4])))
    if not shown:
        print('::error title=Emulator tests::no failed test in the JUnit results and no crash in the logcat (the emulator '
              'or the runner may have died: see the job log)')


if __name__ == '__main__':
    main()
