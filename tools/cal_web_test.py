"""The web page's 달력 tab (server/notes.html, clDraw and friends) in a real browser: the built page served locally, the transport (`rpc`) faked,
so it runs offline and the server's own rules are not under test here (tools/cal_test.mjs has them).

Checks: the tab shows only while the module note_cal is not 0 and replaces the composers and the list; a month grid of 42 days, Sunday first, with
the day marks; the arrow keys, PageDown and Home move the picked day; the one-line add asks calParse with the picked day as base, shows the row
before the server answers, and a refusal takes the row away and brings the line back; the 고치기 panel sends only what changed; a delete is sent only
when its undo time is over (되돌리기 sends nothing) and a repeat asks 이 날만 / 모두; a 할 일 with a time shows on its day; there is no sync row, and an answer
that still carries Google fields shows plain events; `calSeq` moving asks for the list again.
    python tools/build_web.py && python -X utf8 tools/cal_web_test.py [build/web]
"""
import functools
import http.server
import sys
import threading
from pathlib import Path

from playwright.sync_api import sync_playwright

from notes_web_test import SMALL_TARGETS

WEB = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / 'build' / 'web')

FAKE = """
window.__rpc = [];
window.rpc = function (t, fn, args, ok, fail) { window.__rpc.push({ fn: fn, args: args, ok: ok, fail: fail }); };
window.__answer = function (fn, v, err) {
  var i = window.__rpc.findIndex(function (c) { return c.fn === fn; });
  if (i < 0) return false;
  var c = window.__rpc.splice(i, 1)[0];
  c.ok(err ? { ok: false, error: err } : { ok: true, v: v });
  return true;
};
window.__calls = function (fn) { return window.__rpc.filter(function (c) { return c.fn === fn; }); };
"""
fails, passed = [], [0]


def check(ok, what):
    if ok:
        passed[0] += 1
    else:
        print('FAIL ' + what)
        fails.append(what)


def ev(pg, js):
    return pg.evaluate(js)


def vis(pg, sel):
    return pg.evaluate("(function (e) { return !!e && !e.hidden && e.offsetWidth > 0 && getComputedStyle(e).display !== 'none'; })(document.querySelector('%s'))" % sel)


def view(day, **kw):
    it = {'id': 'e1111111', 'title': '치과', 'day': day, 't': '15:00', 'mins': 60, 'endDay': '', 'rep': '', 'until': '', 'note': '', 'color': 0, 'rem': 10,
          'base': day, 'first': True}
    it.update(kw)
    return it


def answer_list(pg, items, seq=5, **extra):
    a = {'now': 1, 'seq': seq, 'tz': 'Asia/Seoul', 'items': items, 'max': 5000, 'n': len(items), 'fires': []}
    a.update(extra)
    ev(pg, "__answer('calList', %s)" % __import__('json').dumps(a))


def open_tab(pg, items):
    ev(pg, "ntTab('cal')")
    check(ev(pg, "__calls('calList').length") == 1, 'tab: the first look asks for the list')
    check(ev(pg, "__calls('calList')[0].args[0] === clRange(cl.ym)[0] && __calls('calList')[0].args[1] === clRange(cl.ym)[1]"), 'tab: it asks for the visible 6 weeks')
    answer_list(pg, items)


def run(browser):
    ctx = browser.new_context(viewport={'width': 420, 'height': 1000}, locale='ko-KR')
    ctx.add_init_script("try { localStorage.clear(); } catch (e) {}")
    pg = ctx.new_page()
    errors = []
    pg.on('pageerror', lambda e: errors.append(str(e)))
    pg.goto(URL)
    pg.wait_for_function("typeof nt === 'object' && typeof clDraw === 'function'")
    ev(pg, FAKE)
    ev(pg, "document.getElementById('noteCard').hidden = false; var e = document.getElementById('noteCard'); while ((e = e.parentElement)) { e.hidden = false; e.style.display = 'block'; }")
    ev(pg, "token = 'x'; last = { email: 'a@b.c', relay: 'f'.repeat(64), modules: { note: 1, note_cal: 1 } }; nt.seq = 1; ntDraw();")
    today = ev(pg, "clToday()")
    day = lambda n: ev(pg, "clKey(clN(%r) + %d)" % (today, n))

    # Google's own pictures are local data: URIs, loaded (the sign-in button, the account row, the Keep import menu item)
    pics = ev(pg, "['#loginLink img', '#acctCard img', '#noteMenu img', '#ntImpTitle img'].map(function (s) { var i = document.querySelector(s); return i && i.src.indexOf('data:image/png;base64,') === 0 && i.complete && i.naturalWidth > 0; })")
    check(pics == [True, True, True, True], 'pictures: G on the sign-in button and the account row, Keep on the import item and dialog: %s' % pics)
    check(ev(pg, "document.getElementById('loginLink').classList.contains('gbtn')"), 'pictures: the sign-in button is Google\'s plain light button')

    # the tab
    check(vis(pg, '#noteTabCal'), 'tab: shown with the module on')
    check(ev(pg, "document.querySelector('#noteTabCal .nt-n').textContent") == '', 'tab: no count')
    ev(pg, "last.modules.note_cal = 0; ntDraw();")
    check(not vis(pg, '#noteTabCal'), 'tab: hidden with the module off')
    ev(pg, "last.modules.note_cal = 1; ntDraw();")
    open_tab(pg, [view(today, id='e1111111'), view(day(1), id='e2222222', t='', title='여행', endDay=day(2), color=11)])
    check(vis(pg, '#clPane') and not vis(pg, '#noteForm') and not vis(pg, '#memoForm') and not vis(pg, '#noteList') and not vis(pg, '#noteFind'), 'tab: the pane replaces the composers and the list')
    check(ev(pg, "localStorage.getItem('aimonNoteTab')") == 'cal', 'tab: remembered')
    check(ev(pg, "document.querySelectorAll('.cl-day').length") == 42 and ev(pg, "document.querySelectorAll('.cl-wd')[0].classList.contains('sun')"), 'grid: 42 days, Sunday first')
    check(ev(pg, "document.querySelector('.cl-day.today').dataset.clDay") == today and ev(pg, "document.querySelector('.cl-day[aria-pressed=true]').dataset.clDay") == today, 'grid: today ringed and picked')
    check(ev(pg, "new Date(clDate(document.querySelector('.cl-day').dataset.clDay)).getDay()") == 0, 'grid: it starts on a Sunday')
    check(ev(pg, "document.querySelector('.cl-day[data-cl-day=\"%s\"] .cl-dots').children.length" % today) == 1, 'grid: a dot for the day\'s event')
    check(ev(pg, "document.querySelector('.cl-day[data-cl-day=\"%s\"]').getAttribute('aria-label')" % day(2)).count('1') >= 1, 'grid: the day names its events (%s)' %
          ev(pg, "document.querySelector('.cl-day[data-cl-day=\"%s\"]').getAttribute('aria-label')" % day(2)))
    check(ev(pg, "document.querySelector('.cl-day[data-cl-day=\"%s\"] .cl-dots').children.length" % day(2)) == 1, 'grid: a several-day event marks every day')
    check(ev(pg, "document.querySelectorAll('#clList .cl-row').length") == 1 and ev(pg, "document.querySelector('#clList .cl-time').textContent").startswith('15:00'), 'list: the picked day\'s row with its time')

    # a to-do with a time shows on its day, with a tick
    ev(pg, "nt.items = [{ id: 'n1', text: '약 먹기', due: Date.now(), k: 0 }]; ntDraw();")
    check(ev(pg, "document.querySelectorAll('#clList [data-cl-todo]').length") == 1, 'todo: a 할 일 with a due time shows on its day')
    ev(pg, "nt.items = []; ntDraw();")

    # keyboard
    pg.focus('.cl-day[aria-pressed=true]')
    pg.keyboard.press('ArrowRight')
    check(ev(pg, "cl.day") == day(1) and ev(pg, "document.activeElement.dataset.clDay") == day(1), 'keys: → moves a day and keeps the focus')
    pg.keyboard.press('ArrowDown')
    check(ev(pg, "cl.day") == day(8), 'keys: ↓ moves a week')
    pg.keyboard.press('Home')
    check(ev(pg, "cl.day") == today, 'keys: Home is today')
    pg.keyboard.press('PageDown')
    check(ev(pg, "clYm(cl.day) - clYm(clToday())") == 1 and ev(pg, "__calls('calList').length") >= 1, 'keys: PageDown is a month later and asks for it')
    ev(pg, "__rpc = []; cl.loading = 0")
    ev(pg, "clPick(clToday())")
    ev(pg, "__rpc = []; cl.loading = 0")

    # add by one line
    pg.fill('#clText', '내일 3시 치과')
    pg.keyboard.press('Enter')
    check(ev(pg, "__calls('calParse').length") == 1 and ev(pg, "__calls('calParse')[0].args[0]") == '내일 3시 치과' and ev(pg, "__calls('calParse')[0].args[2]") == today,
          'add: calParse gets the line and the picked day as base')
    ev(pg, "__answer('calParse', { title: '치과', day: %r, t: '15:00', mins: 60, rep: '', now: 1 })" % day(1))
    c = ev(pg, "__calls('calAdd').map(function (c) { return c.args; })")
    check(len(c) == 1 and c[0][1]['title'] == '치과' and c[0][1]['day'] == day(1) and c[0][1]['t'] == '15:00' and c[0][1]['tz'] and 8 <= len(c[0][0]) <= 64 and c[0][1]['id'][0] == 'e',
          'add: calAdd with its own request id and event id: %s' % c)
    check(pg.input_value('#clText') == '', 'add: the field is cleared at once')
    check('치과' in ev(pg, "document.getElementById('clSaid').textContent") and '15:00' in ev(pg, "document.getElementById('clSaid').textContent"), 'add: one line says what was understood')
    check(ev(pg, "!!document.querySelector('#clSaid [data-cl-goto]')"), 'add: and offers to show that day')
    ev(pg, "__answer('calAdd', null, 'invalid_argument: 일정은 5000개까지 둘 수 있어요')")
    check(pg.input_value('#clText') == '내일 3시 치과', 'add: a refusal puts the line back')
    check(ev(pg, "cl.pend.length") == 0, 'add: and takes the row away')
    # a line the parser cannot read is an all-day event on the picked day with the line as its title
    pg.fill('#clText', 'ㅁㄴㅇㄹ')
    pg.keyboard.press('Enter')
    ev(pg, "__answer('calParse', null, 'invalid_argument: 일정을 알아듣지 못했어요')")
    c = ev(pg, "__calls('calAdd').map(function (c) { return c.args[1]; })")
    check(len(c) == 1 and c[0]['title'] == 'ㅁㄴㅇㄹ' and c[0]['day'] == today and c[0]['t'] == '', 'add: an unreadable line becomes an all-day event on the picked day')
    check(ev(pg, "document.querySelectorAll('#clList .cl-row.pend').length") == 1, 'add: the row is there before the server has answered')
    ev(pg, "__answer('calAdd', { seq: 6, id: 'e3333333' })")
    check(ev(pg, "__calls('calList').length") == 1, 'add: the list is read again when the server has it')
    answer_list(pg, [view(today, id='e1111111'), view(today, id='e3333333', title='ㅁㄴㅇㄹ', t='')], seq=6)

    # the panel
    ev(pg, "document.querySelector('[data-cl-edit^=\"e1111111\"]').click()")
    check(vis(pg, '#clEdTitle'), 'panel: opens under the row')
    pg.fill('#clEdTitle', '치과 검진')
    pg.click('[data-cl-save]')
    c = ev(pg, "__calls('calSet').map(function (c) { return c.args; })")
    check(len(c) == 1 and c[0][1] == 'e1111111' and c[0][2] == {'title': '치과 검진'}, 'panel: only what changed is sent: %s' % c)
    ev(pg, "__answer('calSet', { seq: 7, item: {} })")
    check(not vis(pg, '#clEdTitle'), 'panel: closes when the server has it')
    ev(pg, "__rpc = []; cl.loading = 0")
    ev(pg, "document.querySelector('[data-cl-edit^=\"e1111111\"]').click()")
    pg.click('label.sw:has(#clEdAll)')
    check(not vis(pg, '#clEdT'), 'panel: the all-day switch takes the time away')
    pg.click('[data-cl-cancel]')


    # delete: sent only when the undo time is over
    ev(pg, "document.querySelector('[data-cl-edit^=\"e1111111\"]').click()")
    pg.click('[data-cl-del]')
    check(ev(pg, "document.querySelectorAll('#clList .cl-row').length") == 1 and ev(pg, "__calls('calDel').length") == 0, 'delete: the row goes at once, the server is not told yet')
    ev(pg, "doUndo()")
    check(ev(pg, "document.querySelectorAll('#clList .cl-row').length") == 2 and ev(pg, "__calls('calDel').length") == 0, 'delete: 되돌리기 brings it back and tells nobody')
    ev(pg, "document.querySelector('[data-cl-edit^=\"e1111111\"]').click()")
    pg.click('[data-cl-del]')
    ev(pg, "clDelFlush()")
    c = ev(pg, "__calls('calDel').map(function (c) { return c.args; })")
    check(len(c) == 1 and c[0][1] == 'e1111111' and not c[0][2], 'delete: sent when the time is over: %s' % c)
    ev(pg, "__answer('calDel', { seq: 8 })")
    answer_list(pg, [view(today, id='e3333333', title='ㅁㄴㅇㄹ', t='')], seq=8)
    # a repeat asks
    ev(pg, "cl.items.push(%s); clRedraw()" % __import__('json').dumps(view(today, id='e6666666', title='스탠드업', rep='week', base=day(-14))))
    ev(pg, "document.querySelector('[data-cl-edit^=\"e6666666\"]').click()")
    check(ev(pg, "document.getElementById('clEdDay').value") == day(-14), 'repeat: the panel edits the first day of the whole event')
    pg.click('[data-cl-del]')
    check(vis(pg, '[data-cl-del1]') and vis(pg, '[data-cl-delall]'), 'repeat: a delete asks 이 날만 / 모두')
    pg.click('[data-cl-del1]')
    ev(pg, "clDelFlush()")
    c = ev(pg, "__calls('calDel').map(function (c) { return c.args; })")
    check(len(c) == 1 and c[0][1] == 'e6666666' and c[0][2] == today, 'repeat: 이 날만 sends the day: %s' % c)
    ev(pg, "__answer('calDel', { seq: 9 })")
    answer_list(pg, [view(today, id='e3333333', title='ㅁㄴㅇㄹ', t='')], seq=9)

    # the poll
    ev(pg, "__rpc = []; cl.loading = 0; notesRender({ calSeq: 99, notesSeq: nt.seq })")
    check(ev(pg, "__calls('calList').length") == 1, 'poll: calSeq moving asks for the list again')
    answer_list(pg, [], seq=99)
    ev(pg, "__rpc = []; cl.loading = 0; notesRender({ calSeq: 99, notesSeq: nt.seq })")
    check(ev(pg, "__calls('calList').length") == 0, 'poll: the same calSeq asks for nothing')

    # Google sync is gone: no sync row, and a list answer from a build that still sends its Google fields shows plain events
    check(ev(pg, "!document.getElementById('clSync') && !document.querySelector('.gsw, .cl-state, [data-cl-sync]')"), 'sync: no sync row in the 달력')
    ev(pg, "__rpc = []; cl.loading = 0; notesRender({ calSeq: 100, notesSeq: nt.seq })")
    answer_list(pg, [view(today, gid=1, ro=1, t='')], seq=100, g={'mode': 'google', 'state': 'ok', 'last': 1}, sync='google')
    check(ev(pg, "document.querySelectorAll('.cl-row .cl-g, .cl-row .chip').length") == 0, 'sync: an event that carries Google fields shows no G and no read-only chip')
    ev(pg, "document.querySelector('[data-cl-edit]').click()")
    check(not ev(pg, "document.getElementById('clEdTitle').disabled") and vis(pg, '[data-cl-save]') and not vis(pg, '.cl-gline, .cl-ro'), 'sync: and it can be edited like any other')
    ev(pg, "clEdClose(true)")

    # the module off while the tab is open
    ev(pg, "last.modules.note_cal = 0; ntDraw();")
    check(ev(pg, "nt.tab") == 'todo' and vis(pg, '#noteForm') and not vis(pg, '#clPane'), 'module: off while open, the 할 일 tab shows')
    check(ev(pg, "localStorage.getItem('aimonNoteTab')") == 'cal', 'module: the saved choice stays for when it is on again')
    check(not errors, 'no page error: %s' % errors)
    ctx.close()


def editing(browser):
    """the 고치기 panel: 저장 in view with no manual scroll; only 취소 and Esc discard, every other way out saves what changed; a
    send that fails gives the text back"""
    ctx = browser.new_context(viewport={'width': 390, 'height': 760}, locale='ko-KR')
    ctx.add_init_script("try { localStorage.clear(); } catch (e) {}")
    pg = ctx.new_page()
    pg.goto(URL)
    pg.wait_for_function("typeof nt === 'object' && typeof clDraw === 'function'")
    ev(pg, FAKE)
    ev(pg, """(() => { ['app', 'community', 'modSub', 'noteCard'].forEach(i => { const e = document.getElementById(i); if (e) e.hidden = false; });
      ['gate', 'boot'].forEach(i => { const e = document.getElementById(i); if (e) e.hidden = true; }); document.querySelector('nav.tabs').hidden = false;
      let e = document.getElementById('noteCard'); while (e) { e.hidden = false; e = e.parentElement; }
      token = 'x'; last = { email: 'a@b.c', relay: 'f'.repeat(64), modules: { note: 1, note_cal: 1 } }; nt.seq = 1; ntDraw(); })()""")
    today = ev(pg, "clToday()")
    ev(pg, "ntTab('cal')")
    items = [view(today, id='e1111111'), view(today, id='e2222222', title='회의', t='16:00')]
    answer_list(pg, items)
    pencil = lambda i: ev(pg, "document.querySelector('#clList [data-cl-edit^=\"%s\"]').click()" % i)
    sent = lambda: ev(pg, "__calls('calSet').map(function (c) { return [c.args[1], c.args[2]]; })")
    title = lambda: ev(pg, "(document.getElementById('clEdTitle') || {}).value")

    def clear():
        ev(pg, "__rpc = []; cl.loading = 0; cl.ed = null; cl.lost = {}; cl.items = %s; clDraw(true)" % __import__('json').dumps(items))

    ev(pg, "window.scrollTo(0, 0)")
    pencil('e2222222')
    seen = ev(pg, """(() => { const s = document.querySelector('[data-cl-save]').getBoundingClientRect(), f = document.getElementById('clEdTitle').getBoundingClientRect(),
      head = document.querySelector('.top').getBoundingClientRect().bottom, tabs = document.querySelector('nav.tabs').getBoundingClientRect().top;
      return [f.top >= head - 1, f.bottom <= tabs + 1, s.top >= head, s.bottom <= tabs + 1]; })()""")
    check(all(seen), 'edit: the title and 저장 show with no scroll, clear of the header and the tab bar: %s' % seen)
    clear()

    pencil('e1111111')
    pg.fill('#clEdTitle', '하나')
    pencil('e2222222')
    check(sent() == [['e1111111', {'title': '하나'}]] and title() == '회의', 'edit: another event\'s pencil saves the first: %s' % sent())
    clear()
    pencil('e1111111')
    pg.fill('#clEdTitle', '둘')
    pencil('e1111111')
    check(sent() == [['e1111111', {'title': '둘'}]] and title() is None, 'edit: the pencil again saves and closes: %s' % sent())
    clear()
    pencil('e1111111')
    pg.fill('#clEdTitle', '셋')
    ev(pg, "clPick(clKey(clN(clToday()) + 1))")
    check(sent() == [['e1111111', {'title': '셋'}]], 'edit: another day saves: %s' % sent())
    ev(pg, "clPick(clToday())")
    clear()
    pencil('e1111111')
    pg.fill('#clEdTitle', '넷')
    ev(pg, "ntTab('todo')")
    check(sent() == [['e1111111', {'title': '넷'}]], 'edit: another tab saves: %s' % sent())
    ev(pg, "ntTab('cal')")
    clear()
    pencil('e1111111')
    pg.fill('#clEdTitle', '')
    pencil('e2222222')
    check(sent() == [] and title() == '', 'edit: a missing title is refused and the panel stays')
    clear()
    pencil('e1111111')
    pg.fill('#clEdTitle', '다섯')
    pg.click('[data-cl-cancel]')
    check(sent() == [], 'edit: 취소 discards')

    # adding by one line while a panel is open keeps what is typed in it
    clear()
    pencil('e1111111')
    pg.fill('#clEdTitle', '여섯')
    ev(pg, "clAdd('x', 'x')")
    ev(pg, "__answer('calParse', { title: 'x', day: clToday(), t: '', mins: 0, rep: '' })")
    check(title() == '여섯', 'edit: adding another keeps the typed title: %r' % title())

    # not delivered: the text is back
    clear()
    pencil('e1111111')
    pg.fill('#clEdTitle', '일곱')
    pencil('e2222222')
    ev(pg, "__rpc.filter(function (c) { return c.fn === 'calSet'; })[0].fail()")
    check(title() == '회의', 'edit: a late failure does not take the open panel')
    pg.click('[data-cl-cancel]')
    pencil('e1111111')
    check(title() == '일곱', 'edit: the undelivered title is in that event\'s next panel: %r' % title())
    ctx.close()


def touch(browser):
    """A phone's browser: 44 px targets, and a calendar that was never read says so with 다시 불러오기."""
    ctx = browser.new_context(viewport={'width': 390, 'height': 760}, has_touch=True, is_mobile=True, locale='ko-KR')
    ctx.add_init_script("try { localStorage.clear(); } catch (e) {}")
    pg = ctx.new_page()
    pg.goto(URL)
    pg.wait_for_function("typeof nt === 'object' && typeof clDraw === 'function'")
    ev(pg, FAKE)
    ev(pg, """(() => { ['app', 'community', 'modSub', 'noteCard'].forEach(i => { const e = document.getElementById(i); if (e) e.hidden = false; });
      ['gate', 'boot'].forEach(i => { const e = document.getElementById(i); if (e) e.hidden = true; }); document.querySelector('nav.tabs').hidden = false;
      let e = document.getElementById('noteCard'); while (e) { e.hidden = false; e = e.parentElement; }
      token = 'x'; last = { email: 'a@b.c', relay: 'f'.repeat(64), modules: { note: 1, note_cal: 1 } }; nt.seq = 1; ntDraw(); })()""")
    ev(pg, "ntTab('cal')")
    ev(pg, "__rpc.filter(function (c) { return c.fn === 'calList'; })[0].fail()")
    check(vis(pg, '#clList [data-cl-reload]'), 'load: a failed first read offers 다시 불러오기')
    ev(pg, "__rpc = []")
    pg.click('#clList [data-cl-reload]')
    check(ev(pg, "__calls('calList').length") == 1, 'load: 다시 불러오기 reads the calendar again')
    answer_list(pg, [view(ev(pg, "clToday()"))])
    check(not vis(pg, '#clList [data-cl-reload]'), 'load: the list replaces the retry row')
    small = ev(pg, SMALL_TARGETS)
    ev(pg, "document.querySelector('#clList [data-cl-edit]').click()")
    small += ev(pg, SMALL_TARGETS)
    check(not small, 'touch: every button of the card is a 44 px target: %s' % small)
    ctx.close()


def main():
    global URL
    if not (WEB / 'index.html').exists():
        sys.exit('no %s: run python tools/build_web.py first' % (WEB / 'index.html'))

    class Quiet(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *args):
            pass
    srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Quiet, directory=str(WEB)))
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    URL = 'http://127.0.0.1:%d/index.html' % srv.server_address[1]
    try:
        with sync_playwright() as p:
            browser = p.chromium.launch()
            run(browser)
            editing(browser)
            touch(browser)
            browser.close()
    finally:
        srv.shutdown()
    print('cal web test: %d checks passed' % passed[0] if not fails else 'cal web test: %d failed, %d passed' % (len(fails), passed[0]))
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
