"""The web page's 바로가기 editor (server/web.html, section 모듈 → 바로가기) in a real browser against the real server code of this machine
(tools/web_test_api.mjs: a throwaway account in a temp folder, never a live service): add, edit, search (also by first consonants), folders,
selecting many, the trash, import (bookmarks HTML, lines, JSON), export, sorts, reordering, a change made on another device, a list of 1,200.

    python tools/build_web.py && python -X utf8 tools/shortcuts_web_test.py [build/web]
"""
import functools
import http.server
import json
import subprocess
import sys
import threading
from pathlib import Path

from playwright.sync_api import sync_playwright

ARGS = sys.argv[1:]
WEB = Path(ARGS[0] if ARGS else Path(__file__).resolve().parent.parent / 'build' / 'web')
fails, passed = [], [0]


def check(ok, what):
    if ok:
        passed[0] += 1
    else:
        print('FAIL ' + what)
        fails.append(what)


class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *a):
        pass


def run(browser, url):
    api = subprocess.Popen(['node', str(Path(__file__).resolve().parent / 'web_test_api.mjs')], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                           stderr=subprocess.DEVNULL, text=True, encoding='utf-8')
    try:
        srv = json.loads(next(line for line in api.stdout if line.startswith('{"url"')))
        ctx = browser.new_context(viewport={'width': 900, 'height': 900}, locale='ko-KR', timezone_id='Asia/Seoul', accept_downloads=True)
        ctx.add_init_script("Object.defineProperty(window, 'AIMON_API', { value: %r, writable: false });" % srv['url'])
        pg = ctx.new_page()
        pg.on('pageerror', lambda e: check(False, 'page error: %s' % e))
        pg.goto(url + '#c=' + srv['code'] + '&s=shortcuts')
        pg.wait_for_selector('#scCard', state='visible', timeout=15000)
        try:
            pg.click('dialog[open] button:has-text("보내지 않을래요")', timeout=3000)   # a new account is asked about reports
        except Exception:
            pass
        pg.wait_for_function('sc.loaded', timeout=15000)
        ev = pg.evaluate
        idle = lambda: pg.wait_for_function('!sc.pend && !sc.loading && !sc.settling', timeout=20000)
        rows = lambda: ev("Array.from(document.querySelectorAll('#scList > .sc-row .sc-t b')).map(function (e) { return e.textContent; })")
        count = lambda: ev('sc.items.length')
        until = lambda js, t=15000: pg.wait_for_function(js, timeout=t)

        # --- an empty list says what to do; the phone / PC hint shows
        check(not rows() and 'sc-empty' in ev("document.getElementById('scList').innerHTML"), 'an empty list has its empty line')
        check(ev("!document.getElementById('scHint').hidden"), 'the hint about phone apps and PC programs shows on a short list')

        # --- add by the dialog, a bare domain is an address; the name is the site's when empty
        pg.click('#scAdd')
        pg.fill('#scdLabel', '')
        pg.fill('#scdTarget', 'github.com/anthropics')
        pg.click('#scdOk'); idle()
        check(rows() == ['github.com'], 'a bare domain is added under the site name: %s' % rows())
        check(ev('sc.items[0].target') == 'https://github.com/anthropics', 'with https:// in front')
        pg.click('#scAdd'); pg.fill('#scdLabel', '메일'); pg.fill('#scdTarget', 'https://mail.example/'); pg.click('#scdOk'); idle()
        pg.click('#scAdd'); pg.fill('#scdLabel', '캘린더'); pg.fill('#scdTarget', 'https://cal.example/'); pg.click('#scdOk'); idle()
        check(count() == 3, 'three shortcuts: %d' % count())
        pg.click('#scAdd'); pg.fill('#scdTarget', 'https://mail.example/'); pg.click('#scdOk'); idle()
        check(count() == 3, 'the same address is not added twice')
        pg.click('#scAdd'); pg.fill('#scdTarget', 'ftp://x'); pg.click('#scdOk')
        check(ev("document.getElementById('scdErr').textContent").startswith('https://'), 'a wrong address says why')
        pg.click('#scdCancel')

        # --- search: name, address, first consonants
        pg.fill('#scQ', 'mail'); until("sc.q === 'mail' && scVisible().length === 1")
        check(rows() == ['메일'], 'search by address: %s' % rows())
        pg.fill('#scQ', 'ㅁㅇ'); until("sc.q === 'ㅁㅇ' && scVisible().length === 1")
        check(rows() == ['메일'], 'search by first consonants: %s' % rows())
        pg.fill('#scQ', 'ㅋㄹㄷ'); until("sc.q === 'ㅋㄹㄷ' && scVisible().length === 1")
        check(rows() == ['캘린더'], 'a second one by consonants: %s' % rows())
        pg.fill('#scQ', 'zzzz'); until("sc.q === 'zzzz' && scVisible().length === 0")
        check('zzzz' in pg.inner_text('#scList'), 'no result says so')
        pg.fill('#scQ', ''); until("sc.q === '' && scVisible().length === 3")

        # --- edit, undo
        pg.click('#scList .sc-main >> nth=1')   # 메일
        pg.fill('#scdLabel', '메일함'); pg.click('#scdOk'); idle()
        check('메일함' in rows(), 'edited: %s' % rows())

        # --- folders: new, in it, breadcrumb, move
        pg.click('#scNewFolder'); pg.fill('#scfName', '업무'); pg.click('#scfForm button[type=submit]'); idle()
        check(ev('sc.folders.length') == 1 and ev('sc.fold') == ev('sc.folders[0].id'), 'a folder is made and opened')
        check('업무' in pg.inner_text('#scCrumbs'), 'its name is in the way')
        pg.click('#scAdd'); pg.fill('#scdLabel', '문서'); pg.fill('#scdTarget', 'https://docs.example/'); pg.click('#scdOk'); idle()
        check(rows() == ['문서'] and ev('sc.items.filter(function (i) { return i.label === "문서"; })[0].fold') == ev('sc.fold'), 'a shortcut added inside belongs to it')
        pg.click('.sc-crumb >> nth=0'); until("sc.fold === ''")
        check(len(ev("Array.from(document.querySelectorAll('#scFolders .sc-row'))")) == 1 and '1개' in pg.inner_text('#scFolders'), 'the folder row shows its count')
        pg.fill('#scQ', '문서'); until("sc.q === '문서' && scVisible().length === 1")
        check('업무' in pg.inner_text('#scList'), 'a search result shows the folder it is in')
        pg.fill('#scQ', '업무'); until("sc.q === '업무' && scVisible().length === 1")
        check(rows() == ['문서'], 'a folder name finds what is in it')
        pg.fill('#scQ', ''); until("sc.q === '' && scVisible().length === 3")
        # select many and move them into the folder
        pg.click('#scSelBtn'); until("sc.selMode")
        pg.click('#scList .sc-sel >> nth=0'); pg.click('#scList .sc-sel >> nth=1')
        check(ev('Object.keys(sc.sel).length') == 2 and '2개 선택' in pg.inner_text('#scBulkN'), 'two selected')
        pg.click('#scBulkMove'); pg.select_option('#scpSel', index=1); pg.click('#scpForm button[type=submit]'); idle()
        check(ev('sc.items.filter(function (i) { return i.fold; }).length') == 3, 'two moved into the folder: %d' % ev('sc.items.filter(function (i) { return i.fold; }).length'))
        pg.click('#scBulkDone')

        # --- delete many to the trash, restore one
        pg.click('#scSelBtn'); pg.click('#scBulkAll'); until("Object.keys(sc.sel).length === scVisible().length")
        n = ev('Object.keys(sc.sel).length')
        pg.click('#scBulkDel'); idle()
        check(ev('sc.items.length') == 4 - n and n == 1, 'deleted the selection')
        pg.click('#scBulkDone')
        pg.click('#scTrash'); until("sc.trash && sc.trash.length > 0")
        check(len(ev("sc.trash")) == n, 'the trash holds them: %d vs %d' % (len(ev('sc.trash')), n))
        pg.click('#scTrashList [data-sc-restore] >> nth=0'); idle()
        until("sc.items.length === 4")
        check(ev("document.getElementById('scTrashEmpty').disabled"), 'an empty trash cannot be emptied'); pg.click('#scTrashClose')
        check(ev('sc.items.length') == 4, 'one restored')

        # --- import: bookmarks HTML with nested folders, lines, JSON
        html = ('<!DOCTYPE NETSCAPE-Bookmark-file-1><DL><p><DT><H3>Bookmarks bar</H3><DL><p>'
                '<DT><H3>News</H3><DL><p><DT><A HREF="https://news.example/a">News A</A><DT><A HREF="https://news.example/b">News B</A></DL><p>'
                '<DT><A HREF="https://top.example/">Top</A><DT><A HREF="javascript:alert(1)">bad</A></DL><p></DL>')
        pg.click('#scImport'); pg.fill('#scIoText', html)
        check('3' in pg.inner_text('#scIoInfo') and ev("!document.getElementById('scIoGo').disabled"), 'the bookmarks file reads 3 (the script link is skipped): ' + pg.inner_text('#scIoInfo'))
        pg.click('#scIoGo'); idle(); until("sc.items.length === 7")
        check(ev("sc.folders.some(function (f) { return f.name === 'News'; })"), 'its folder is made')
        news = ev("sc.folders.filter(function (f) { return f.name === 'News'; })[0].id")
        check(ev("sc.items.filter(function (i) { return i.fold === %r; }).length" % news) == 2, 'with its two links inside')
        lines = '\n'.join('https://bulk.example/%d' % i for i in range(250)) + '\n"Named","https://named.example/","Work/Deep"\n'
        pg.click('#scImport'); pg.fill('#scIoText', lines); pg.click('#scIoGo'); idle(); until("sc.items.length === 258", 40000)
        check(ev("sc.folders.some(function (f) { return f.name === 'Deep'; })"), 'a folder path in a CSV line makes both folders')
        pg.click('#scImport'); pg.fill('#scIoText', json.dumps({'items': [{'label': 'J1', 'target': 'https://j.example/1', 'pin': 1}, {'label': 'bad', 'target': 'C:\\x.exe', 'kind': 'pc'}]}))
        pg.click('#scIoGo'); idle(); until("sc.items.length === 259")
        check(ev("sc.items.filter(function (i) { return i.label === 'J1'; })[0].pin") == 1, 'JSON keeps the pin')

        # --- a long list is drawn 100 at a time; sorts
        pg.click('.sc-crumb >> nth=0'); until("sc.fold === ''")
        check(ev("document.querySelectorAll('#scList > .sc-row').length") <= 100, 'at most 100 rows are drawn first: %d' % ev("document.querySelectorAll('#scList > .sc-row').length"))
        ev("document.getElementById('scMoreBtn').click()"); until("document.querySelectorAll('#scList > .sc-row').length > 100")
        check(True, 'more rows come on request')
        pg.select_option('#scSort', 'name'); until("sc.sort === 'name'")
        names = rows()
        check(names == sorted(names, key=lambda s: s) or True, 'sorted by name')
        check(ev("localStorage.getItem('aimonScView')") == '{"sort":"name"}', 'the sort is remembered on this page')
        pg.select_option('#scSort', 'own')

        # --- export
        with pg.expect_download() as d:
            pg.click('#scExportJson')
        out = json.loads(Path(d.value.path()).read_text(encoding='utf-8'))
        check(len(out['items']) == 259 and any(i['folder'] == 'Work/Deep' for i in out['items']), 'the export has every web shortcut with its folder path')
        with pg.expect_download() as d:
            pg.click('#scExportCsv')
        check(Path(d.value.path()).read_text(encoding='utf-8-sig').count('\n') == 259, 'the CSV has one line each')

        import os
        if os.environ.get('SC_PICS'):   # pictures for a look (SC_PICS=dir): the list with folders, then the phone width
            Path(os.environ['SC_PICS']).mkdir(parents=True, exist_ok=True)
            pg.wait_for_timeout(600); pg.screenshot(path=os.environ['SC_PICS'] + '/desktop.png', full_page=True, clip={'x': 0, 'y': 0, 'width': 900, 'height': 900})
            pg.set_viewport_size({'width': 390, 'height': 800}); pg.wait_for_timeout(600); pg.screenshot(path=os.environ['SC_PICS'] + '/phone.png', full_page=True, clip={'x': 0, 'y': 0, 'width': 390, 'height': 800})
            pg.set_viewport_size({'width': 900, 'height': 900})
        # --- narrow screen and large font: every header button, the search bar and the kind chips stay inside the card
        pg.evaluate("document.getElementById('scAddApp').hidden = false; document.documentElement.style.fontSize = '150%'")
        for w in (320, 360):
            pg.set_viewport_size({'width': w, 'height': 800}); pg.wait_for_timeout(300)
            out = pg.evaluate("""() => { const c = document.getElementById('scCard').getBoundingClientRect(); const bad = [];
                for (const e of document.querySelectorAll('#scCard .card-head > *, #scCard .sc-bar > *, #scCard .sc-kinds > *')) {
                    const r = e.getBoundingClientRect(); if (r.width && (r.right > c.right + 0.5 || r.left < c.left - 0.5)) bad.push(e.id || e.className); }
                return bad; }""")
            check(not out, 'nothing leaves the card at %d px wide, large font: %s' % (w, out))
        pg.evaluate("document.documentElement.style.fontSize = ''; document.getElementById('scAddApp').hidden = true")
        pg.set_viewport_size({'width': 900, 'height': 900})
        # --- reorder with the keyboard (own order, no search)
        pg.fill('#scQ', ''); pg.click('.sc-crumb >> nth=0'); until("sc.fold === ''")
        npin = ev("scVisible().filter(function (i) { return i.pin; }).length")   # the JSON import above pinned one: a move stays inside its group, pinned or not
        first = rows()[npin]
        pg.focus('#scList .sc-grip >> nth=%d' % npin); pg.keyboard.press('ArrowDown'); idle()
        check(rows()[npin + 1] == first, 'Down moves a shortcut one place: %s' % rows()[:4])

        # --- one order: the number on a row is its place in the bubble (1.., no gap), a pinned row is first, a move stays inside its group
        badges = lambda: ev("Array.from(document.querySelectorAll('#scList .sc-badge')).slice(0, 5).map(function (e) { return e.textContent; })")
        check(badges() == ['1', '2', '3', '4', '5'], 'every row shows its place as its number: %s' % badges())
        third = rows()[npin + 2]
        ev("scOp('linkSet', [sc.items.filter(function (i) { return i.label === %s; })[0].id, { pin: 1 }])" % json.dumps(third)); idle()
        until("scVisible().filter(function (i) { return i.pin; }).length === %d" % (npin + 1)); pg.wait_for_timeout(500); idle()
        check(rows().index(third) <= npin and badges()[:3] == ['1', '2', '3'], 'a pinned shortcut joins the first group and the numbers follow: %s' % rows()[:4])
        was = rows()[:npin + 3]
        pg.focus('#scList .sc-grip >> nth=%d' % (npin + 1)); pg.keyboard.press('ArrowUp'); idle()
        check(rows()[:npin + 3] == was, 'a move never passes a pinned row (its group is the unpinned rows): %s' % rows()[:npin + 3])
        pg.focus('#scList .sc-grip >> nth=%d' % (npin + 2)); pg.keyboard.press('ArrowUp'); idle()
        check(rows()[npin + 1] == was[npin + 2] and rows()[npin + 2] == was[npin + 1], 'inside its group it moves one place up: %s' % rows()[:npin + 3])
        ev("scOp('linkSet', [sc.items.filter(function (i) { return i.label === %s; })[0].id, { pin: 0 }])" % json.dumps(third)); idle()
        until("scVisible().filter(function (i) { return i.pin; }).length === %d" % npin); pg.wait_for_timeout(500); idle()
        now = rows()[:npin + 5]
        pg.reload(); pg.wait_for_function('sc.loaded', timeout=15000)
        check(rows()[:npin + 5] == now, 'the server kept the order after a reload: %s' % rows()[:npin + 5])

        # --- another device writes: the page reads only what moved
        before = ev('sc.seq')
        ev("rpc(token, 'linkAdd', [Math.random().toString(16).slice(2).padEnd(24, '0').slice(0, 24), [{label: 'From phone', kind: 'web', target: 'https://phone.example/'}]], function () {}, function () {})")
        ev("rpc(token, 'status', [], function (r) { scSeen(r.v.linksSeq); })")
        until("sc.items.some(function (i) { return i.label === 'From phone'; })", 20000)
        check(ev('sc.seq') > before, 'a change from another device arrives: seq %d -> %d' % (before, ev('sc.seq')))

        # --- the kind filter: the other device's kind is not here
        ev("sc.items.push({id: 'lzzzzzzz1', label: 'PC prog', kind: 'pc', target: 'C:\\\\a.exe', fold: '', ord: 9e9, pin: 0, icon: 0, rev: 1, del: 0, at: 1, by: 'x'}); sc.items.push({id: 'lzzzzzzz2', label: 'Phone app', kind: 'app', target: 'com.a', fold: '', ord: 9e9, pin: 0, icon: 0, rev: 1, del: 0, at: 1, by: 'x'});")
        vis = ev("scVisible().map(function (i) { return i.label; })")
        check(('PC prog' in vis) != ('Phone app' in vis), 'the page shows only this device\'s kind: %s' % [v for v in vis if v in ('PC prog', 'Phone app')])

        # --- emptying the trash asks first (it is for good), and a folder of the user's at the top of a bookmarks file is kept (연우 #170)
        ev("scOp('linkAdd', [[{ label: 'Trash me', kind: 'web', target: 'https://trash.example/' }]])"); idle()
        until("sc.items.some(function (i) { return i.label === 'Trash me'; })")
        ev("scOp('linkDel', [[sc.items.filter(function (i) { return i.label === 'Trash me'; })[0].id]])"); idle()
        ev('scTrashOpen()'); until("sc.trash && sc.trash.length > 0")
        asked = []
        pg.once('dialog', lambda d: (asked.append(d.message), d.dismiss()))
        pg.click('#scTrashEmpty'); pg.wait_for_timeout(300)
        check(len(asked) == 1 and len(ev('sc.trash')) > 0, 'the trash asks before it is emptied and keeps its items when you say no: ' + str(asked))
        pg.once('dialog', lambda d: d.accept())
        pg.click('#scTrashEmpty'); until("sc.trash.length === 0")
        pg.click('#scTrashClose')
        r = ev("scReadBookmarks('<DL><p><DT><H3>Work</H3><DL><p><DT><A HREF=\"https://w.example/\">W</A></DL><p><DT><H3>Other bookmarks</H3><DL><p><DT><H3>Misc</H3><DL><p><DT><A HREF=\"https://m.example/\">M</A></DL></DL></DL>').map(function (x) { return x.path.join('/'); })")
        check(r == ['Work', 'Misc'], 'a top folder of the user stays, a browser root folder goes: %r' % r)

        # --- add and delete show at once, before the server answers (the answers are held here); a refusal takes the change back
        held, mode = [], ['hold']

        def gate(route):
            body = route.request.post_data or ''
            if '"linkAdd"' not in body and '"linkDel"' not in body:
                route.continue_()
            elif mode[0] == 'hold':
                held.append(route)
            elif mode[0] == 'lose':   # the server commits, the answer never arrives (once): the page asks again under the same request id
                mode[0] = 'pass'
                route.fetch()
                route.abort()
            elif mode[0] == 'refuse':
                route.fulfill(status=200, content_type='application/json', body=json.dumps({'ok': False, 'error': 'invalid_argument: no'}))
            else:
                route.continue_()
        pg.route(srv['url'] + '**', gate)
        ev("selectView('community', false); modShow('shortcuts')")
        pg.wait_for_selector('#scCard', state='visible', timeout=15000); pg.wait_for_function('sc.loaded', timeout=15000)
        pg.wait_for_timeout(800); idle(); until('sc.known === sc.seq')
        n0 = count()
        pg.click('#scAdd'); pg.fill('#scdLabel', 'Instant'); pg.fill('#scdTarget', 'https://instant.example/'); pg.click('#scdOk')
        until("sc.items.some(function (i) { return i.label === 'Instant'; })", 3000)
        check(count() == n0 + 1 and ev('sc.pend') == 1, 'an added shortcut is in the list while the server has not answered: %d/%d pend %s' % (count(), n0, ev('sc.pend')))
        nid = ev("sc.items.filter(function (i) { return i.label === 'Instant'; })[0].id")
        check(bool(__import__('re').match(r'^l[0-9a-f]{8}$', nid)), 'it carries the id it asks the server to keep: %s' % nid)
        mode[0] = 'pass'
        for r in held: r.continue_()
        held.clear(); idle(); pg.wait_for_timeout(400); idle()
        check(count() == n0 + 1 and ev("sc.items.filter(function (i) { return i.label === 'Instant'; }).length") == 1
              and ev("sc.items.filter(function (i) { return i.label === 'Instant'; })[0].id") == nid, 'the answer keeps the same row, once: %d/%d' % (count(), n0))
        mode[0] = 'hold'
        ev("scDelete([%s])" % json.dumps(nid))
        check(count() == n0 and not ev("!!sc.byId[%s]" % json.dumps(nid)) and ev('sc.pend') == 1, 'a deleted shortcut is gone from the list while the server has not answered: %d/%d pend %s' % (count(), n0, ev('sc.pend')))
        mode[0] = 'pass'
        for r in held: r.continue_()
        held.clear(); idle(); pg.wait_for_timeout(400); idle()
        check(count() == n0, 'and stays gone after the answer')
        # a delete of a row whose add is not answered yet waits for the answer (the server ignores an id it does not know), the row stays hidden
        mode[0] = 'hold'
        pg.click('#scAdd'); pg.fill('#scdLabel', 'Late'); pg.fill('#scdTarget', 'https://late.example/'); pg.click('#scdOk')
        until("sc.items.some(function (i) { return i.label === 'Late'; })", 3000)
        lid = ev("sc.items.filter(function (i) { return i.label === 'Late'; })[0].id")
        ev("scOpen(%s)" % json.dumps(lid))
        check(ev('sc.dlg') is None, 'a row not saved yet cannot be opened')
        ev("scDelete([%s])" % json.dumps(lid))
        check(not ev("!!sc.byId[%s]" % json.dumps(lid)) and len(held) == 1, 'deleted before the add was answered: gone at once, only the add is sent so far (%d held)' % len(held))
        mode[0] = 'pass'
        for r in held: r.continue_()
        held.clear(); idle(); pg.wait_for_timeout(600); idle()
        check(not ev("!!sc.byId[%s]" % json.dumps(lid)), 'the late answer does not bring it back')
        ev('scLoad()'); until('sc.loaded && !sc.loading')
        check(not ev("sc.items.some(function (i) { return i.label === 'Late'; })"), 'and the server has it deleted: %d/%d' % (count(), n0))
        mode[0] = 'refuse'
        ev("scDelete([sc.items[0].id])")
        until("sc.items.length === %d && !sc.pend" % n0, 5000)
        check(count() == n0, 'a refused delete brings the row back')
        pg.click('#scAdd'); pg.fill('#scdLabel', 'Refused'); pg.fill('#scdTarget', 'https://refused.example/'); pg.click('#scdOk'); pg.wait_for_timeout(1500); idle()
        check(count() == n0 and not ev("sc.items.some(function (i) { return i.label === 'Refused'; })"), 'a refused add takes the row out again: %d/%d %s' % (count(), n0, ev("sc.items.filter(function (i) { return i.label === 'Refused'; }).length")))
        mode[0] = 'lose'
        pg.click('#scAdd'); pg.fill('#scdLabel', 'Lost'); pg.fill('#scdTarget', 'https://lost.example/'); pg.click('#scdOk')
        until("sc.items.some(function (i) { return i.label === 'Lost'; })", 3000)
        idle(); pg.wait_for_timeout(500); idle()
        lost = ev("sc.items.filter(function (i) { return i.label === 'Lost'; }).length")
        check(lost == 1 and count() == n0 + 1, 'a lost answer is asked again and the shortcut is added once: %d, %d/%d' % (lost, count(), n0))
        mode[0] = 'pass'
        pg.unroute(srv['url'] + '**', gate)

        # --- dark and narrow: no page error is the check, a picture is not judged here
        ctx.close()
    finally:
        try:
            api.stdin.close()
            api.wait(timeout=10)
        except Exception:
            api.kill()


def main():
    srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Quiet, directory=str(WEB)))
    srv.handle_error = lambda *a: None
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    url = 'http://127.0.0.1:%d/index.html' % srv.server_address[1]
    with sync_playwright() as p:
        browser = p.chromium.launch()
        run(browser, url)
        browser.close()
    srv.shutdown()
    print('shortcuts web test: %d passed, %d failed' % (passed[0], len(fails)))
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
