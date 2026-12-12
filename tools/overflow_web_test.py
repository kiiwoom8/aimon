"""The web page's text must fit its boxes (Kim 2026-12-11: at phone width, English, 설정 > 말풍선 테마 "Night sky" / "Cherry blossom" wrapped
to two lines and spilled out of the grey pill). The built page is opened at 320 / 360 / 412 / 1000 px in ko, en and ja, every tab and the pages
inside 모듈 are shown, and every visible button, chip, pill and segment is measured: its text must not be wider or taller than its box, and
the box must not leave its parent. A second pass measures the text containers: headings, list rows, table cells, cards, captions, the toast.
Cut text (`text-overflow: ellipsis`, `line-clamp`) must carry the whole text in a `title` or `aria-label`, and no text may be wider than its box
unless the box scrolls. The 알람 page is filled with long labels and the 메모 page with long notes so lists are measured too. The page is also
checked for sideways scrolling. The server is faked (no network).
    python tools/build_web.py && python -X utf8 tools/overflow_web_test.py [build/web] [--pics DIR]
"""
import functools
import http.server
import sys
import threading
from pathlib import Path

from playwright.sync_api import sync_playwright

ARGS = sys.argv[1:]
PICS = Path(ARGS.pop(ARGS.index('--pics') + 1)) if '--pics' in ARGS else None
ARGS = [a for a in ARGS if a != '--pics']
WEB = Path(ARGS[0] if ARGS else Path(__file__).resolve().parent.parent / 'build' / 'web')
WIDTHS = (320, 360, 412, 1000)
LANGS = (('ko', 'ko-KR'), ('en', 'en-US'), ('ja', 'ja-JP'))

# a signed-in page with no server: the account's state, every theme owned (the longest names are the test), the calls answered with nothing
STUB = """
window.__calls = [];
window.call = function (fn, args, done) { window.__calls.push({fn: fn}); };
window.rpc = function (t, fn, args, ok) { window.__calls.push({fn: fn}); };
token = 'x';
ag.ready = true;
var st = {
  email: 'someone.with.a.long.address@example.com', pet: 'Mochi', level: 12, power: 1234, into: 30, need: 100, exp: 4000, coins: 12345, points: 3,
  stats: {str: 4, agi: 3, int: 2, vit: 5}, statNames: {str: 'STR', agi: 'AGI', int: 'INT', vit: 'VIT'}, pvp: {rating: 1000, wins: 3, losses: 2, draws: 1},
  now: Date.now(), linksSeq: 0, devices: [], pcs: [], phones: [],
  modules: {note: 1, shortcuts: 1, alarm: 1, alarm_wake: 0, vim: 1, lock: 1, record: 0, note_cal: 1},
  themesOwned: THEME_IDS, petSettings: {theme: 'default', accent: 0, tsize: 0, lang: '', sound: 1, hidefs: 0, dodge: 1, aware: 1, night: 1, hungry: 1, roam: 1}
};
try { render(st); } catch (e) { window.__renderError = String(e && e.stack || e); }
"""

# what to measure: the controls a text sits in
MEASURE = """
(function () {
  var out = [];
  var sel = 'button, a.btn, .btn, .chip, .pill, .tag, .badge, .segc, [role=tab], [role=button], summary, label.chip, .nt-n';
  function visible(e) { var r = e.getBoundingClientRect(); return r.width > 0 && r.height > 0 && getComputedStyle(e).visibility !== 'hidden'; }
  function scrolls(e) {
    for (var p = e.parentElement; p; p = p.parentElement) { var o = getComputedStyle(p); if (/(auto|scroll)/.test(o.overflowX) && p.scrollWidth > p.clientWidth + 1) return true; }
    return false;
  }
  function name(e) { return (e.id ? '#' + e.id : e.tagName.toLowerCase() + (e.className && e.className.baseVal === undefined ? '.' + String(e.className).trim().split(/\\s+/).join('.') : '')) + ' "' + (e.textContent || '').trim().replace(/\\s+/g, ' ').slice(0, 30) + '"'; }
  Array.from(document.querySelectorAll(sel)).forEach(function (e) {
    if (!visible(e)) return;
    var cs = getComputedStyle(e), r = e.getBoundingClientRect();
    if (cs.textOverflow === 'ellipsis') return;   // cut on purpose
    var txt = (e.textContent || '').trim();
    if (txt) {
      var rg = document.createRange(); rg.selectNodeContents(e);
      var t = rg.getBoundingClientRect();
      if (t.width > 0 && (t.right > r.right + 1.5 || t.left < r.left - 1.5)) out.push(['wider', name(e), Math.round(t.width) + ' > ' + Math.round(r.width)]);
      if (t.height > 0 && (t.bottom > r.bottom + 1.5 || t.top < r.top - 1.5)) out.push(['taller', name(e), Math.round(t.height) + ' > ' + Math.round(r.height)]);
    }
    var p = e.parentElement;
    if (p && cs.position !== 'fixed' && cs.position !== 'absolute' && getComputedStyle(p).display !== 'contents' && !scrolls(e)) {
      var pr = p.getBoundingClientRect(), pc = getComputedStyle(p);
      var l = pr.left + parseFloat(pc.borderLeftWidth), rt = pr.right - parseFloat(pc.borderRightWidth);
      var ml = Math.max(0, -parseFloat(cs.marginLeft)), mr = Math.max(0, -parseFloat(cs.marginRight));   // a negative margin is the design's own (a ghost button's edge)
      if (pr.width > 0 && (r.right > rt + mr + 1.5 || r.left < l - ml - 1.5)) out.push(['leaves', name(e), 'box ' + Math.round(r.left) + '..' + Math.round(r.right) + ' in parent ' + Math.round(l) + '..' + Math.round(rt)]);
    }
    if (e.scrollWidth > e.clientWidth + 1 && /(hidden|clip)/.test(cs.overflowX) && cs.display !== 'inline') out.push(['clipped', name(e), e.scrollWidth + ' > ' + e.clientWidth]);
  });
  var de = document.documentElement;
  if (de.scrollWidth > innerWidth + 1) out.push(['sideways', 'document', de.scrollWidth + ' > ' + innerWidth]);
  return out;
})()
"""

# text containers: what a text sits in when it is not a control
MEASURE_TEXT = """
(function () {
  var out = [];
  var sel = 'h1, h2, h3, h4, .page-title, li, td, th, .card > p, .card-head, .mute, .faint, .hint, label, dt, dd, #msg, .al-label, .al-sub, .al-time, .nt-text, .nt-meta, [class*=title], [class*=name], [class*=label]';
  function visible(e) { var r = e.getBoundingClientRect(); return r.width > 0 && r.height > 0 && getComputedStyle(e).visibility !== 'hidden'; }
  function scrolls(e) {
    for (var p = e; p; p = p.parentElement) { var o = getComputedStyle(p); if (/(auto|scroll)/.test(o.overflowX) && p.scrollWidth > p.clientWidth + 1) return true; }
    return false;
  }
  function name(e) { return (e.id ? '#' + e.id : e.tagName.toLowerCase() + (e.className && e.className.baseVal === undefined ? '.' + String(e.className).trim().split(/\\s+/).slice(0, 2).join('.') : '')) + ' "' + (e.textContent || '').trim().slice(0, 24) + '"'; }
  Array.from(document.querySelectorAll(sel)).forEach(function (e) {
    if (!visible(e) || e.closest('svg, dialog:not([open]), [hidden]') || e.closest('.ms')) return;
    var cs = getComputedStyle(e), r = e.getBoundingClientRect();
    var own = Array.from(e.childNodes).some(function (n) { return n.nodeType === 3 && n.textContent.trim(); });
    if (!own) return;
    var cut = e.scrollWidth > e.clientWidth + 1 || e.scrollHeight > e.clientHeight + 1;
    var clamp = cs.webkitLineClamp && cs.webkitLineClamp !== 'none';
    if ((cs.textOverflow === 'ellipsis' || clamp) && cut) {
      // the whole text is reachable: a tooltip, or the row's own 전체 보기 button
      var full = e.title || e.getAttribute('aria-label') || (e.closest('[title]') || {}).title || (e.parentNode && e.parentNode.querySelector('.nt-full:not([hidden])'));
      if (!full) out.push(['cut-without-title', name(e), e.scrollWidth + ' > ' + e.clientWidth]);
      return;
    }
    if (cut && /(hidden|clip)/.test(cs.overflowX + cs.overflowY) && cs.display !== 'inline') out.push(['clipped', name(e), e.scrollWidth + 'x' + e.scrollHeight + ' > ' + e.clientWidth + 'x' + e.clientHeight]);
    var rg = document.createRange(); rg.selectNodeContents(e);
    var t = rg.getBoundingClientRect();
    if (t.width > 0 && !scrolls(e) && cs.display !== 'inline' && (t.right > r.right + (/^pre/.test(cs.whiteSpace) ? 8 : 1.5) || t.left < r.left - 1.5)) out.push(['wider', name(e), Math.round(t.width) + ' > ' + Math.round(r.width)]);   // pre-wrap: a trailing space hangs out
    var pr = e.parentElement && e.parentElement.getBoundingClientRect();
    if (pr && pr.width > 0 && !scrolls(e) && getComputedStyle(e).position !== 'fixed' && cs.display !== 'inline' && (r.right > pr.right + 1.5 && r.left < pr.right) && !e.closest('#msg')) out.push(['leaves', name(e), 'box ..' + Math.round(r.right) + ' in parent ..' + Math.round(pr.right)]);
  });
  return out;
})()
"""

# long contents for the lists
SEED = """
(function () {
  var long = 'A very long label that keeps going and going without any space-saving word breaks 가나다라마바사아자차카타파하 ' + 'x'.repeat(40);
  try { if (typeof alView === 'function') alView({now: Date.now(), seq: 5, items: [
    {id: 'a00000001', kind: 'alarm', label: long, on: 1, t: '07:30', days: 31, at: 0, dev: 'auto', rise: 1, hol: 1, skip: 0, snz: 5, rev: 3, fires: [Date.now() + 3600000]},
    {id: 'a00000002', kind: 'timer', label: long, on: 1, t: '', days: 0, at: Date.now() + 600000, dev: 'auto', rise: 1, hol: 0, skip: 0, snz: 5, rev: 3, fires: [Date.now() + 600000]},
    {id: 'a00000003', kind: 'alarm', label: '', on: 0, t: '21:00', days: 127, at: 0, dev: 'phone', rise: 1, hol: 0, skip: 0, snz: 10, rev: 2}]}); } catch (e) { window.__seedError = String(e); }
  try { if (typeof ntRender === 'function') ntRender({seq: 3, feat: 2, items: [
    {id: 'n00000001', k: 0, text: long + ' ' + long, at: Date.now() - 86400000, c: 0, pin: 1},
    {id: 'n00000002', k: 0, text: 'LongWord' + 'x'.repeat(120), at: Date.now() - 86400000, c: 3},
    {id: 'n00000003', k: 1, text: '[ ] ' + long + '\\n[x] done', at: Date.now() - 3600000, c: 0}]}); } catch (e) { window.__seedError = (window.__seedError || '') + String(e); }
  try { say(long + ' ' + long); } catch (e) {}
})()
"""

fails, passed = [], [0]


def check(ok, what):
    if ok:
        passed[0] += 1
    else:
        print('FAIL ' + what)
        fails.append(what)


def views(pg):
    """every place of the page: the six tabs, and the pages inside 모듈"""
    out = [('home', None), ('shop', None), ('pvp', None), ('ideas', None), ('settings', None), ('community', None)]
    for k in ('note', 'shortcuts', 'alarm'):
        out.append(('community', k))
    return out


def run(browser, lang, locale, width):
    ctx = browser.new_context(viewport={'width': width, 'height': 800}, locale=locale)
    pg = ctx.new_page()
    errors = []
    pg.on('pageerror', lambda e: errors.append(str(e)))
    pg.goto(URL)
    pg.wait_for_function("typeof render === 'function' && typeof start === 'function'")
    pg.evaluate(STUB)
    err = pg.evaluate("window.__renderError || ''")
    check(not err, '%s %d: render(): %s' % (lang, width, err[:200]))
    seen = {}
    for view, mod in views(pg):
        pg.evaluate("selectView(%r, false)" % view)
        if mod:
            pg.evaluate("(function () { var b = document.querySelector('[data-mod-open=%s]'); if (b) b.click(); })()" % mod)
        pg.wait_for_timeout(60)
        label = '%s %d %s%s' % (lang, width, view, '/' + mod if mod else '')
        if PICS:
            PICS.mkdir(parents=True, exist_ok=True)
            pg.screenshot(path=str(PICS / (label.replace(' ', '_').replace('/', '-') + '.png')), full_page=True)
        if mod in ('alarm', 'note') or view == 'community':
            pg.evaluate(SEED)
            pg.wait_for_timeout(60)
            want = {'alarm': '.al-row', 'note': '.nt-row'}.get(mod)
            if want:   # the seeded lists are really on the page, or the measuring above proves nothing
                check(pg.locator(want).count() > 0, '%s %d %s: the seeded list is drawn (%s)' % (lang, width, mod, want))
        found = pg.evaluate(MEASURE) + pg.evaluate(MEASURE_TEXT)
        if mod == 'note':   # the memo list too
            pg.evaluate("nt.tab = 'memo'; ntDraw()")
            check(pg.locator('.nt-row').count() > 0, '%s %d memo list is drawn' % (lang, width))
            found += pg.evaluate(MEASURE) + pg.evaluate(MEASURE_TEXT)
            pg.evaluate("nt.tab = 'todo'; ntDraw()")
        for kind, what, detail in found:
            key = (kind, what)
            if key in seen:
                continue
            seen[key] = 1
            check(False, '%s: %s %s (%s)' % (label, kind, what, detail))
        if not found:
            passed[0] += 1
    for e in errors:
        check(False, '%s %d: page error %s' % (lang, width, e[:200]))
    ctx.close()


def main():
    global URL
    class Quiet(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *a):
            pass
    handler = functools.partial(Quiet, directory=str(WEB))
    srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    URL = 'http://127.0.0.1:%d/index.html' % srv.server_address[1]
    with sync_playwright() as p:
        browser = p.chromium.launch()
        for lang, locale in LANGS:
            for width in WIDTHS:
                run(browser, lang, locale, width)
        browser.close()
    srv.shutdown()
    print('%d passed, %d failed' % (passed[0], len(fails)))
    sys.exit(1 if fails else 0)


main()
