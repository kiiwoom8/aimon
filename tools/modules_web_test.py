"""The web page's 모듈 tab (메모, 바로가기, 알람 as modules) and the 알람 page (server/alarms.html) in a real browser: the built page
served locally, the server's calls faked, so it runs
offline; `real` runs the alarm page against the real server code on this machine (tools/web_test_api.mjs).

    python tools/build_web.py && python -X utf8 tools/modules_web_test.py [build/web] [--pics DIR]
"""
import datetime
import functools
import http.server
import json
import re
import subprocess
import sys
import threading
from pathlib import Path

from playwright.sync_api import sync_playwright

ARGS = sys.argv[1:]
PICS = Path(ARGS.pop(ARGS.index('--pics') + 1)) if '--pics' in ARGS else None
ARGS = [a for a in ARGS if a != '--pics']
WEB = Path(ARGS[0] if ARGS else Path(__file__).resolve().parent.parent / 'build' / 'web')

# a signed-in page with no server: the parts of render() this test needs, and a small fake of the alarm calls
STUB = """
window.__calls = []; window.__hold = false;
window.__alarms = [
  {id: 'a00000001', kind: 'alarm', label: '기상', on: 1, t: '07:30', days: 31, at: 0, dev: 'auto', rise: 1, hol: 1, skip: 0, snz: 5, rev: 3, in: 8 * 3600000 + 12 * 60000},
  {id: 'a00000002', kind: 'timer', label: '', on: 1, t: '', days: 0, dev: 'auto', rise: 1, hol: 0, skip: 0, snz: 5, rev: 4, mins: 10, in: 9 * 60000},
  {id: 'a00000003', kind: 'alarm', label: '<b>약</b> 먹기', on: 0, t: '21:00', days: 0, at: 0, dev: 'phone', rise: 1, hol: 0, skip: 0, snz: 10, rev: 2}];
window.__armed = 4;
var base = Date.now();
window.__view = function () { return {now: Date.now(), seq: 5, tz: 'Asia/Seoul', phone: 1, armed: __armed,
  off: window.__offUntil || 0,
  items: __alarms.map(function (i) { var o = Object.assign({}, i), skips = i.skips || [], until = i.guard ? i.pause || 0 : Math.max(i.pause || 0, window.__offUntil || 0);
    var all = i.on && i.in !== undefined ? (i.days ? [0, 1, 2, 3, 4, 5, 6, 7] : [0]).map(function (n) { return base + i.in + n * 86400000; }) : [];
    o.fires = all.filter(function (f) { return skips.indexOf(f) < 0 && (f >= until || i.kind === 'timer'); }); o.skips = skips.slice(); o.skip = skips[0] || 0; return o; })}; };
window.__midnight = function (key) { return new Date(key + 'T00:00:00').getTime(); };
window.__tomorrow = function () { var d = new Date(); d.setHours(24, 0, 0, 0); return d.getTime(); };
window.call = function (fn, args, done, refused, lost) {
  __calls.push({fn: fn, args: JSON.parse(JSON.stringify(args))});
  var o = args[0];
  if (window.__lose) { if (lost) lost(); return; }
  if (window.__stale && (fn === 'alarmSet' || fn === 'alarmOff')) { var v = __view(); v.stored = false; v.reason = 'stale'; done(v); return; }
  if (fn === 'alarmSet') { __alarms.forEach(function (i) {
    if (i.id !== o.id) return;
    var p = Object.assign({}, o.patch);
    if (p.skipNext === 1) { if (i.days) i.skips = (i.skips || []).concat(p.skipAt); else i.on = 0; }
    if (p.skipNext === 0) { i.skips = (i.skips || []).filter(function (x) { return p.skipAt && x !== p.skipAt; }); if (!i.days) i.on = 1; }
    if (p.pauseTo !== undefined) i.pause = p.pauseTo ? __midnight(p.pauseTo) : 0;
    delete p.skipNext; delete p.skipAt; delete p.pauseTo;
    Object.assign(i, p);
  }); }
  if (fn === 'alarmOff') window.__offUntil = o.on ? (o.to ? __midnight(o.to) : __tomorrow()) : 0;
  if (fn === 'alarmDel') __alarms = __alarms.filter(function (i) { return i.id !== o.id; });
  if (fn === 'alarmAdd') __alarms.push(Object.assign({id: 'a' + __calls.length, kind: 'alarm', label: '', on: 1, t: '', days: 0, dev: 'auto', rise: 1, hol: 0, skip: 0, snz: 5, rev: 4, in: 60000}, o.alarm || {t: '07:30', label: o.text}));
  if (/^alarm/.test(fn)) done(__view());
  if (fn === 'setModules') { Object.assign(last.modules, o); modBusy = false; busy = false; renderModules(last.modules); }
};
window.rpc = function (t, fn, args, ok) { __calls.push({fn: fn, args: args});
  ok(/7/.test(args[0].text) ? {ok: true, v: {kind: 'alarm', t: '07:30', days: 0, at: Date.now() + 10 * 3600000, label: '기상'}} : {ok: false, error: 'invalid_argument: x'}); };
token = 'x';
last = {modules: {note: 1, shortcuts: 1, alarm: 1, alarm_wake: 0, vim: 1, lock: 1, record: 0}};
ag.ready = true;
['login', 'boot'].forEach(function (id) { document.getElementById(id).hidden = true; });
['app', 'tabs'].forEach(function (id) { document.getElementById(id).hidden = false; });
selectView('community', false);
renderModules(last.modules);
"""

fails, passed = [], [0]


def check(ok, what):
    if ok:
        passed[0] += 1
    else:
        print('FAIL ' + what)
        fails.append(what)


def open_page(browser, width=900, query='', dark=False, lang='ko-KR'):
    ctx = browser.new_context(viewport={'width': width, 'height': 900}, color_scheme='dark' if dark else 'light', locale=lang)
    pg = ctx.new_page()
    pg.on('pageerror', lambda e: check(False, 'page error: %s' % e))
    pg.goto(URL + query)
    pg.wait_for_function("typeof alShow === 'function' && typeof start === 'function'")
    pg.evaluate(STUB)
    return ctx, pg


def shot(pg, name):
    if PICS:
        PICS.mkdir(parents=True, exist_ok=True)
        pg.wait_for_timeout(400)
        pg.screenshot(path=str(PICS / (name + '.png')), full_page=True)


def vis(pg, sel):
    return pg.evaluate("(function (e) { return !!e && e.getClientRects().length > 0; })(document.querySelector(%r))" % sel)


def calls(pg, fn):
    return pg.evaluate("__calls.filter(function (c) { return c.fn === '%s'; })" % fn)


def modules(browser):
    ctx, pg = open_page(browser)
    check(pg.evaluate("!document.querySelector('#home #noteCard') && !document.querySelector('#settings #scCard')"), '내 아이몬 has no 메모, 설정 no 바로가기')
    rows = pg.evaluate("Array.from(document.querySelectorAll('#mods [data-mod-row]')).map(function (r) { return r.dataset.modRow; })")
    check(rows[:3] == ['note', 'shortcuts', 'alarm'], 'the list starts with the three: %s' % rows)
    check('clip' not in rows, 'clip is no longer in the modules tab: %s' % rows)
    for k, card in (('note', 'noteCard'), ('shortcuts', 'scCard'), ('alarm', 'alarmCard')):
        pg.click('[data-mod-open=%s]' % k)
        check(vis(pg, '#' + card) and not vis(pg, '#modHome'), k + ': 열기 shows its page alone')
        check(sum(vis(pg, '#' + c) for c in ('noteCard', 'scCard', 'alarmCard')) == 1, k + ': one page at a time')
        check(pg.get_attribute('nav [data-view=community]', 'aria-current') == 'page', k + ': the tab stays 모듈')
        pg.evaluate("document.activeElement.blur()")
        {'note': lambda: pg.go_back(), 'shortcuts': lambda: pg.keyboard.press('Escape'), 'alarm': lambda: pg.click('#modBack')}[k]()
        pg.wait_for_timeout(150)
        check(vis(pg, '#modHome') and not vis(pg, '#modSub'), k + ': Back / Esc / 모듈 returns')
    pg.go_forward()
    pg.wait_for_timeout(150)
    check(vis(pg, '#modSub'), 'Forward opens it again')
    pg.click('nav [data-view=home]')
    pg.click('nav [data-view=community]')
    check(vis(pg, '#modHome'), 'the tab shows the list')
    # a module switched off elsewhere while its page is open
    pg.evaluate("showSection('note')")
    check(vis(pg, '#noteCard'), 'deep link: 메모')
    pg.evaluate("last.modules.note = 0; renderModules(last.modules)")
    check(vis(pg, '#modHome') and not vis(pg, '[data-mod-open=note]'), 'off: the page and 열기 are gone')
    pg.evaluate("showSection('note')")
    pg.wait_for_timeout(200)
    check(vis(pg, '#modHome') and pg.evaluate("document.querySelector('[data-mod-row=note]').classList.contains('hl')"), 'deep link of a module that is off: its row is lit')
    pg.evaluate("showSection('bubble')")
    check(vis(pg, '#settings'), 'deep link bubble: 설정')
    check(not calls(pg, 'noteDel') and not calls(pg, 'setSlots'), 'off writes no document')
    # the same page switched off after 열기 (a step in the history)
    pg.evaluate("selectView('community', false); last.modules.alarm = 1; renderModules(last.modules)")
    pg.click('[data-mod-open=alarm]')
    pg.evaluate("last.modules.alarm = 0; renderModules(last.modules); renderModules(last.modules)")
    pg.wait_for_timeout(200)
    check(vis(pg, '#modHome'), 'off after 열기: the list, still on this page')
    # a page left by a tab is not what 모듈 goes back to (지현)
    pg.evaluate("last.modules.note = last.modules.alarm = 1; renderModules(last.modules); modShow('')")
    pg.click('[data-mod-open=note]')
    pg.click('nav [data-view=home]')
    pg.click('nav [data-view=community]')
    pg.click('[data-mod-open=alarm]')
    pg.click('#modBack')
    pg.wait_for_timeout(200)
    check(vis(pg, '#modHome') and not vis(pg, '#noteCard'), '모듈 goes to the list, not to the page of before')
    # the library's lock leaves the pages alone
    pg.evaluate("last.modules.note = 1; showSection('note'); lockLibrary(true)")
    check(pg.evaluate("!document.getElementById('noteText').disabled"), 'a library change does not lock the notes')
    pg.evaluate("lockLibrary(false)")
    # clip settings live under 설정 -> 파일 보내기 (PC only)
    pg.click('nav [data-view=settings]')
    pg.evaluate("Object.assign(last.modules, {clip_hotkey: 'none', clip_link: 1}); renderModules(last.modules)")
    check(vis(pg, '#clipSetGroup') and pg.evaluate("document.querySelector('[data-mod=clip_link]').checked"), 'settings shows 파일 보내기 group with clip_link on')
    pg.evaluate("document.querySelector('[data-mod=clip_link]').click()")
    check(calls(pg, 'setModules')[-1]['args'][0] == {'clip_link': 0}, 'clip_link toggle sends setModules')
    pg.evaluate("document.querySelector('.keybtn[data-key=clip_hotkey]').click()")
    pg.keyboard.press('Control+Alt+KeyV')
    check(calls(pg, 'setModules')[-1]['args'][0] == {'clip_hotkey': 'Ctrl+Alt+V'}, 'clip_hotkey sets shortcut')
    pg.evaluate("PHONE = true; renderModules(last.modules)")
    check(not vis(pg, '#clipSetGroup'), 'phone hides PC-only 파일 보내기 settings')
    ctx.close()


def links(browser):
    for q, want, edit in (('&s=shortcuts&e=3', 'shortcuts', 3), ('&p=settings&s=shortcuts', 'shortcuts', 0), ('&s=alarm', 'alarm', 0), ('&s=note', 'note', 0)):
        ctx, pg = open_page(browser)
        pg.evaluate("last = null; wantSection = ''; start('#c=1%s', function () {})" % q)
        got = pg.evaluate("[selectedView, wantSection, wantEdit]")
        check(got == ['community', want, edit], 'link %s: %s' % (q, got))
        ctx.close()


def muted_today(browser):
    """오늘 꺼 둔 알람: mute, 다시 켜기, and the list empties by itself the next day."""
    ctx, pg = open_page(browser)
    pg.clock.install(time=datetime.datetime(2026, 3, 10, 6, 0))
    pg.evaluate("base = Date.now(); __alarms = __alarms.slice(0, 1); __alarms[0].days = 127; __alarms[0].in = 5400000; showSection('alarm')")
    shelf, row = '#alarmShelf ', '[data-al=a00000001] '
    check(not vis(pg, '#alarmShelf'), 'nothing muted: no list')
    first = pg.evaluate("alRegular(alFind('a00000001'), alNow())")
    pg.click(row + '[data-al-skip]')
    check(vis(pg, '#alarmShelf') and '07:30 · 기상' in pg.inner_text('#alarmShelf'), 'muted today is listed')
    pg.click('#alarmHead [data-al-skip]')   # tomorrow's ring too: not part of today
    check(pg.locator(shelf + 'li').count() == 1, "only today's ring")
    pg.click(shelf + '[data-al-unskip]')
    d = calls(pg, 'alarmSet')[-1]['args'][0]
    check(d['patch'] == {'skipNext': 0, 'skipAt': first} and not vis(pg, '#alarmShelf'), '다시 켜기 takes back that ring: %s' % d)
    check(pg.evaluate("alRegular(alFind('a00000001'), alNow())") == first, 'it rings today again')
    pg.click(row + '[data-al-skip] >> nth=0')
    check(pg.locator(shelf + 'li').count() == 1, 'muted again')
    pg.clock.set_system_time(datetime.datetime(2026, 3, 11, 7, 31))
    pg.wait_for_timeout(1500)   # the page looks once a second (its timer is from before the fake clock)
    check(not vis(pg, '#alarmShelf'), 'the next day, past its time: the list is empty')
    at = pg.evaluate("var x = Date.now() + 3600000; __alarms = [{id: 'a00000009', kind: 'alarm', label: '약', on: 0, t: '08:31', days: 0, at: x, dev: 'auto', rise: 1, hol: 0, skip: 0, snz: 5, rev: 1}]; alLoad(); x")
    pg.wait_for_selector(shelf + 'li')
    pg.click(shelf + '[data-al-unskip]')
    d = calls(pg, 'alarmSet')[-1]['args'][0]
    check(d['patch'] == {'skipNext': 0, 'skipAt': at} and not vis(pg, '#alarmShelf'), 'a one-time alarm off before its time today is listed and comes back: %s' % d)
    ctx.close()


def guard(browser):
    """잠결 끄기 방지: a switch in the editor; from 8 h before a ring the page offers no 끄기 and says where to do it."""
    ctx, pg = open_page(browser)
    pg.evaluate("__alarms = __alarms.slice(0, 1); __alarms[0].days = 127; __alarms[0].guard = 1; __alarms[0].hard = 2; __alarms[0].in = 10 * 3600000; showSection('alarm')")
    row = '[data-al=a00000001] '
    check(pg.locator(row + '[data-al-skip]').count() == 1 and pg.is_enabled(row + '[data-al-on]'), 'more than 8 h ahead: free')
    pg.click(row + '[data-al-edit]')
    check(pg.is_checked('#alGuard'), 'the editor shows the switch on')
    pg.select_option('#alHard', '1')
    check(not pg.is_checked('#alGuard'), 'no sums, no guard')
    pg.click('#alEdit .al-opt:has(#alGuard) .sw')
    check(pg.input_value('#alHard') == '2', 'guard asks the sums')
    pg.click('#alEdit [data-al-cancel]')
    pg.evaluate("__alarms[0].in = 3600000; alLoad()")
    check(pg.locator(row + '[data-al-skip]').count() == 0 and pg.locator('#alarmHead [data-al-skip]').count() == 0, 'locked: no 끄기')
    check(pg.is_disabled(row + '[data-al-on]') and '휴대폰에서' in pg.inner_text(row) and '휴대폰에서' in pg.inner_text('#alarmHead'), 'locked: says where')
    pg.click(row + '[data-al-menu]')
    check(pg.locator('#alDlg [data-al-pick=del], #alDlg [data-al-pick=off], #alDlg [data-al-pick=skip]').count() == 0 and pg.locator('#alDlg [data-al-pick=edit]').count() == 1, 'the menu: edit and copy only')
    pg.click('#alDlg [data-al-pick=close]')
    pg.click(row + '[data-al-edit]')
    check(pg.locator('#alEdit [data-al-del]').count() == 0, 'no delete in the editor')
    pg.click('#alEdit [data-al-cancel]')
    pg.click('[data-al-all="1"]')
    pg.click('#alDlg [data-al-pick=today]')
    pg.evaluate("window.__offUntil = Date.now() + 2 * 86400000; alLoad()")
    check('잠결 끄기 방지 알람' in pg.inner_text('#alarmOff'), 'all off names the ring that stays: ' + pg.inner_text('#alarmOff'))
    ctx.close()


def alarms(browser):
    ctx, pg = open_page(browser)
    pg.evaluate("showSection('alarm')")
    check(pg.inner_text('[data-al=a00000001] .al-time') == '07:30', 'the time')
    check('평일' in pg.inner_text('[data-al=a00000001] .al-sub') and '8시간 12분 뒤' in pg.inner_text('[data-al=a00000001] .al-sub'), 'days and how long: ' + pg.inner_text('[data-al=a00000001] .al-sub'))
    check(pg.inner_text('[data-al=a00000002] .al-time') in ('9:00', '8:59'), 'a timer counts down')
    check(pg.inner_text('[data-al=a00000003] .al-label') == '<b>약</b> 먹기', 'a label is text')
    check(pg.inner_text('#alarmPhone').endswith('폰에 예약됨'), 'the phone has it')
    pg.evaluate("__armed = 3; alLoad()")
    check(pg.inner_text('#alarmPhone').endswith('받지 못했어요'), 'the phone has not')
    # 알람 추가: no text field, the editor opens; a lost answer keeps the request id and what was picked
    check(pg.locator('#alarmCard input[type=text]').count() == 0, 'no alarm is added by typing')
    pg.click('#alarmNew')
    check(vis(pg, '#alEdit') and re.fullmatch(r'\d\d:00', pg.input_value('#alTime')), 'the button opens the editor on a time')
    pg.click('#alarmNew')
    check(not vis(pg, '#alEdit') and not calls(pg, 'alarmAdd'), 'pressed again it closes and adds nothing')
    pg.click('#alarmNew')
    pg.fill('#alTime', '07:30')
    pg.evaluate("__lose = true")
    pg.click('#alEdit button[type=submit]')
    check(vis(pg, '#alEdit') and pg.input_value('#alTime') == '07:30', 'a lost add keeps what was picked')
    pg.evaluate("__lose = false")
    pg.click('#alEdit button[type=submit]')
    adds = calls(pg, 'alarmAdd')
    check(len(adds) == 2 and adds[0]['args'][0]['req'] == adds[1]['args'][0]['req'] and adds[0]['args'][0]['tz'], 'the retry is the same request')
    check(adds[1]['args'][0]['alarm']['t'] == '07:30' and not vis(pg, '#alEdit'), 'added: the editor is closed')
    pg.evaluate("window.__was = __alarms; __alarms = Array.from({length: 30}, function (_, n) { return Object.assign({}, __was[0], {id: 'b' + n}); }); alLoad()")
    check(pg.is_disabled('#alarmNew') and '30' in pg.inner_text('#alarmHint'), 'thirty: the button is off and says why')
    pg.evaluate("__alarms = __was; alLoad()")
    check(pg.is_enabled('#alarmNew') and not vis(pg, '#alarmHint'), 'fewer: on again')
    pg.evaluate("window.__told = 0; window.AimonApp = {alarmsChanged: function () { __told++; }}")
    pg.click('[data-al-quick="25"]')
    check(pg.evaluate("__told") == 1, "the phone's app hears of a change")
    pg.evaluate("delete window.AimonApp")
    check(calls(pg, 'alarmAdd')[-1]['args'][0]['alarm'] == {'kind': 'timer', 'mins': 25}, 'a quick timer')
    check(calls(pg, 'alarmAdd')[-1]['args'][0]['req'] != adds[0]['args'][0]['req'], 'a new request')
    last_set = lambda: calls(pg, 'alarmSet')[-1]['args'][0]
    pg.evaluate("__alarms = __alarms.slice(0, 3); alLoad()")   # without the added ones: the headline is a00000001
    row = '[data-al=a00000001] '
    # one touch turns off just the next ring; the button names its day, the undo bar says what rings next
    first = pg.evaluate("alRegular(alFind('a00000001'), alNow())")
    name = pg.evaluate("alOffName(%d, alNow())" % first)
    check(name.endswith('끄기') and pg.inner_text(row + '[data-al-skip]') == name, 'the button names the day: %s' % name)
    check(pg.inner_text('#alarmHead strong').startswith('다음 알람') and '뒤' in pg.inner_text('#alLeft'), 'the headline: ' + pg.inner_text('#alarmHead'))
    pg.click(row + '[data-al-skip]')
    d = last_set()
    check(d['patch'] == {'skipNext': 1, 'skipAt': first} and d['w'] > 0 and d['req'], 'one ring off, with the press time: %s' % d)
    check(pg.locator(row + 's').count() == 1 and pg.locator(row + '[data-al-unskip]').count() == 1, 'struck through with 되돌리기')
    check('알람을 껐어요 · 다음은' in pg.inner_text('#msg'), 'the undo bar says what rings next: ' + pg.inner_text('#msg'))
    pg.click('#undoBtn')
    check(last_set()['patch'] == {'skipNext': 0, 'skipAt': first} and not pg.locator(row + 's').count(), 'undo takes back that ring only, never on:1')
    # 끄기 on the headline, twice: two rings are left out and both are listed
    pg.click('#alarmHead [data-al-skip]')
    pg.click('#alarmHead [data-al-skip]')
    check(pg.locator(row + 's').count() == 2, 'every left-out ring is listed')
    pg.click(row + '[data-al-unskip] >> nth=0')
    pg.click(row + '[data-al-unskip] >> nth=0')
    check(pg.locator(row + 's').count() == 0, 'and taken back')
    # a change the alarm has moved past: said, not sent again
    pg.evaluate("__stale = true")
    n = len(calls(pg, 'alarmSet'))
    pg.click(row + '[data-al-skip]')
    pg.wait_for_timeout(200)
    check('끄지 않았어요' in pg.inner_text('#msg') and len(calls(pg, 'alarmSet')) == n + 1 and pg.is_enabled(row + '[data-al-skip]'), 'stale: said once, the button is back')
    pg.evaluate("__stale = false")
    # the switch of a repeating alarm asks first
    pg.click(row + '.sw')
    check(vis(pg, '#alDlg') and pg.is_checked(row + '[data-al-on]') and len(calls(pg, 'alarmSet')) == n + 1, 'asked, nothing sent yet')
    check([pg.locator('#alDlg [data-al-pick=%s]' % k).count() for k in ('skip', 'days', 'off', 'del')] == [1, 1, 1, 0], 'just this day / some days / keep it off')
    pg.keyboard.press('Escape')
    check(not vis(pg, '#alDlg') and len(calls(pg, 'alarmSet')) == n + 1, 'Esc: nothing changed')
    # off for some days, the paused row, 다시 켜기 and its switch
    pg.click(row + '.sw')
    pg.click('#alDlg [data-al-pick=days]')
    check('부터 다시 울려요' in pg.inner_text('#alDlg'), 'each choice says from which day it rings')
    pg.click('#alDlg [data-al-pick=to] >> nth=0')
    check(last_set()['patch'] == {'pauseTo': pg.evaluate("alPlus(3)")} and last_set()['tz'], 'three days: %s' % last_set())
    check('부터 다시 울려요' in pg.inner_text(row + '.al-q') and not pg.is_checked(row + '[data-al-on]'), 'paused row: ' + pg.inner_text('[data-al=a00000001]'))
    pg.click('#undoBtn')
    check(last_set()['patch'] == {'pauseTo': ''} and pg.is_checked(row + '[data-al-on]'), 'undo of a pause')
    pg.click(row + '.sw')
    pg.click('#alDlg [data-al-pick=days]')
    pg.click('#alDlg [data-al-pick=date]')
    pg.fill('#alDlgDay', pg.evaluate("alPlus(10)"))
    pg.click('#alDlg [data-al-pick=picked]')
    check(last_set()['patch'] == {'pauseTo': pg.evaluate("alPlus(10)")}, 'until a picked day')
    pg.click(row + '.sw')
    check(last_set()['patch'] == {'pauseTo': ''}, "a paused alarm's switch turns it back on")
    pg.click(row + '.sw')
    pg.click('#alDlg [data-al-pick=off]')
    check(last_set()['patch'] == {'on': 0}, 'keep it off')
    pg.click('#undoBtn')
    check(last_set()['patch'] == {'on': 1}, 'and its undo')
    # the menu: right click on a row, or its button
    pg.click(row + '.al-main', button='right')
    check(vis(pg, '#alDlg') and all(pg.locator('#alDlg [data-al-pick=%s]' % k).count() == 1 for k in ('skip', 'days', 'off', 'edit', 'copy', 'del')), 'right click: every choice')
    pg.click('#alDlg [data-al-pick=copy]')
    a = calls(pg, 'alarmAdd')[-1]['args'][0]['alarm']
    check(a['t'] == '07:30' and a['days'] == 31 and a['label'] == '기상', '복사: %s' % a)
    pg.evaluate("__alarms.pop(); alLoad()")
    pg.click('[data-al=a00000003] .sw')
    check(last_set()['patch'] == {'on': 1}, 'the switch')
    # all alarms off: the choices, the bar with the first ring after, 다시 켜기 and undo
    pg.click('#alarmOff [data-al-all="1"]')
    pg.click('#alDlg [data-al-pick=today]')
    d = calls(pg, 'alarmOff')[-1]['args'][0]
    check(d['on'] == 1 and 'to' not in d and d['tz'] and d['req'] and d['w'] > 0, 'today only: one call without a date: %s' % d)
    check('모든 알람이 꺼져 있어요' in pg.inner_text('#alarmOff') and '부터 울려요' in pg.inner_text('#alarmOff'), 'the bar names the first ring after: ' + pg.inner_text('#alarmOff'))
    check('모든 알람이 꺼져 있어요' in pg.inner_text(row + '.al-q') and pg.locator('#alarmList [data-al-all]').count() == 0, 'each row says it, with no 다시 켜기 on a row')
    pg.click('#undoBtn')
    check(calls(pg, 'alarmOff')[-1]['args'][0]['on'] == 0 and vis(pg, '#alarmOff [data-al-all="1"]'), 'undo of all off')
    pg.click('#alarmOff [data-al-all="1"]')
    pg.click('#alDlg [data-al-pick=to] >> nth=2')
    check(calls(pg, 'alarmOff')[-1]['args'][0]['to'] == pg.evaluate("alPlus(7)"), 'a week: %s' % calls(pg, 'alarmOff')[-1])
    pg.click(row + '.al-main', button='right')
    pg.click('#alDlg [data-al-pick=copy]')
    check('모든 알람이 꺼져 있어요' in pg.inner_text('#msg') and pg.inner_text('#undoBtn') == '다시 켜기', 'a copy under all-off says so, with 다시 켜기: ' + pg.inner_text('#msg'))
    n = len(calls(pg, 'alarmOff'))
    pg.click('#undoBtn')
    check(len(calls(pg, 'alarmOff')) == n + 1 and calls(pg, 'alarmOff')[-1]['args'][0]['on'] == 0, 'and it turns all back on')
    pg.evaluate("__alarms.pop(); alLoad()")
    pg.click('#alarmOff [data-al-all="1"]')
    pg.click('#alDlg [data-al-pick=today]')
    pg.click('#alarmOff [data-al-all="0"]')
    check(calls(pg, 'alarmOff')[-1]['args'][0]['on'] == 0, '다시 켜기')
    pg.evaluate("__offUntil = Date.now() + 1500; alLoad()")
    check(pg.locator('#alarmOff [data-al-all="0"]').count() == 1, 'the page shows an off made on another device')
    pg.wait_for_timeout(2800)   # the page looks once a second
    check(pg.locator('#alarmOff [data-al-all="1"]').count() == 1, 'it ends by itself: the button is back with no call')
    # the editor: day presets and the 2 hour notice
    pg.click('[data-al-edit=a00000001]')
    pg.click('[data-al-preset="96"]')
    check(pg.locator('[data-al-day][aria-pressed="true"]').count() == 2 and pg.locator('#alPre option[value="120"]').count() == 1, '주말 and 2시간 전')
    pg.keyboard.press('Escape')
    # the editor sends only what changed, keeps what is typed, Esc closes it and not the page
    pg.click('[data-al-edit=a00000001]')
    pg.fill('#alLabel', '출근')
    pg.evaluate("alLoad()")
    check(pg.input_value('#alLabel') == '출근', 'a poll keeps what is typed')
    # a snapshot that changes another row must not take the focus off a row's switch (it fell to BODY)
    pg.focus('[data-al-on=a00000003]')
    pg.evaluate("__alarms[1].label = '라면 둘'; alLoad()")
    check('라면 둘' in pg.inner_text('[data-al=a00000002]'), 'the other row was redrawn')
    check(pg.evaluate("document.activeElement.dataset.alOn") == 'a00000003', 'focus stays on the switch: %s' % pg.evaluate("document.activeElement.tagName"))
    pg.evaluate("__alarms[1].label = ''; alLoad()")
    # a control that is gone is not replaced by the same-named control of another row (a queued Enter would press the wrong 삭제)
    pg.evaluate("document.body.insertAdjacentHTML('beforeend', '<div id=\"twoRows\"></div>')")
    pg.evaluate("stableHtml('twoRows', '<p><b>A</b><button>삭제</button></p><p><b>B</b><button>삭제</button></p>')")
    pg.focus('#twoRows p:nth-child(2) button')
    pg.evaluate("stableHtml('twoRows', '<p><b>A</b><button>삭제</button></p>')")
    at = pg.evaluate("document.activeElement.tagName + ':' + (document.activeElement.id || '')")
    check(at.startswith('DIV:') and pg.evaluate("document.activeElement.id") == 'twoRows', 'a gone button hands focus to its box, not to the other 삭제 (%s)' % at)
    # never to a text field in the box (it would raise the phone's keyboard)
    pg.evaluate("stableHtml('twoRows', '<input id=\"tf\" type=\"text\"><button>x</button>')")
    pg.focus('#twoRows button')
    pg.evaluate("stableHtml('twoRows', '<input id=\"tf\" type=\"text\">')")
    check(pg.evaluate("document.activeElement.id") == 'twoRows', 'a gone button never hands focus to a text field (%s)' % pg.evaluate("document.activeElement.id"))
    pg.evaluate("document.getElementById('twoRows').remove()")
    pg.click('[data-al-day="5"]')
    pg.click('#alEdit button[type=submit]')
    check(calls(pg, 'alarmSet')[-1]['args'][0]['patch'] == {'label': '출근', 'days': 63}, 'only the changes: %s' % calls(pg, 'alarmSet')[-1])
    pg.click('[data-al-edit=a00000001]')
    pg.keyboard.press('Escape')
    check(not vis(pg, '#alEdit') and vis(pg, '#alarmCard'), 'Esc closes the editor only')
    n = len(calls(pg, 'alarmSet'))
    pg.click('[data-al-edit=a00000001]')
    pg.click('#alEdit button[type=submit]')
    check(len(calls(pg, 'alarmSet')) == n, 'nothing changed: nothing sent')
    # a new one; a past date is refused
    pg.click('#alarmNew')
    pg.fill('#alTime', '00:00')
    pg.evaluate("document.getElementById('alDate').value = alDate(Date.now())")
    pg.click('#alEdit button[type=submit]')
    check(vis(pg, '#alEdit'), 'a past time is refused')
    pg.evaluate("document.getElementById('alDate').value = ''")
    pg.click('#alEdit button[type=submit]')
    a = calls(pg, 'alarmAdd')[-1]['args'][0]
    check(a['alarm']['t'] == '00:00' and a['alarm']['days'] == 0 and 'at' not in a['alarm'], 'a new alarm: %s' % a)
    # delete with 되돌리기
    def delete(i):
        pg.click('[data-al=%s] [data-al-menu]' % i)
        pg.click('#alDlg [data-al-pick=del]')
    delete('a00000001')
    check(not vis(pg, '[data-al=a00000001]') and not calls(pg, 'alarmDel'), 'deleted from the list, not yet on the server')
    pg.click('#undoBtn')
    check(vis(pg, '[data-al=a00000001]'), '되돌리기')
    delete('a00000001')
    pg.evaluate("alDelNow()")
    check([c['args'][0]['id'] for c in calls(pg, 'alarmDel')] == ['a00000001'], 'then on the server')
    # 지현's review of 77cdd1c: a change that fails shows the truth, a lost add is not taken for a repeat later, an old answer loses
    pg.evaluate("__lose = true")
    pg.click('[data-al=a00000003] .sw')
    sw = pg.evaluate("(function (e) { return [e.checked, e.disabled]; })(document.querySelector('[data-al-on=a00000003]'))")
    check(sw == [True, False], 'a switch that failed is back: %s' % sw)
    pg.click('[data-al-quick="5"]')
    lost = calls(pg, 'alarmAdd')[-1]['args'][0]['req']
    pg.evaluate("__lose = false; alLoad()")
    pg.click('[data-al-quick="5"]')
    check(calls(pg, 'alarmAdd')[-1]['args'][0]['req'] != lost, 'after a new list the same quick timer is a new request')
    pg.evaluate("alView({now: Date.now(), seq: 4, items: []})")
    check(pg.evaluate("al.v.items.length > 0"), 'an older answer is ignored')
    pg.click('[data-al-edit=a00000002]')
    check(pg.input_value('#alMins') == '10' and pg.input_value('#alSecs') == '0', 'the timer editor')
    pg.fill('#alLabel', '라면')
    pg.evaluate("__lose = true")
    pg.click('[data-al=a00000003] .sw')
    pg.wait_for_function("(function (e) { return e && e.checked && !e.disabled; })(document.querySelector('[data-al-on=a00000003]'))", timeout=3000)   # the rollback itself, not a pause
    check(pg.input_value('#alLabel') == '라면' and pg.evaluate("document.querySelector('[data-al-on=a00000003]').checked"), 'a failure elsewhere keeps what is typed')
    pg.evaluate("__lose = false")
    pg.click('#alEdit button[type=submit]')
    check(calls(pg, 'alarmSet')[-1]['args'][0]['patch'] == {'label': '라면'}, 'a timer whose length is the same is not started again')
    pg.click('[data-al-edit=a00000002]')
    pg.fill('#alMins', '1')
    pg.fill('#alSecs', '30')
    pg.click('#alEdit button[type=submit]')
    check(calls(pg, 'alarmSet')[-1]['args'][0]['patch'] == {'mins': 1.5}, 'a timer with seconds')
    pg.click('[data-al=a00000003] .sw')
    pg.click('[data-al-edit=a00000003]')
    pg.fill('#alTime', '22:00')
    pg.click('#alEdit button[type=submit]')
    check(calls(pg, 'alarmSet')[-1]['args'][0]['patch'] == {'t': '22:00', 'on': 1}, 'a new time switches an alarm on: %s' % calls(pg, 'alarmSet')[-1])
    # ringing
    pg.evaluate("__alarms.forEach(function (i) { if (i.id !== 'a00000002') delete i.in; })")
    pg.evaluate("__alarms[0].in = -2000; base = Date.now(); alLoad()")
    pg.wait_for_timeout(1300)
    check([pg.locator('[data-al-mins="%d"]' % n).count() for n in (5, 10, 15, 30)] == [1, 1, 1, 1], 'snooze lengths at the ring')
    pg.click('[data-al-mins="15"]')
    d = calls(pg, 'alarmDone')[-1]['args'][0]
    check(d['act'] == 'snooze' and d['mins'] == 15, '15 minutes: %s' % d)
    pg.click('[data-al-done=stop]')
    d = calls(pg, 'alarmDone')[-1]['args'][0]
    check(d['act'] == 'stop' and d['at'] > 0 and d['id'] == 'a00000002', 'a ringing timer is stopped from the page')
    # 문제 풀고 끌기 while it rings: no 끄기 and no snooze, only why
    pg.evaluate("__alarms[0].hard = 2; __alarms[0].on = 1; __alarms[0].kind = 'alarm'; __alarms[0].in = -2000; base = Date.now(); alLoad()")
    hard = '[data-al=%s]' % pg.evaluate("__alarms[0].id")
    check('문제를 풀어야 꺼져요' in pg.inner_text(hard) and not pg.locator(hard + ' [data-al-done]').count(), 'a ringing 문제 풀고 끌기: ' + pg.inner_text(hard))
    # signed out: nothing of it stays
    pg.evaluate("clearCommunity()")
    check(pg.evaluate("al.v === null && document.getElementById('alarmList').children.length === 0"), 'signed out: cleared')
    ctx.close()


CLOCK_STUB = """
window.__ck = {seq: 10, swrev: 0, cities: ['Asia/Tokyo'], sw: {on: 0, start: 0, acc: 0, laps: []}};
window.__ckView = function () { return {now: Date.now(), seq: __ck.seq, cities: __ck.cities.slice(), sw: JSON.parse(JSON.stringify(__ck.sw)), swrev: __ck.swrev}; };
window.__prevCall = window.call;
window.call = function (fn, args, done, refused, lost) {
  if (fn !== 'clock' && fn !== 'clockSet') return __prevCall(fn, args, done, refused, lost);
  __calls.push({fn: fn, args: JSON.parse(JSON.stringify(args))});
  if (window.__lose) { if (lost) lost(); return; }
  var o = args[0] || {}, out;
  if (fn === 'clockSet') {
    if (o.sw !== undefined && o.baseSwRev !== __ck.swrev) { out = __ckView(); out.stored = false; done(out); return; }
    if (o.cities) __ck.cities = o.cities.slice();
    if (o.sw) { __ck.sw = o.sw; __ck.swrev++; }
    __ck.seq++;
    out = __ckView(); out.stored = true; done(out); return;
  }
  done(__ckView());
};
0;
"""


def clocks(browser):
    """the 스톱워치 and 세계 시계 cards (the server's clock / clockSet, faked) and the 밀어서 끄기 option"""
    ctx, pg = open_page(browser, 360)
    pg.evaluate(CLOCK_STUB)
    pg.evaluate("showSection('alarm')")
    pg.wait_for_function("document.querySelector('#wcList [data-ck-del]')")
    check(pg.inner_text('#swTime') == '0:00.00' and pg.is_enabled('#swGo') and pg.is_disabled('#swLap') and pg.is_disabled('#swReset'), 'a stopped stopwatch')
    rows = pg.inner_text('#wcList')
    check('Tokyo' in rows and 'UTC+9' in rows, 'the cities: %s' % rows)
    check(pg.evaluate("document.documentElement.scrollWidth <= 360"), 'no sideways scroll at 360 px')
    check(pg.evaluate("document.activeElement.tagName !== 'INPUT'"), 'no field is focused by itself: ' + pg.evaluate("document.activeElement.tagName + '#' + document.activeElement.id"))
    pg.click('#swGo')
    c = calls(pg, 'clockSet')[-1]['args'][0]
    check(c['sw']['on'] == 1 and c['baseSwRev'] == 0 and c['sw']['laps'] == [] and len(c['req']) >= 8, 'start: %s' % c)
    check(pg.get_attribute('#swGo', 'data-ck-sw') == 'stop' and pg.is_enabled('#swLap'), 'the button is 중지 and 랩 can be pressed')
    pg.wait_for_timeout(450)
    check(pg.inner_text('#swTime') != '0:00.00', 'it counts: ' + pg.inner_text('#swTime'))
    pg.click('#swLap')
    c = calls(pg, 'clockSet')[-1]['args'][0]
    check(len(c['sw']['laps']) == 1 and c['sw']['laps'][0] > 0 and c['baseSwRev'] == 1, 'a lap is the elapsed time: %s' % c)
    check(pg.locator('#swLaps li').count() == 1, 'one lap row')
    # another device pressed first: the server answers stored:false with its state and the press is made again on it
    pg.evaluate("__ck.sw = {on: 0, start: 0, acc: 5000, laps: [1000]}; __ck.swrev = 5; __ck.seq++")
    n = len(calls(pg, 'clockSet'))
    pg.click('#swReset')
    sent = calls(pg, 'clockSet')[n:]
    check(len(sent) == 2 and sent[0]['args'][0]['baseSwRev'] == 2 and sent[1]['args'][0]['baseSwRev'] == 5, 'tried again on the newer state: %s' % [s['args'][0].get('baseSwRev') for s in sent])
    check(sent[0]['args'][0]['req'] == sent[1]['args'][0]['req'], 'the same request id')
    check(pg.evaluate("__ck.sw.acc === 0 && __ck.sw.laps.length === 0 && __ck.sw.on === 0"), 'reset on the server')
    check(pg.inner_text('#swTime') == '0:00.00' and pg.locator('#swLaps li').count() == 0, 'reset shows')
    # a press that does not reach the server is taken back
    pg.evaluate("__lose = true")
    pg.click('#swGo')
    check(pg.get_attribute('#swGo', 'data-ck-sw') == 'start', 'a press that was lost is back')
    pg.evaluate("__lose = false")
    # cities: a search, the first result is added, the typed text goes, a lost add brings it back
    pg.fill('#wcText', 'seo')
    check(pg.locator('#wcList [data-ck-add]').count() == 1 and pg.get_attribute('#wcList [data-ck-add]', 'data-ck-add') == 'Asia/Seoul', 'a search finds Seoul')
    pg.click('#wcList [data-ck-add]')
    check(calls(pg, 'clockSet')[-1]['args'][0]['cities'] == ['Asia/Tokyo', 'Asia/Seoul'], 'a city added')
    check(pg.input_value('#wcText') == '' and 'Seoul' in pg.inner_text('#wcList'), 'the box is empty and the city is in the list')
    pg.evaluate("__lose = true")
    pg.fill('#wcText', 'london')
    pg.press('#wcText', 'Enter')
    check(pg.input_value('#wcText') == 'london', 'a lost add keeps what was typed')
    pg.evaluate("__lose = false; document.getElementById('wcText').value = ''; ck.query = ''; ckDraw()")
    pg.click('[data-ck-del="Asia/Tokyo"]')
    check(calls(pg, 'clockSet')[-1]['args'][0]['cities'] == ['Asia/Seoul'], 'a city taken off')
    # the 밀어서 끄기 option: on when the account has no value, off sends 0 and shows the plain button
    pg.evaluate("selectView('community', false); modShow(''); last.modules.alarm = 1; delete last.modules.alarm_slide; renderModules(last.modules)")
    check(pg.evaluate("document.querySelector('[data-mod=alarm_slide]').checked") and vis(pg, '.sl-track'), 'alarm_slide is on by default')
    pg.click('label.sw:has([data-mod=alarm_slide])')
    check(calls(pg, 'setModules')[-1]['args'][0] == {'alarm_slide': 0} and vis(pg, '.sl-btn') and not vis(pg, '.sl-track'), 'off: %s' % calls(pg, 'setModules')[-1])
    # signed out: nothing of it stays
    pg.evaluate("clearCommunity()")
    check(pg.evaluate("ck.v === null && ck.q.length === 0 && document.getElementById('wcList').children.length === 0"), 'signed out: cleared')
    ctx.close()


def real(browser):
    """the alarm page against the real server code (tools/web_test_api.mjs: this machine, a throwaway account)"""
    api = subprocess.Popen(['node', str(Path(__file__).resolve().parent / 'web_test_api.mjs')], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, encoding='utf-8')
    try:
        srv = json.loads(next(line for line in api.stdout if line.startswith('{"url"')))   # past the service's own log
        ctx = browser.new_context(viewport={'width': 900, 'height': 900}, locale='ko-KR', timezone_id='Asia/Seoul')
        ctx.add_init_script("Object.defineProperty(window, 'AIMON_API', { value: %r, writable: false });" % srv['url'])
        pg = ctx.new_page()
        pg.on('pageerror', lambda e: check(False, 'real: page error: %s' % e))
        pg.goto(URL + '#c=' + srv['code'] + '&s=alarm')
        pg.wait_for_selector('#alarmCard', state='visible', timeout=15000)
        check(not vis(pg, '#communityTitle') and vis(pg, '#modBack'), 'real: the 모듈 button is the title')
        pg.click('dialog[open] button:has-text("보내지 않을래요")')   # a new account is asked about reports
        pg.wait_for_function('!!al.v')
        item = lambda: pg.evaluate("al.v.items.filter(function (i) { return i.label === '기상'; })[0]")
        idle = lambda: pg.wait_for_function("!al.adding && !al.loading")
        until = lambda js: pg.wait_for_function(js, timeout=8000)
        pg.click('#alarmNew')
        pg.fill('#alTime', '07:30')
        pg.fill('#alLabel', '기상')
        for n in range(5):
            pg.click('[data-al-day="%d"]' % n)
        pg.click('#alEdit button[type=submit]')
        until("al.v.items.length === 1")
        idle()
        i = item()
        check(i and i['t'] == '07:30' and i['days'] == 31 and i['on'] == 1 and len(i['fires']) > 1, 'real: added by the button: %s' % i)
        check('07:30' in pg.inner_text('#alarmList') and '뒤' in pg.inner_text('#alarmList .al-sub'), 'real: in the list')
        # edit
        pg.click('[data-al-edit]')
        pg.fill('#alTime', '08:15')
        pg.select_option('#alSnz', '10')
        pg.click('[data-al-day="5"]')
        pg.click('#alEdit button[type=submit]')
        until("al.v.items[0].t === '08:15'")
        i = item()
        check(i['days'] == 63 and i['snz'] == 10 and not vis(pg, '#alEdit'), 'real: edited: %s' % i)
        # skip the next one and take it back
        first = i['fires'][0]
        pg.click('#alarmList [data-al-skip]')
        until("al.v.items[0].fires[0] > %d" % first)
        check(pg.locator('#alarmList s').count() == 1 and item()['skips'] == [first], 'real: the next one left out')
        pg.click('#undoBtn')
        until("al.v.items[0].fires[0] === %d" % first)
        # some days off and back
        pg.click('#alarmList .sw')
        pg.click('#alDlg [data-al-pick=days]')
        pg.click('#alDlg [data-al-pick=to] >> nth=1')
        until("al.v.items[0].pause > 0 && al.v.items[0].fires.length > 0")
        check(item()['fires'][0] >= item()['pause'] and '부터 다시 울려요' in pg.inner_text('#alarmList'), 'real: paused for a week')
        pg.click('#alarmList [data-al-back]')
        until("!al.v.items[0].pause && al.v.items[0].fires[0] === %d" % first)
        # all off and back
        pg.click('#alarmOff [data-al-all="1"]')
        pg.click('#alDlg [data-al-pick=to] >> nth=0')
        until("al.v.off > 0")
        check(item()['fires'][0] >= pg.evaluate("al.v.off") and '부터 울려요' in pg.inner_text('#alarmOff'), 'real: all alarms off')
        pg.click('#alarmOff [data-al-all="0"]')
        until("!al.v.off && al.v.items[0].fires[0] === %d" % first)
        # off and on
        pg.click('#alarmList .sw')
        pg.click('#alDlg [data-al-pick=off]')
        until("al.v.items[0].on === 0 && !al.v.items[0].fires.length")
        pg.click('#alarmList .sw')
        until("al.v.items[0].on === 1 && al.v.items[0].fires.length > 0")
        check(True, 'real: off and on')
        # a once alarm: the editor's date
        pg.click('#alarmNew')
        pg.fill('#alTime', '09:00')
        pg.fill('#alLabel', '병원')
        day = pg.evaluate("alDate(Date.now() + 3 * 86400000)")
        pg.fill('#alDate', day)
        pg.click('#alEdit button[type=submit]')
        until("al.v.items.length === 2")
        check(pg.evaluate("al.v.items.some(function (i) { return i.label === '병원' && alDate(i.fires[0]) === '%s' && new Date(i.fires[0]).getHours() === 9; })" % day), 'real: a once alarm on its date')
        idle()
        # a timer, stopped and deleted with 되돌리기
        pg.click('[data-al-quick="10"]')
        until("al.v.items.some(function (i) { return i.kind === 'timer'; })")
        idle()
        tid = pg.evaluate("al.v.items.filter(function (i) { return i.kind === 'timer'; })[0].id")
        check(pg.inner_text('[data-al=%s] .al-time' % tid) in ('10:00', '9:59', '9:58'), 'real: the timer counts down: ' + pg.inner_text('[data-al=%s] .al-time' % tid))
        pg.click('[data-al=%s] [data-al-menu]' % tid)
        pg.click('#alDlg [data-al-pick=del]')
        check(not vis(pg, '[data-al=%s]' % tid), 'real: deleted from the list')
        pg.click('#undoBtn')
        check(vis(pg, '[data-al=%s]' % tid), 'real: 되돌리기')
        pg.evaluate("alLoad()")
        idle()
        check(pg.evaluate("!!alFind('%s')" % tid), 'real: an undone delete never reached the server')
        pg.click('[data-al=%s] [data-al-menu]' % tid)
        pg.click('#alDlg [data-al-pick=del]')
        until("al.v.items.length === 2 && !al.del")   # the undo time (6 s) goes by
        check(True, 'real: deleted on the server')
        # the module's switch keeps the alarms
        pg.click('#modBack')
        pg.click('[data-mod-row=alarm] .item .sw')
        pg.wait_for_selector('[data-mod-open=alarm]', state='detached')
        pg.wait_for_function('!modBusy')
        pg.click('[data-mod-row=alarm] .item .sw')
        pg.click('[data-mod-open=alarm]')
        pg.wait_for_function('!!al.v && !al.loading')
        check(pg.evaluate("al.v.items.length") == 2, 'real: off and on again keeps the alarms')
        check(pg.evaluate("bbParse('').order.join()").endswith('note,alarm,dismiss'), "real: the bubble's order")
        ctx.close()
    finally:
        api.stdin.close()   # it stops by itself
        try:
            api.wait(10)
        except subprocess.TimeoutExpired:
            api.kill()


def icons(browser):
    """every icon the 모듈 tab shows is in the icon font's subset (icon_names in web.html), or it shows as a broken letter"""
    page = (Path(__file__).resolve().parent.parent / 'server' / 'web.html').read_text(encoding='utf-8')
    have = set(re.search(r'icon_names=([a-z0-9_,]+)', page).group(1).split(','))
    ctx, pg = open_page(browser)
    used = set()
    for step in ("", "showSection('note')", "showSection('shortcuts')", "showSection('alarm')", "alEdit('new')", "__armed = 0; alLoad()",
                 "alEndEdit(); __alarms[0].skip = Date.now() + 9e7; alLoad()"):
        pg.evaluate(step or "0")
        used |= set(pg.evaluate("Array.from(document.querySelectorAll('#community .ms')).map(function (e) { return e.textContent; })"))
    check(not used - have, 'icons outside the font: %s' % sorted(used - have))
    ctx.close()


def looks(browser):
    for width, dark, lang in ((360, False, 'ko-KR'), (360, True, 'en-US'), (360, False, 'ja-JP'), (1000, False, 'ko-KR'), (1000, True, 'en-US')):
        name = '%d-%s-%s' % (width, lang[:2], 'dark' if dark else 'light')
        ctx, pg = open_page(browser, width, dark=dark, lang=lang)
        wide = "document.documentElement.scrollWidth <= %d" % width
        shot(pg, 'list-' + name)
        check(pg.evaluate(wide), name + ': the list fits')
        pg.evaluate("showSection('alarm')")
        check(pg.evaluate(wide), name + ': the alarms fit')
        shot(pg, 'alarm-' + name)
        pg.click('[data-al-edit=a00000001]')
        check(pg.evaluate(wide), name + ': the editor fits')
        shot(pg, 'edit-' + name)
        gaps = pg.evaluate("(function (c, r) { return [r.left, document.documentElement.clientWidth - r.right]; })(0, document.getElementById('alarmCard').getBoundingClientRect())")
        check(abs(gaps[0] - gaps[1]) <= 1, name + ': the gaps are even %s' % gaps)
        if lang != 'ko-KR':
            text = pg.evaluate("document.getElementById('community').innerText.replace(/기상|약|먹기/g, '')")
            check(not any('가' <= ch <= '힣' for ch in text), name + ': no Korean left: ' + ''.join(ch for ch in text if '가' <= ch <= '힣'))
        ctx.close()


def snip(browser):
    # 캡처, the snipping tool of 화면 녹화: its rows sit in the record card, off with the record module
    ctx, pg = open_page(browser)
    opts = "Array.from(document.querySelectorAll('[data-mod=snip_mode] option')).map(function (o) { return o.value + ':' + o.textContent; })"
    check(not vis(pg, '[data-mod=snip_mode]'), 'record off: no 캡처 rows')
    pg.evaluate("last.modules.record = 1; Object.assign(last.modules, {snip_hotkey: 'Ctrl+Alt+S', snip_mode: 'rect', snip_save: 1, record_mode: 'ask', record_fps: 30, record_audio: 1, record_cursor: 1}); renderModules(last.modules)")
    got = pg.evaluate(opts)
    check(got == ['rect:사각형', 'free:자유형', 'window:창', 'screen:전체 화면'], 'the PC offers four modes: %s' % got)
    check(pg.evaluate("document.querySelector('[data-mod=snip_mode]').value") == 'rect', 'rect is selected')
    lefts = pg.evaluate("""(function () {
        var seen = [{}, {}], cells = document.querySelectorAll('[data-mod-row=record] .opts > :not(.opts-h)');
        cells.forEach(function (e, i) { seen[i % 2][Math.round(e.getBoundingClientRect().left)] = 1; });
        return [cells.length].concat(seen.map(function (o) { return Object.keys(o).length; }));
    })()""")
    check(lefts == [24, 1, 1], 'the record card is one column of labels and one of controls (12 rows on a PC: the voice rows are 마이크 녹음, 크기, 트랙, 품질): %s' % lefts)
    check(pg.evaluate("document.querySelector('.keybtn[data-key=snip_hotkey]').textContent") == 'Ctrl+Alt+S', 'the hotkey shows')
    check(pg.evaluate("document.querySelector('[data-mod=snip_save]').checked"), 'the file is saved by default')
    pg.select_option('[data-mod=snip_mode]', 'free')
    c = calls(pg, 'setModules')
    check(c and c[-1]['args'][0] == {'snip_mode': 'free'}, 'picking a mode sends that key only: %s' % (c[-1]['args'] if c else None))
    pg.evaluate("document.querySelector('[data-mod=snip_save]').click()")
    c = calls(pg, 'setModules')
    check(c[-1]['args'][0] == {'snip_save': 0}, 'the file switch sends snip_save 0: %s' % c[-1]['args'])
    pg.evaluate("document.querySelector('.keybtn[data-key=snip_hotkey]').click()")
    pg.keyboard.press('Control+Alt+KeyD')
    c = calls(pg, 'setModules')
    check(c[-1]['args'][0] == {'snip_hotkey': 'Ctrl+Alt+D'}, 'a new hotkey is sent: %s' % c[-1]['args'])
    # a document of an older PC has none of the keys: the defaults show
    pg.evaluate("['snip_hotkey', 'snip_mode', 'snip_save'].forEach(function (k) { delete last.modules[k]; }); renderModules(last.modules)")
    check(pg.evaluate("document.querySelector('[data-mod=snip_mode]').value") == 'rect' and pg.evaluate("document.querySelector('[data-mod=snip_save]').checked"), 'missing keys show the defaults')
    # the phone: no hotkey, no 창
    pg.evaluate("PHONE = true; last.modules.snip_mode = 'screen'; renderModules(last.modules)")
    got = pg.evaluate(opts)
    check(got == ['rect:사각형', 'free:자유형', 'screen:전체 화면'], 'the phone offers three modes: %s' % got)
    check(not vis(pg, '.keybtn[data-key=snip_hotkey]'), 'the phone has no hotkey button')
    pg.evaluate("last.modules.snip_mode = 'window'; renderModules(last.modules)")
    check(pg.evaluate("document.querySelector('[data-mod=snip_mode]').value") == 'window', 'a stored window stays what it is (the phone opens it as the whole screen)')
    ctx.close()
    # English and Japanese
    for lang, words in (('en-US', ['Snip mode', 'Rectangle', 'Freeform', 'Entire screen']), ('ja-JP', ['キャプチャの方法', '四角形', 'フリーフォーム', '画面全体'])):
        ctx, pg = open_page(browser, lang=lang)
        pg.evaluate("last.modules.record = 1; Object.assign(last.modules, {record_mode: 'ask', record_fps: 30}); renderModules(last.modules)")
        txt = pg.evaluate("document.querySelector('[data-mod-row=record]').innerText")
        aria = pg.evaluate("Array.from(document.querySelectorAll('[data-mod-row=record] [aria-label]')).map(function (e) { return e.getAttribute('aria-label'); }).join('|')")
        check(all(w in txt + aria for w in words), '%s: the 캡처 words read in the page language: %s' % (lang, words))
        ctx.close()


class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *a):
        pass


def alarm_reveal(browser):
    # an editor opened from a row low on a long list is on screen with its 저장, on a phone and in a wide window (no manual scroll)
    for width, height in ((390, 760), (900, 900)):
        ctx, pg = open_page(browser, width)
        pg.set_viewport_size({'width': width, 'height': height})
        pg.evaluate("showSection('alarm')")
        pg.evaluate("for (var k = 0; k < 9; k++) __alarms.push({id: 'b0000000' + k, kind: 'alarm', label: '', on: 1, t: '0' + k + ':15', days: 127, at: 0, dev: 'auto', rise: 1, hol: 0, skip: 0, snz: 5, rev: 3, in: (k + 10) * 3600000}); alLoad()")
        at = ("(function () { var f = document.getElementById('alEdit').getBoundingClientRect(), s = document.querySelector('#alEdit button[type=submit]').getBoundingClientRect(),"
              " h = document.querySelector('header').getBoundingClientRect(), n = document.querySelector('nav.tabs'), low = getComputedStyle(n).position === 'fixed' ? n.getBoundingClientRect().top : innerHeight;"
              " return {top: f.top, head: h.bottom, saveTop: s.top, save: s.bottom, low: low}; })()")
        for pick in ('[data-al-edit=b00000008]', '#alarmNew'):
            pg.evaluate("al.editing && alEndEdit()")
            pg.evaluate("document.querySelector('%s').scrollIntoView({block: 'end'})" % pick)
            pg.click(pick)
            pg.wait_for_timeout(300)
            r = pg.evaluate(at)
            check(r['top'] >= r['head'] - 1, '%d %s: the editor starts under the header: %s' % (width, pick, r))
            check(r['saveTop'] >= r['head'] and r['save'] <= r['low'] + 1, '%d %s: 저장 is on screen: %s' % (width, pick, r))
        check(not pg.evaluate("document.getElementById('alToneFile').checkVisibility()"), '알람 음악 is folded on an alarm without its own tone')
        pg.click('#alToneBox > summary')
        pg.wait_for_timeout(200)
        r = pg.evaluate(at)
        shown = pg.evaluate("document.getElementById('alToneFile').getBoundingClientRect().top")
        check(pg.evaluate("document.getElementById('alToneFile').checkVisibility()") and r['head'] <= shown < r['low'], '%d: opened, the music fields are on screen: %s %s' % (width, shown, r))
        ctx.close()


def alarm_keep(browser):
    # tapping elsewhere keeps what was changed (only 취소 / Esc drop it), says when it rings, and shows where the row went
    ctx, pg = open_page(browser, 390)
    pg.evaluate("showSection('alarm')")
    pg.click('[data-al-edit=a00000001]')
    n = len(calls(pg, 'alarmSet'))
    pg.click('#alarmNew')
    check(len(calls(pg, 'alarmSet')) == n and pg.evaluate("al.editing") == 'new', 'an untouched editor is left without a save')
    pg.click('[data-al-edit=a00000001]')
    check(not calls(pg, 'alarmAdd') and pg.evaluate("al.editing") == 'a00000001', 'an untouched new alarm is not made')
    pg.fill('#alTime', '')
    pg.click('#alarmNew')
    check(pg.evaluate("al.editing") == 'a00000001' and len(calls(pg, 'alarmSet')) == n, 'no time: the editor stays')
    pg.fill('#alTime', '06:40')
    pg.click('#alarmNew')
    pg.wait_for_timeout(200)
    sent = calls(pg, 'alarmSet')[n:]
    check(len(sent) == 1 and sent[0]['args'][0]['patch'] == {'t': '06:40'} and pg.evaluate("al.editing") == 'new', 'a changed time is saved, then the tapped editor opens: %s' % sent)
    pg.fill('#alLabel', '버림')
    pg.press('#alLabel', 'Escape')
    check(not calls(pg, 'alarmAdd') and not vis(pg, '#alEdit'), 'Esc drops it')
    check('울려요' in pg.inner_text('body'), 'says when it rings')
    pg.click('[data-al-edit=a00000001]')
    pg.fill('#alLabel', '아침')
    pg.click('#alEdit button[type=submit]')
    pg.wait_for_timeout(200)
    check(pg.locator('[data-al=a00000001].al-flash').count() == 1, 'the saved row is flashed')
    ctx.close()


def main():
    global URL
    srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Quiet, directory=str(WEB)))
    srv.handle_error = lambda *a: None   # a page closed while its fonts load
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    URL = 'http://127.0.0.1:%d/index.html' % srv.server_address[1]
    with sync_playwright() as p:
        browser = p.chromium.launch()
        for f in (modules, links, muted_today, guard, alarms, alarm_reveal, alarm_keep, clocks, real, icons, looks, snip):
            f(browser)
        browser.close()
    srv.shutdown()
    print('modules web test: %d passed, %d failed' % (passed[0], len(fails)))
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
