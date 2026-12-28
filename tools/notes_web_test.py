"""The web page's 메모 composer (server/notes.html) in a real browser: the built page served locally, the server call and the
browser's speech recognition faked, so it runs offline.

Checks: the fields start as one line and grow with the text; a sent note's field is cleared only if it still holds what was sent (text typed meanwhile stays), Ctrl+Enter adds a
메모장 note and Enter alone does not, the mic shows only with speech recognition and not in the phone app, what it hears
follows the text, a send or the user's own typing ends dictation and a late result writes nothing (미나미 #27); 할 일's calendar
view lists the picked day's to-dos by local date, sets a later day's 9:00 and none for today, and a past time is refused.
    python tools/build_web.py && python -X utf8 tools/notes_web_test.py [build/web]
"""
import functools
import http.server
import sys
import threading
from pathlib import Path

from playwright.sync_api import sync_playwright

WEB = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / 'build' / 'web')

FAKE_SR = """
window.__recs = [];
window.webkitSpeechRecognition = function () { this.started = false; this.aborted = false; window.__recs.push(this); };
webkitSpeechRecognition.prototype.start = function () { this.started = true; };
webkitSpeechRecognition.prototype.stop = function () { if (this.onend) this.onend(); };
webkitSpeechRecognition.prototype.abort = function () { this.aborted = true; if (this.onend) this.onend(); };
window.SpeechRecognition = window.webkitSpeechRecognition;
"""
NO_SR = "window.SpeechRecognition = undefined; window.webkitSpeechRecognition = undefined;"
CALLS_ONLY = """
window.__calls = [];
window.call = function (fn, args, done) { window.__calls.push({ fn: fn, args: args, done: done }); };
"""
STUB = """
window.__calls = [];
window.call = function (fn, args, done) { window.__calls.push({ fn: fn, args: args, done: done }); };
window.ntRender = function () {}; window.ntFreshly = function () {}; window.ntShowAdded = function () {}; window.ntDraw = function () {};
"""
MIC = "document.querySelector('.nt-mic[data-mic=noteText]')"
REC = "__recs[__recs.length - 1]"

fails, passed = [], [0]


def check(ok, what):
    if ok:
        passed[0] += 1
    else:
        print('FAIL ' + what)
        fails.append(what)


def value(pg, field):
    return pg.evaluate("document.getElementById('%s').value" % field)


def submit(pg, form):
    pg.evaluate("document.getElementById('%s').dispatchEvent(new Event('submit', {cancelable: true}))" % form)


def heard(pg, *parts):
    results = ', '.join("[{ transcript: %r }]" % p for p in parts)
    pg.evaluate("%s.onresult({ results: [%s] })" % (REC, results))


def open_page(browser, init, width=900, stub=None):
    ctx = browser.new_context(viewport={'width': width, 'height': 900})
    ctx.add_init_script(init)
    pg = ctx.new_page()
    pg.goto(URL)
    pg.wait_for_function("typeof nt === 'object' && typeof ntListen === 'function'")
    pg.evaluate(STUB if stub is None else stub)
    return ctx, pg


def grow(pg):
    """the composers start as one line and grow with the text (typed or set), up to a cap, and a keyboard's Enter sends 할 일"""
    h = lambda f: pg.evaluate("document.getElementById('%s').offsetHeight" % f)
    pg.evaluate("document.getElementById('noteCard').style.cssText = 'display:block'; var e = document.getElementById('noteCard'); e.hidden = false; "
                "while ((e = e.parentElement)) { e.hidden = false; e.style.display = 'block'; }")
    one = h('noteText')
    check(one < 60 and h('memoText') < 60 or not pg.evaluate("document.getElementById('memoForm').hidden === false"), 'grow: one line to start')
    pg.evaluate("document.getElementById('noteText').value = 'a\\nb\\nc\\nd'")
    check(h('noteText') > one + 40, 'grow: set text of four lines grows the field')
    pg.evaluate("document.getElementById('noteText').value = Array(80).fill('line').join('\\n')")
    check(h('noteText') <= 365, 'grow: the field stops at its cap and scrolls')
    pg.evaluate("document.getElementById('noteText').value = ''")
    check(h('noteText') == one, 'grow: cleared, it is one line again')
    pg.focus('#noteText')
    pg.keyboard.type('x')
    pg.keyboard.press('Shift+Enter')
    pg.keyboard.type('y')
    check(h('noteText') > one + 10 and value(pg, 'noteText') == 'x\ny', 'grow: typing a line break grows it')
    pg.evaluate("__calls = []")
    pg.keyboard.press('Enter')
    check(pg.evaluate("__calls.length === 1 && __calls[0].fn === 'noteAdd' && __calls[0].args[1] === 'x\\ny'"), 'grow: Enter sends a to-do on a keyboard')
    pg.evaluate("nt.adding = false; __calls = []; document.getElementById('noteText').value = ''")


def phone(browser):
    """at 360 px an idle composer is one row (the field and one button), the time is a second row only with the focus, text or a
    time; the mic takes the slot while the field is empty, 추가 once there is text, the mic back only while dictating"""
    ctx, pg = open_page(browser, FAKE_SR, 360)
    pg.evaluate("document.getElementById('noteCard').style.cssText = 'display:block'; var e = document.getElementById('noteCard'); e.hidden = false; "
                "while ((e = e.parentElement)) { e.hidden = false; e.style.display = 'block'; }")
    vis = lambda sel: pg.evaluate("(function (e) { return !!e && e.offsetWidth > 0 && getComputedStyle(e).display !== 'none'; })(document.querySelector('%s'))" % sel)
    form = lambda: pg.evaluate("document.getElementById('noteForm').offsetHeight")
    check(form() < 60, 'phone: an idle composer is one row (%d px)' % form())
    check(vis('#noteForm .nt-mic') and not vis('#noteForm .btn.p'), 'phone: empty, the mic is the one button')
    check(not vis('#noteDue'), 'phone: idle, no time row')
    pg.focus('#noteText')
    check(vis('#noteDue'), 'phone: the focus shows the time row')
    pg.focus('#noteDue')
    check(vis('#noteDue'), 'phone: moving the focus to the time keeps it')
    pg.evaluate("document.activeElement.blur()")
    check(not vis('#noteDue'), 'phone: blurred and empty, the time row is gone')
    pg.evaluate("document.getElementById('noteText').value = 'x'")
    check(vis('#noteForm .btn.p') and not vis('#noteForm .nt-mic') and vis('#noteDue'), 'phone: text shows 추가 and the time, not the mic')
    pg.evaluate("document.getElementById('noteText').value = ''; document.getElementById('noteDue').value = '2099-01-01T09:00'")
    check(vis('#noteDue'), 'phone: a time set keeps the time row')
    pg.evaluate("document.getElementById('noteDue').value = ''; document.getElementById('noteText').value = 'x'")
    pg.click('#noteForm .btn.p', trial=True)
    pg.evaluate("document.querySelector('#noteForm .nt-mic').click()")
    check(vis('#noteForm .nt-mic') and vis('#noteForm .btn.p'), 'phone: dictating, the mic stays beside 추가')
    ctx.close()


def composer(pg):
    # 할 일: sent, then the next one typed before the answer: it stays
    pg.evaluate("document.getElementById('noteText').value = 'first'; document.getElementById('noteDue').value = ''")
    submit(pg, 'noteForm')
    check(pg.evaluate("__calls.length === 1 && __calls[0].fn === 'noteAdd'"), 'todo: noteAdd sent')
    pg.evaluate("document.getElementById('noteText').value = 'second, typed meanwhile'")
    pg.evaluate("__calls[0].done({ id: 'a' })")
    check(value(pg, 'noteText') == 'second, typed meanwhile', 'todo: text typed meanwhile stays')
    pg.evaluate("nt.adding = false; __calls = []; document.getElementById('noteText').value = 'third'")
    submit(pg, 'noteForm')
    pg.evaluate("__calls[0].done({ id: 'b' })")
    check(value(pg, 'noteText') == '', 'todo: the sent text is cleared')
    # 메모장: Enter is a line break, Ctrl+Enter adds; text typed meanwhile stays
    pg.evaluate("nt.adding = false; __calls = []; document.getElementById('memoForm').hidden = false;"
                "document.getElementById('memoText').value = 'memo one'")
    key = ("document.getElementById('memoText').dispatchEvent(new KeyboardEvent('keydown',"
           " {key: 'Enter', ctrlKey: %s, bubbles: true, cancelable: true}))")
    pg.evaluate(key % 'false')
    check(pg.evaluate("__calls.length") == 0, 'memo: Enter alone does not add')
    pg.evaluate(key % 'true')
    check(pg.evaluate("__calls.length === 1 && __calls[0].args[1].indexOf('memo one') === 0"), 'memo: Ctrl+Enter adds')
    pg.evaluate("document.getElementById('memoText').value = 'memo two'")
    pg.evaluate("__calls[0].done({ id: 'c' })")
    check(value(pg, 'memoText') == 'memo two', 'memo: text typed meanwhile stays')
    pg.evaluate("nt.adding = false; __calls = []")


def dictation(pg):
    pg.evaluate("document.getElementById('noteText').value = 'buy'")
    pg.evaluate(MIC + ".click()")
    check(pg.evaluate("__recs.length === 1 && __recs[0].started"), 'mic: recognition started')
    check(pg.evaluate(MIC + ".classList.contains('on')"), 'mic: the button shows it listens')
    heard(pg, 'milk ', 'and eggs')
    check(value(pg, 'noteText') == 'buy milk and eggs', 'mic: what it heard follows the text: %r' % value(pg, 'noteText'))
    pg.evaluate(MIC + ".click()")
    check(not pg.evaluate(MIC + ".classList.contains('on')"), 'mic: a second press stops')

    # sent while it listens: dictation ends, and a late result does not write the sent text back
    pg.evaluate("document.getElementById('noteText').value = 'call'")
    pg.evaluate(MIC + ".click()")
    heard(pg, 'mom')
    submit(pg, 'noteForm')
    check(pg.evaluate(REC + ".aborted"), 'mic: a send ends dictation')
    check(pg.evaluate("__calls.length === 1 && __calls[0].args[1] === 'call mom'"), 'mic: the send carries what was heard')
    pg.evaluate("__calls[0].done({ id: 'd' })")
    heard(pg, 'mom tonight')
    check(value(pg, 'noteText') == '', 'mic: a late result writes nothing after the send: %r' % value(pg, 'noteText'))
    pg.evaluate("nt.adding = false; __calls = []")

    # typed in while it listens: the field is the user's, dictation ends
    pg.evaluate("document.getElementById('noteText').value = 'pay'")
    pg.evaluate(MIC + ".click()")
    heard(pg, 'rent')
    pg.evaluate("document.getElementById('noteText').value = 'pay rent by friday'")
    heard(pg, 'rent today')
    check(value(pg, 'noteText') == 'pay rent by friday', 'mic: what was typed stays: %r' % value(pg, 'noteText'))
    check(pg.evaluate(REC + ".aborted"), 'mic: typing ends dictation')

    # a service the browser refuses takes the button away
    pg.evaluate(MIC + ".click(); var r = %s; r.onerror({ error: 'service-not-allowed' }); r.onend()" % REC)
    check(pg.evaluate(MIC + ".hidden"), 'mic: a refused service takes the button away')


def calendar(pg):
    # 할 일's calendar view: tomorrow 8:30 (before 9:00: still tomorrow's local date), today 23:00, one with no time
    pg.evaluate("""(() => {
      const d = new Date(), at = (days, h, m) => new Date(d.getFullYear(), d.getMonth(), d.getDate() + days, h, m).getTime();
      window.__tom = ntDayKey(new Date(at(1, 0, 0)));
      window.__tom9 = ntLocal(at(1, 9, 0));
      __calls.length = 0;
      ntTab('todo');
      ntRender({ seq: 9, max: 50, items: [
        { id: 'a', text: 'tomorrow early', due: at(1, 8, 30), done: 0 },
        { id: 'b', text: 'tonight', due: at(0, 23, 0), done: 0 },
        { id: 'c', text: 'no time', due: 0, done: 0 }] });
      document.getElementById('noteDue').value = '';
    })()""")
    rows = "Array.from(document.querySelectorAll('#noteList .nt-row')).map(r => r.dataset.id).join(',')"
    check(pg.evaluate("document.getElementById('noteCal').hidden"), 'calendar: off at first')
    pg.evaluate("document.getElementById('noteCalBtn').click()")
    check(not pg.evaluate("document.getElementById('noteCal').hidden"), 'calendar: the button shows the month')
    check(pg.evaluate(rows) == 'b', 'calendar: today lists only today\'s to-do (not the one with no time)')
    pg.evaluate("ntCalPick(__tom)")   # tomorrow may be in the next month
    check(pg.evaluate("document.querySelector('[data-nt-cal-day=\"' + __tom + '\"]').classList.contains('dot')"),
          'calendar: tomorrow has a dot (by its local date)')
    pg.evaluate("ntCalPick(ntToday())")
    check(value(pg, 'noteDue') == '', 'calendar: today leaves the time empty')
    pg.evaluate("ntCalPick(__tom)")
    check(pg.evaluate(rows) == 'a', 'calendar: tomorrow lists its 8:30 to-do')
    check(pg.evaluate("document.getElementById('noteDue').value === __tom9"), 'calendar: a later day sets its 9:00')
    pg.evaluate("document.querySelector('[data-nt-cal-day=\"' + __tom + '\"]').dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowLeft', bubbles: true }))")
    check(pg.evaluate(rows) == 'b' and value(pg, 'noteDue') == '', 'calendar: ArrowLeft goes back to today and its time goes')
    pg.evaluate("document.getElementById('noteText').value = 'late'; document.getElementById('noteDue').value = ntLocal(Date.now() - 3600000)")
    submit(pg, 'noteForm')
    check(pg.evaluate("__calls.length") == 0, 'a time already past is refused')
    pg.evaluate("document.getElementById('noteDue').value = ''; document.getElementById('noteCalBtn').click()")
    check(pg.evaluate("document.getElementById('noteCal').hidden") and sorted(pg.evaluate(rows).split(',')) == ['a', 'b', 'c'],
          'calendar: off again shows every to-do')
    pg.evaluate("ntTab('memo')")
    check(pg.evaluate("document.getElementById('noteCalBtn').hidden"), 'calendar: no button in 메모장')
    pg.evaluate("ntTab('todo')")


def typed(pg, field, text):
    pg.evaluate("(function () { var f = document.getElementById('%s'); f.value = %r; f.dispatchEvent(new Event('input', {bubbles: true})); })()" % (field, text))


def tabs(pg):
    # Tab from the field: the first note; Shift+Tab: the last; past the list's ends the composer's own controls
    pg.evaluate("""(() => {
      __calls.length = 0;
      ntTab('todo');
      ntRender({ seq: 9, max: 50, items: [
        { id: 'a', text: 'first', due: 0, done: 0 }, { id: 'b', text: 'second', due: 0, done: 0 }, { id: 'c', text: 'third', due: 0, done: 0 }] });
    })()""")
    # the signed-in page is shown, so the controls can take the focus
    pg.evaluate("""(() => { ['gate', 'boot'].forEach(i => { const e = document.getElementById(i); if (e) e.hidden = true; });
      ['app', 'community', 'modSub', 'noteCard'].forEach(i => { const e = document.getElementById(i); if (e) e.hidden = false; }); })()""")
    owner = "(document.activeElement.closest('.nt-row') || {dataset: {}}).dataset.id"
    pg.focus('#noteText')
    pg.keyboard.press('Tab')
    check(pg.evaluate(owner) == 'a', 'tab: from the field the first note: %r' % pg.evaluate(owner))
    pg.focus('#noteText')
    pg.keyboard.press('Shift+Tab')
    check(pg.evaluate(owner) == 'c', 'tab: Shift+Tab from the field the last note: %r' % pg.evaluate(owner))
    last = "(() => { const f = Array.from(document.querySelectorAll('#noteList .nt-row button')).filter(b => b.offsetParent); return f[f.length - 1]; })()"
    pg.evaluate("%s.focus()" % last)
    pg.keyboard.press('Tab')
    check(pg.evaluate("document.activeElement.id") == 'noteDue', 'tab: past the last note the time field: %r' % pg.evaluate("document.activeElement.id"))
    first = "(() => Array.from(document.querySelectorAll('#noteList .nt-row button')).filter(b => b.offsetParent)[0])()"
    pg.evaluate("%s.focus()" % first)
    pg.keyboard.press('Shift+Tab')
    check(pg.evaluate("document.activeElement.id") == 'noteText', 'tab: before the first note the field')
    # an IME composition keeps its Tab (keyCode 229): the page does not move the focus
    pg.focus('#noteText')
    check(pg.evaluate("""(() => { const e = new KeyboardEvent('keydown', { key: 'Tab', keyCode: 229, isComposing: true, bubbles: true, cancelable: true });
      document.getElementById('noteText').dispatchEvent(e); return e.defaultPrevented; })()""") is False, 'tab: a composition is left alone')


def editing(browser):
    """the 고치기 panel: on screen with no manual scroll; only 취소 and Esc discard, every other way out saves what changed; a
    redraw keeps what was typed; a send that fails gives it back"""
    ctx = browser.new_context(viewport={'width': 390, 'height': 760})
    ctx.add_init_script(NO_SR)
    pg = ctx.new_page()
    pg.goto(URL)
    pg.wait_for_function("typeof nt === 'object' && typeof ntTab === 'function'")
    ev = pg.evaluate
    ev("window.__calls = []; window.call = function (fn, args, done, refused, lost) { window.__calls.push({ fn: fn, args: args, done: done, lost: lost }); };")
    ev("""(() => { ['gate', 'boot'].forEach(i => { const e = document.getElementById(i); if (e) e.hidden = true; });
      ['app', 'community', 'modSub', 'noteCard'].forEach(i => { const e = document.getElementById(i); if (e) e.hidden = false; });
      let e = document.getElementById('noteCard'); while (e) { e.hidden = false; e = e.parentElement; }
      document.querySelector('nav.tabs').hidden = false;
      token = 'x'; ntTab('todo');
      const items = []; for (let n = 1; n <= 8; n++) items.push({ id: 'i' + n, text: 'note ' + n, due: 0, done: 0, k: 0, ord: n });
      window.__view = (extra) => ({ seq: 9, max: 50, feat: 2, items: items.map(i => Object.assign({}, i, (extra || {})[i.id])) });
      ntRender(__view()); })()""")
    pencil = lambda i: ev("document.querySelector('#noteList [data-nt-edit=\"%s\"]').click()" % i)
    calls = lambda: ev("__calls.filter(c => c.fn === 'noteSet').map(c => c.args.slice(1))")
    field = lambda: ev("(document.getElementById('ntEditText') || {}).value")
    clear = lambda: ev("__calls = []; nt.editing = ''; nt.lost = {}; ntRender(__view())")

    ev("window.scrollTo(0, 0)")
    pencil('i8')
    seen = ev("""(() => { const r = document.querySelector('.nt-edit').getBoundingClientRect(), s = document.querySelector('[data-nt-save]').getBoundingClientRect(),
      head = document.querySelector('header.top, .top').getBoundingClientRect().bottom, tabs = document.querySelector('nav.tabs').getBoundingClientRect().top;
      return [r.top >= head - 1, r.bottom <= tabs + 1, s.top >= head, s.bottom <= tabs + 1]; })()""")
    check(all(seen), 'edit: the editor and 저장 show with no scroll, clear of the header and the tab bar: %s' % seen)
    clear()

    pencil('i1')
    pg.fill('#ntEditText', 'one changed')
    pencil('i2')
    check(calls() == [['i1', {'text': 'one changed'}]] and field() == 'note 2', 'edit: another row\'s pencil saves the first: %s' % calls())
    clear()
    pencil('i1')
    pg.fill('#ntEditText', 'x')
    pencil('i1')
    check(calls() == [['i1', {'text': 'x'}]] and field() is None, 'edit: the pencil again saves and closes: %s' % calls())
    clear()
    pencil('i1')
    pencil('i1')
    check(calls() == [], 'edit: nothing changed, nothing sent')
    pencil('i1')
    pg.fill('#ntEditText', 'x')
    ev("document.querySelector('[data-nt-cancel]').click()")
    check(calls() == [] and field() is None, 'edit: 취소 discards')
    pencil('i1')
    pg.fill('#ntEditText', 'x')
    ev("document.querySelector('.nt-sw').focus()")
    pg.keyboard.press('Escape')
    check(calls() == [] and field() is None, 'edit: Esc discards from anywhere in the panel')
    pencil('i1')
    pg.fill('#ntEditText', '   ')
    pencil('i1')
    check(calls() == [] and field() is None, 'edit: an empty text is never saved')
    pencil('i1')
    pg.fill('#ntEditText', 'tabbed away')
    ev("ntTab('memo')")
    check(calls() == [['i1', {'text': 'tabbed away'}]], 'edit: another tab saves: %s' % calls())
    ev("ntTab('todo')")
    clear()
    pencil('i1')
    pg.fill('#ntEditDue', '2001-01-01T09:00')
    pencil('i2')
    check(calls() == [] and field() == 'note 1', 'edit: a past time is refused and the editor stays')
    clear()

    # a redraw from the server: an untouched field follows it, a typed one stays; neither is sent or closed
    pencil('i1')
    ev("ntRender(__view({ i1: { text: 'from the phone' } }))")
    check(field() == 'from the phone', 'edit: an untouched field follows another device: %r' % field())
    pencil('i1')
    check(calls() == [], 'edit: and is not sent back')
    pencil('i1')
    pg.fill('#ntEditDue', '2099-01-01T09:00')
    ev("ntRender(__view({ i1: { c: 3 } }))")
    check(ev("document.getElementById('ntEditDue').value") == '2099-01-01T09:00' and calls() == [], 'edit: a typed time stays through a redraw')
    clear()

    # not delivered: the text is back
    pencil('i1')
    pg.fill('#ntEditText', 'lost?')
    ev("document.querySelector('[data-nt-save]').click()")
    ev("__calls.filter(c => c.fn === 'noteSet')[0].lost()")
    check(field() == 'lost?' and ev("ntFind('i1').text") == 'note 1', 'edit: not delivered, the editor has the text again: %r' % field())
    ev("__calls = []")
    pencil('i1')
    check(calls() == [['i1', {'text': 'lost?'}]], 'edit: and saving it again sends it: %s' % calls())
    clear()
    pencil('i1')
    pg.fill('#ntEditText', 'first one')
    pencil('i2')
    pg.fill('#ntEditText', 'second one')
    ev("__calls.filter(c => c.fn === 'noteSet')[0].lost()")
    check(field() == 'second one', 'edit: a late failure does not take the open editor')
    ev("document.querySelector('[data-nt-cancel]').click()")
    pencil('i1')
    check(field() == 'first one', 'edit: the undelivered text is in that note\'s next editor: %r' % field())
    clear()

    # the panel's own actions keep the typed text
    pencil('i1')
    pg.fill('#ntEditText', 'filed')
    ev("document.querySelector('[data-nt-arc]').click()")
    check(calls() == [['i1', {'text': 'filed'}]], 'edit: 보관 saves the text first: %s' % calls())
    ev("__calls.filter(c => c.fn === 'noteSet')[0].done(__view({ i1: { text: 'filed' } }))")
    check(calls()[1:] == [['i1', {'arc': 1}]], 'edit: and archives once it is saved: %s' % calls())
    ev("nt.gone = {}")
    clear()
    pencil('i8')
    ev("document.querySelector('[data-nt-top]').click()")
    moved = ev("""(() => { const li = document.querySelector('.nt-row[data-id="i8"]'), r = li.getBoundingClientRect();
      return [li.classList.contains('flash'), r.top >= document.querySelector('.top').getBoundingClientRect().bottom - 1, r.bottom <= innerHeight]; })()""")
    check(all(moved), 'edit: 맨 위로 shows the row where it went and flashes it: %s' % moved)
    clear()
    ev("modShow('note')")
    pencil('i2')
    pg.fill('#ntEditText', 'left the page')
    ev("modShow('')")
    check(calls() == [['i2', {'text': 'left the page'}]] and field() is None, 'edit: leaving the 메모 page saves: %s' % calls())
    ctx.close()


# every button of the 메모 card a finger can hit: 22 px up, down, left and right of its middle still lands on it
SMALL_TARGETS = """(() => [...document.querySelectorAll('#noteCard button')].filter(e => e.offsetParent && !e.disabled).filter(e => {
  e.scrollIntoView({ block: 'center' });
  const r = e.getBoundingClientRect(), x = r.x + r.width / 2, y = r.y + r.height / 2;
  return [[0, -21], [0, 21], [-21, 0], [21, 0]].some(p => { const h = document.elementFromPoint(x + p[0], y + p[1]); return !(h && e.contains(h)); });
}).map(e => e.className + ' ' + Object.keys(e.dataset).join()))()"""


def touch(browser):
    """A phone's browser: 44 px targets, and a list that was never read says so with 다시 불러오기."""
    ctx = browser.new_context(viewport={'width': 390, 'height': 760}, has_touch=True, is_mobile=True)
    ctx.add_init_script(NO_SR)
    pg = ctx.new_page()
    pg.goto(URL)
    pg.wait_for_function("typeof nt === 'object' && typeof ntTab === 'function'")
    ev = pg.evaluate
    ev("""window.__calls = []; window.call = function (fn, args, done, refused, lost) { window.__calls.push({ fn: fn, done: done, lost: lost }); };""")
    ev("""(() => { ['gate','boot'].forEach(i => { const e = document.getElementById(i); if (e) e.hidden = true; });
      let e = document.getElementById('noteCard'); while (e) { e.hidden = false; e = e.parentElement; }
      document.querySelector('nav.tabs').hidden = false; token = 'x'; ntTab('todo'); })()""")
    ev("nt.loading = false; ntLoad(); window.__calls.pop().lost('offline')")
    check(pg.is_visible('#noteList [data-nt-reload]'), 'load: a failed first read offers 다시 불러오기')
    pg.click('#noteList [data-nt-reload]')
    check(ev("window.__calls.map(c => c.fn)")[-1:] == ['notes'], 'load: 다시 불러오기 reads the notes again')
    ev("""window.__calls.pop().done({ seq: 9, max: 50, feat: 2, items: [
      { id: 'a', text: 'a to-do', due: Date.now() + 3600000, done: 0, k: 0, ord: 1 }, { id: 'b', text: '#label two', due: 0, done: 0, k: 0, ord: 2 },
      { id: 'c', text: 'done one', due: 0, done: 1, k: 0, ord: 3 }] })""")
    check(not pg.is_visible('#noteList [data-nt-reload]'), 'load: the list replaces the retry row')
    small = ev(SMALL_TARGETS)
    ev("document.querySelector('#noteList [data-nt-edit=\"a\"]').click()")
    small += ev(SMALL_TARGETS)
    check(not small, 'touch: every button of the card is a 44 px target: %s' % small)
    find = ev("(() => { document.getElementById('noteFind').hidden = false; const e = document.querySelector('.nt-find input'); return [e.offsetHeight, parseFloat(getComputedStyle(e).fontSize)]; })()")
    check(find[0] >= 44 and find[1] >= 16, 'touch: the search field is 44 px with 16 px text (no zoom on focus): %s' % find)
    ctx.close()


def copying(browser, width):
    """복사: the stored text, or what the open editor holds, goes to the clipboard; a running 되돌리기 stays; a narrow page has it
    in the 고치기 panel instead of a fourth row button"""
    ctx = browser.new_context(viewport={'width': width, 'height': 800}, permissions=['clipboard-read', 'clipboard-write'], locale='ko-KR')
    ctx.add_init_script(NO_SR)
    pg = ctx.new_page()
    pg.goto(URL)
    pg.wait_for_function("typeof nt === 'object' && typeof ntCopy === 'function'")
    ev = pg.evaluate
    ev("window.__calls = []; window.call = function (fn, args, done) { window.__calls.push({ fn: fn, args: args, done: done }); };")
    ev("""(() => { ['gate', 'boot'].forEach(i => { const e = document.getElementById(i); if (e) e.hidden = true; });
      ['app', 'community', 'modSub', 'noteCard'].forEach(i => { const e = document.getElementById(i); if (e) e.hidden = false; });
      let e = document.getElementById('noteCard'); while (e) { e.hidden = false; e = e.parentElement; }
      token = 'x'; ntTab('todo');
      ntRender({ seq: 9, max: 50, feat: 2, items: [{ id: 'a', text: '[ ] milk\\n[x] 계란 🥚', due: 0, done: 0, k: 0, ord: 1 },
        { id: 'b', text: 'finished', due: 0, done: 5, k: 0, ord: 2 }] });
      nt.doneOpen = true; ntDraw(); })()""")
    clip = lambda: ev("navigator.clipboard.readText()").replace('\r\n', '\n')
    click = lambda sel: ev("document.querySelector('#noteList %s').click()" % sel)
    row = '.nt-row[data-id="a"] > .nt-copy'
    check(pg.is_visible('.nt-row[data-id="b"] > .nt-copy'), 'copy %d: a done row has the button' % width)
    check(pg.is_visible(row) == (width >= 600), 'copy %d: the open row\'s button shows only on a wide page' % width)
    if width >= 600:
        pg.click(row)
    else:
        click('[data-nt-edit="a"]')
        pg.click('#noteList .nt-copyw')
    pg.wait_for_timeout(200)
    check(clip() == '[ ] milk\n[x] 계란 🥚', 'copy %d: the stored text, all lines: %r' % (width, clip()))
    mark = '#noteList .nt-copy .ms' if width >= 600 else '#noteList .nt-copyw .ms'
    check(ev("document.querySelector('%s').textContent" % mark) == 'check', 'copy %d: the icon turns into a check' % width)
    check('복사' in ev("document.getElementById('msg').textContent"), 'copy %d: it says so' % width)
    pg.wait_for_timeout(1700)
    check(ev("document.querySelector('%s').textContent" % mark) == 'content_copy', 'copy %d: the check goes back' % width)
    if width >= 600:
        click('[data-nt-edit="a"]')
    pg.fill('#ntEditText', 'typed, not saved')
    ev("__calls = []; sayUndo('지웠어요', function () {})")
    ev("window.__field = document.getElementById('ntEditText')")
    pg.click('#noteList .nt-copyw')
    pg.wait_for_timeout(200)
    check(clip() == 'typed, not saved', 'copy %d: an open editor gives what it holds: %r' % (width, clip()))
    check(ev("!!document.getElementById('undoBtn') && !!undoFn"), 'copy %d: 되돌리기 stays' % width)
    check(ev("nt.editing === 'a' && document.getElementById('ntEditText').value === 'typed, not saved' && !__calls.some(c => c.fn === 'noteSet')"),
          'copy %d: the editor stays open and nothing is saved' % width)
    pg.wait_for_timeout(1500)
    check(ev("window.__field === document.getElementById('ntEditText')"), 'copy %d: the textarea is the same element after the check goes back' % width)
    ev("nt.arcOn = true; nt.arc.loaded = true; nt.arc.items = [{ id: 'z', text: 'old one', arc: 1 }]; nt.editing = ''; ntDraw()")
    pg.click('#noteList .nt-arcrow .nt-copy')
    pg.wait_for_timeout(200)
    check(clip() == 'old one', 'copy %d: a 보관함 row copies: %r' % (width, clip()))
    check(ev("document.documentElement.scrollWidth <= window.innerWidth"), 'copy %d: no sideways scroll' % width)
    ev("""Object.defineProperty(navigator, 'clipboard', { value: undefined, configurable: true }); window.__old = '';
      document.execCommand = function (c) { window.__old = c + ':' + document.activeElement.value; return true; }; undoFn = null""")
    click('.nt-arcrow .nt-copy')
    check(ev("__old") == 'copy:old one', 'copy %d: without a clipboard API the old way copies' % width)
    ev("document.execCommand = function () { return false; }")
    click('.nt-arcrow .nt-copy')
    check('못' in ev("document.getElementById('msg').textContent"), 'copy %d: a failure says so' % width)
    ctx.close()


def drafts(browser):
    # what is typed and not sent is kept 500 ms after the last key, comes back in a reloaded page, and a sent note clears it
    ctx, pg = open_page(browser, NO_SR)
    store = "localStorage.getItem('aimonNoteDraft')"
    typed(pg, 'noteText', 'half a thought')
    check(pg.evaluate(store) is None, 'draft: not written before the pause')
    pg.wait_for_timeout(700)
    check(pg.evaluate(store) == 'half a thought', 'draft: written after the pause')
    pg.evaluate("document.getElementById('memoForm').hidden = false")
    typed(pg, 'memoText', 'long\nmemo')
    pg.wait_for_timeout(700)
    check(pg.evaluate("localStorage.getItem('aimonMemoDraft')") == 'long\nmemo', 'draft: 메모장 written too')
    pg.reload()
    pg.wait_for_function("typeof nt === 'object' && typeof ntListen === 'function'")
    check(value(pg, 'noteText') == 'half a thought', 'draft: comes back in a reloaded page: %r' % value(pg, 'noteText'))
    check(value(pg, 'memoText') == 'long\nmemo', 'draft: 메모장 comes back')
    pg.evaluate(STUB)
    submit(pg, 'noteForm')
    pg.evaluate("__calls[0].done({ id: 'a' })")
    check(pg.evaluate(store) is None, 'draft: a sent note clears it')
    pg.evaluate("nt.adding = false; __calls = []")
    submit(pg, 'memoForm')
    pg.evaluate("__calls[0].done({ id: 'b' })")
    check(pg.evaluate("localStorage.getItem('aimonMemoDraft')") is None, 'draft: a sent 메모장 note clears it')
    # the account's draft (another device's): shown in an empty field, never over what is typed here, cleared when the sender sent it
    pg.evaluate("localStorage.clear(); document.getElementById('noteText').value = ''; document.getElementById('memoText').value = ''")
    pg.evaluate("delete window.ntRender; ")
    pg.evaluate("ntDraftPull({ k: 0, text: 'from the phone', at: 1, by: 'android:kim' })")
    check(value(pg, 'noteText') == 'from the phone', 'sync: the account\'s draft fills an empty field')
    check(pg.evaluate("localStorage.getItem('aimonNoteDraft')") == 'from the phone', 'sync: and is kept here too')
    pg.evaluate("ntDraftPull({ k: 0, text: 'from the phone, more', at: 2, by: 'android:kim' })")
    check(value(pg, 'noteText') == 'from the phone, more', 'sync: a newer draft replaces the one it showed')
    typed(pg, 'noteText', 'from the phone, more and my own words')
    pg.evaluate("ntDraftPull({ k: 0, text: 'someone else again', at: 3, by: 'android:kim' })")
    check(value(pg, 'noteText') == 'from the phone, more and my own words', 'sync: what was typed here stays')
    pg.evaluate("localStorage.setItem('aimonDraftSynced', 'mine'); document.getElementById('noteText').value = 'mine'")
    pg.evaluate("ntDraftPull(null)")
    check(value(pg, 'noteText') == '', 'sync: a draft cleared elsewhere (sent) clears the field that still holds it')
    pg.evaluate("document.getElementById('memoText').value = ''")
    pg.evaluate("ntDraftPull({ k: 1, text: 'a long memo', at: 4, by: 'pc:kim' })")
    check(value(pg, 'memoText') == 'a long memo', 'sync: a 메모장 draft goes to the 메모장 field')
    pg.evaluate("localStorage.setItem('aimonDraftSynced', 'x'); ntDraftPull(undefined)")
    check(pg.evaluate("localStorage.getItem('aimonDraftSynced')") == 'x', 'sync: an old server (no draft field) changes nothing')
    # pushing: the pause sends it, an unchanged text is not sent again
    pg.evaluate("localStorage.clear(); __calls = []; window.call = function (fn, args, done) { __calls.push({ fn: fn, args: args, done: done }); };")
    typed(pg, 'noteText', 'push me')
    pg.wait_for_timeout(700)
    check(pg.evaluate("(() => { const d = __calls.filter(c => c.fn === 'noteDraft'); return d.length === 1 && d[0].args[1] === 'push me' && d[0].args[0] === 0; })()"), 'sync: the pause pushes the draft')
    pg.evaluate("__calls.filter(c => c.fn === 'noteDraft')[0].done({ draft: { k: 0, text: 'push me' } }); __calls = []")
    pg.evaluate("ntDraftSave('noteText')")
    check(pg.evaluate("__calls.filter(c => c.fn === 'noteDraft').length") == 0, 'sync: an unchanged text is not sent again')
    typed(pg, 'noteText', 'x')
    typed(pg, 'noteText', '')
    pg.wait_for_timeout(700)
    check(pg.evaluate(store) is None, 'draft: an emptied field leaves none')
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
            ctx, pg = open_page(browser, FAKE_SR)
            check(not pg.evaluate(MIC + ".hidden"), 'mic shown with speech recognition')
            composer(pg)
            grow(pg)
            dictation(pg)
            ctx.close()
            ctx, pg = open_page(browser, NO_SR, stub=CALLS_ONLY)   # the list drawn for real
            tabs(pg)
            calendar(pg)
            ctx.close()
            drafts(browser)
            copying(browser, 1280)
            copying(browser, 360)
            editing(browser)
            touch(browser)
            phone(browser)
            ctx, pg = open_page(browser, NO_SR)
            check(pg.evaluate(MIC + ".hidden"), 'mic hidden without speech recognition')
            ctx.close()
            ctx, pg = open_page(browser, FAKE_SR + "window.AimonApp = { state: function () { return '{}'; } };", 390)
            check(pg.evaluate(MIC + ".hidden"), 'phone app: no mic on the page (its sheet has its own)')
            ctx.close()
            browser.close()
    finally:
        srv.shutdown()
    if fails:
        sys.exit('notes web test: %d failed, %d passed' % (len(fails), passed[0]))
    print('notes web test: %d checks passed' % passed[0])


if __name__ == '__main__':
    main()
