"""The web page's 달력 tab (server/notes.html, clDraw and friends) in a real browser: the built page served locally, the transport (`rpc`) and the agenda
service faked, so it runs offline and the server's own rules are not under test here (tools/cal_test.mjs has them).

Checks: the tab shows only while the module note_cal is not 0 and replaces the composers and the list; a month grid of 42 days, Sunday first, with
the day marks; the arrow keys, PageDown and Home move the picked day; the one-line add asks calParse with the picked day as base, shows the row
before the server answers, and a refusal takes the row away and brings the line back; the 고치기 panel sends only what changed; a delete is sent only
when its undo time is over (되돌리기 sends nothing) and a repeat asks 이 날만 / 모두; a 할 일 with a time shows on its day; the sync row asks for the
write grant before it sets Google, shows 다시 연결 on a lapsed state, and `calSeq` moving asks for the list again.
    python tools/build_web.py && python -X utf8 tools/cal_web_test.py [build/web]
"""
import functools
import http.server
import sys
import threading
from pathlib import Path

from playwright.sync_api import sync_playwright

WEB = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / 'build' / 'web')

FAKE = """
window.__rpc = []; window.__opened = []; window.__fetched = [];
window.rpc = function (t, fn, args, ok, fail) { window.__rpc.push({ fn: fn, args: args, ok: ok, fail: fail }); };
window.__answer = function (fn, v, err) {
  var i = window.__rpc.findIndex(function (c) { return c.fn === fn; });
  if (i < 0) return false;
  var c = window.__rpc.splice(i, 1)[0];
  c.ok(err ? { ok: false, error: err } : { ok: true, v: v });
  return true;
};
window.__calls = function (fn) { return window.__rpc.filter(function (c) { return c.fn === fn; }); };
window.open = function () { var w = { closed: false, close: function () { w.closed = true; }, location: {} }; window.__opened.push(w); return w; };
window.__agenda = { connected: false, write: false };
var realFetch = window.fetch.bind(window);
window.fetch = function (url, o) {
  if (!/agenda/.test(String(url)) || !o || !o.body) return realFetch(url, o);
  var body = JSON.parse(o.body);
  window.__fetched.push({ url: url, body: body });
  var out = /state/.test(url) ? { ok: true, configured: true, connected: window.__agenda.connected, write: window.__agenda.write } : { ok: true, url: 'https://accounts.example/consent' };
  return Promise.resolve({ json: function () { return Promise.resolve(out); } });
};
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
    it = {'id': 'e1111111', 'title': '치과', 'day': day, 't': '15:00', 'mins': 60, 'endDay': '', 'rep': '', 'until': '', 'note': '', 'color': 0, 'rem': 10, 'ro': 0,
          'base': day, 'first': True, 'gid': 0}
    it.update(kw)
    return it


def answer_list(pg, items, g=None, sync='aimon', seq=5):
    ev(pg, "__answer('calList', %s)" % __import__('json').dumps({'now': 1, 'seq': seq, 'tz': 'Asia/Seoul', 'items': items, 'g': g or {'mode': sync, 'state': 'off', 'last': 0, 'bad': 0, 'pending': 0},
                                                                'sync': sync, 'max': 5000, 'n': len(items), 'fires': []}))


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
    check(not vis(pg, '#clEdTitle') and ev(pg, "__calls('calSet').length") == 0, 'panel: 취소 sends nothing')
    # a read-only event
    ev(pg, "cl.items.push(%s); clRedraw()" % __import__('json').dumps(view(today, id='e5555555', title='구글 반복', ro=1, rep='week', t='')))
    ev(pg, "document.querySelector('[data-cl-edit^=\"e5555555\"]').click()")
    check(ev(pg, "document.getElementById('clEdTitle').disabled") and not vis(pg, '[data-cl-save]') and vis(pg, '.cl-ro'), 'panel: a read-only event is shown disabled with the reason, no 저장')
    pg.click('[data-cl-cancel]')
    ev(pg, "cl.items = cl.items.filter(function (i) { return i.id !== 'e5555555'; }); clRedraw()")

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

    # sync: the sliding switch
    sw = "document.querySelector('.gsw').getAttribute('aria-checked')"
    st = "(document.querySelector('.cl-state') || {})"
    check(ev(pg, sw) == 'false' and ev(pg, st + ".dataset.st") == 'off', 'sync: Aimon only to start with')
    check(ev(pg, st + ".textContent") == '이 Aimon 계정에만 저장해요', 'sync: off says where it is kept: %s' % ev(pg, st + ".textContent"))
    check(ev(pg, "document.querySelector('.gsw-side img.gi') && document.querySelector('.gsw-side img.gi').src.indexOf('data:image/png') === 0"), 'sync: the Google side carries Google\'s G as a local data: picture')
    check(ev(pg, "document.querySelectorAll('.cl-row .cl-g').length") == 0, 'sync: no G on a row while the sync is off')
    ev(pg, "cl.ag = { ready: true, loading: false, connected: false, write: false }; clDraw();")
    pg.click('.gsw-track')
    f = ev(pg, "__fetched")
    check(any('connect' in x['url'] and x['body'].get('write') is True for x in f), 'sync: the consent is asked with the write grant: %s' % f)
    check(ev(pg, "__calls('calSync').length") == 0, 'sync: Google is not set before the consent is there')
    check(ev(pg, sw) == 'false' and ev(pg, st + ".dataset.st") == 'connecting' and vis(pg, '[data-cl-cancel]'), 'sync: while the window is open the thumb stays on Aimon, the line pulses with 취소')
    check('열린 창에서 허용해 주세요' in ev(pg, st + ".textContent"), 'sync: it says what to do: %s' % ev(pg, st + ".textContent"))
    pg.click('[data-cl-cancel]')
    check(ev(pg, "cl.waiting") == 0 and ev(pg, st + ".dataset.st") == 'off' and ev(pg, sw) == 'false', 'sync: 취소 ends the wait')
    ev(pg, "__agenda.connected = false; __agenda.write = false;")
    pg.click('[data-cl-sync=google]')   # a label chooses its side
    ev(pg, "__agenda.connected = true; __agenda.write = true;")
    pg.wait_for_function("__calls('calSync').length === 1", timeout=8000)
    check(ev(pg, "__calls('calSync')[0].args[1]") == 'google', 'sync: set to Google once connected with the write grant')
    check(ev(pg, sw) == 'false', 'sync: the thumb moves only when Google is really on (the answer has not come)')
    ev(pg, "__answer('calSync', { seq: 10, g: {}, n: 7 })")
    check(ev(pg, sw) == 'true' and ev(pg, st + ".dataset.st") == 'sync' and ev(pg, st + ".textContent") == '동기화 중…', 'sync: on at once, the first sync pulses: %s' % ev(pg, st + ".textContent"))
    check('7' in ev(pg, "document.getElementById('msg').textContent") and '구글 캘린더' in ev(pg, "document.getElementById('msg').textContent"), 'sync: the toast says how many events: %s' % ev(pg, "document.getElementById('msg').textContent"))
    answer_list(pg, [view(today, gid=1), view(today, id='e5555555', title='ㅂㅈㄷㄱ', gid=0)], g={'mode': 'google', 'state': 'ok', 'last': 1, 'bad': 0, 'pending': 2}, sync='google', seq=10)
    ev(pg, "cl.g.last = Date.now(); clDraw();")
    check(ev(pg, sw) == 'true' and ev(pg, st + ".dataset.st") == 'ok' and '방금 동기화했어요' in ev(pg, st + ".textContent") and '2' in ev(pg, st + ".textContent"),
          'sync: ok in words, with what waits: %s' % ev(pg, st + ".textContent"))
    check(ev(pg, "document.querySelectorAll('.cl-row .cl-g').length") == 1 and ev(pg, "document.querySelector('.cl-row .cl-g img').alt") == '구글 캘린더에도 있어요',
          'sync: a G with its screen-reader label on the event that is in Google, none on the other')
    ev(pg, "cl.g.last = Date.now() - 5 * 60000; clDraw();")
    check('5분 전에 동기화했어요' in ev(pg, st + ".textContent"), 'sync: n minutes ago: %s' % ev(pg, st + ".textContent"))
    ev(pg, "__rpc = []; cl.loading = 0; cl.nowAt = 0")
    pg.click('.cl-state[data-cl-now]')
    check(ev(pg, "__calls('calSync').length") == 1 and ev(pg, "__calls('calSync')[0].args[1]") == 'google', 'sync: a tap on the line syncs now')
    ev(pg, "__answer('calSync', { seq: 11, g: {}, n: 2 })")
    ev(pg, "cl.g = { mode: 'google', state: 'ok', last: Date.now(), bad: 0, pending: 0 }; clDraw();")
    pg.click('.cl-state[data-cl-now]')
    check(ev(pg, "__calls('calSync').length") == 0, 'sync: a second tap within 10 s does nothing')
    ev(pg, "cl.g = { mode: 'google', state: 'error', last: 1, bad: 1, pending: 0 }; clDraw();")
    check(ev(pg, st + ".dataset.st") == 'error' and '곧 다시 해요' in ev(pg, st + ".textContent") and vis(pg, '.cl-state[data-cl-now]'), 'sync: an error says it will retry, and a tap syncs now')
    ev(pg, "cl.g = { mode: 'google', state: 'lapsed', last: 1, bad: 0, pending: 3 }; clDraw();")
    check(vis(pg, '[data-cl-reconnect]') and ev(pg, "document.querySelector('[data-cl-reconnect] img.gi').src.indexOf('data:image/png') === 0") and ev(pg, st + ".dataset.st") == 'lapsed' and '대기' not in ev(pg, st + ".textContent"),
          'sync: a lapsed grant shows G 다시 연결 (no waiting count)')
    ev(pg, "cl.g = { mode: 'google', state: 'ok', last: Date.now(), bad: 0, pending: 0 }; cl.ag = { ready: true, connected: true, write: false }; clDraw();")
    check(vis(pg, '[data-cl-reconnect]'), 'sync: connected without the write grant shows 다시 연결')
    ev(pg, "cl.ag = { ready: true, connected: true, write: true }; clDraw();")
    # the sheet of an event that is in Google
    ev(pg, "document.querySelector('[data-cl-edit]').click()")
    check(vis(pg, '.cl-gline') and ev(pg, "document.querySelector('.cl-gline img').alt") == '', 'sync: the event sheet says it is in Google Calendar too')
    ev(pg, "clEdClose(true)")
    # back to Aimon: at once, with 되돌리기
    ev(pg, "__rpc = []; cl.loading = 0")
    pg.click('[data-cl-sync=aimon]')
    check(ev(pg, "__calls('calSync').length") == 1 and ev(pg, "__calls('calSync')[0].args[1]") == 'aimon', 'sync: back to Aimon only is one call')
    check(ev(pg, sw) == 'false' and ev(pg, "document.querySelectorAll('.cl-row .cl-g').length") == 0, 'sync: the thumb is back at once, the G is gone')
    ev(pg, "__answer('calSync', { seq: 12, g: {} })")
    check('구글 일정은 그대로 두었어요' in ev(pg, "document.getElementById('msg').textContent") and vis(pg, '#undoBtn'), 'sync: the toast says Google is untouched and offers 되돌리기')
    ev(pg, "__rpc = []; cl.loading = 0")
    pg.click('#undoBtn')
    check(ev(pg, "__calls('calSync').length") == 1 and ev(pg, "__calls('calSync')[0].args[1]") == 'google', 'sync: 되돌리기 sets Google again')
    ev(pg, "__answer('calSync', { seq: 13, g: {}, n: 2 })")
    # narrow: the switch, the line and the button stay inside the card
    pg.set_viewport_size({'width': 320, 'height': 900})
    ev(pg, "cl.g = { mode: 'google', state: 'lapsed', last: 1, bad: 0, pending: 3 }; clDraw();")
    spill = ev(pg, "(function () { var p = document.getElementById('clSync').getBoundingClientRect(), bad = []; document.querySelectorAll('#clSync *').forEach(function (e) { var r = e.getBoundingClientRect(); if (r.width && (r.right > p.right + 1 || r.left < p.left - 1)) bad.push(e.className || e.tagName); }); return bad; })()")
    check(not spill, 'sync: at 320 px nothing leaves the row: %s' % spill)
    pg.set_viewport_size({'width': 420, 'height': 1000})

    # the module off while the tab is open
    ev(pg, "last.modules.note_cal = 0; ntDraw();")
    check(ev(pg, "nt.tab") == 'todo' and vis(pg, '#noteForm') and not vis(pg, '#clPane'), 'module: off while open, the 할 일 tab shows')
    check(ev(pg, "localStorage.getItem('aimonNoteTab')") == 'cal', 'module: the saved choice stays for when it is on again')
    check(not errors, 'no page error: %s' % errors)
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
            browser.close()
    finally:
        srv.shutdown()
    print('cal web test: %d checks passed' % passed[0] if not fails else 'cal web test: %d failed, %d passed' % (len(fails), passed[0]))
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
