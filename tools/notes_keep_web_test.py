"""The web page's Keep-like 메모 features (server/notes.html, docs/SERVER.md "메모") in a real browser: the built page served locally and the
server faked in the page (a small store that answers notes / noteSet / noteArc / noteDel / noteImport like server/Notes.js), so it runs offline.

Checks: a server without feat 2 shows the page as it was (no menu, pin, colour, checklist button; "[ ] x" stays text); pin (button, 고정됨
caption, noteSet {pin}); the 12 swatches (names, noteSet {c}); every one of the 11 colours keeps its text, label, muted text and late chip
at contrast >= 4.5 in light and dark; a checklist line is a checkbox, a tap sends the text with that one line changed, the "2/5" chip; the
checklist button and Enter on a checklist line; labels (#word) drawn in the accent, the chips filter and press again shows all; 보관 with
되돌리기, 보관함 (open, restore, delete), Keep으로 보내기 copies and opens keep.new; Keep에서 가져오기: a Takeout .zip (deflate, stored, zip64)
and .json files, the summary (n notes, n archived, n skipped), lots of at most 100, a second import adds nothing; nothing spills out of the
card at 320 px.
    python tools/build_web.py && python -X utf8 tools/notes_keep_web_test.py [build/web]    (--pics keeps screenshots in build/keep-pics)
"""
import functools
import http.server
import json
import struct
import sys
import tempfile
import threading
import zipfile
from pathlib import Path

from playwright.sync_api import sync_playwright

ARGS = [a for a in sys.argv[1:] if not a.startswith('--')]
PICS = '--pics' in sys.argv
WEB = Path(ARGS[0] if ARGS else Path(__file__).resolve().parent.parent / 'build' / 'web')
PIC_DIR = Path(__file__).resolve().parent.parent / 'build' / 'keep-pics'

FAKE = """
(function () {
  var F = window.__fake = { items: [], arc: [], seq: 1, feat: 2, calls: [], n: 0 };
  function sorted() {   // pinned first inside each list, as server/Notes.js does
    var out = [];
    [0, 1].forEach(function (k) {
      var open = F.items.filter(function (i) { return (i.k || 0) === k && !i.done; });
      out = out.concat(open.filter(function (i) { return i.pin; }), open.filter(function (i) { return !i.pin; }));
    });
    return out.concat(F.items.filter(function (i) { return i.done; }));
  }
  F.view = function () {
    var v = { now: Date.now(), seq: F.seq, max: 50, text: 10000, memoText: 10000, items: JSON.parse(JSON.stringify(sorted())), draft: null };
    if (F.feat) { v.feat = F.feat; v.arc = F.arc.length; }
    return v;
  };
  F.add = function (o) { F.items.push(Object.assign({ id: 'n' + ('0000000' + (++F.n).toString(16)).slice(-8), text: '', due: 0, done: 0, k: 1, pin: 0, c: 0, ord: 0 }, o)); };
  window.call = function (fn, args, done, refused) {
    F.calls.push({ fn: fn, args: JSON.parse(JSON.stringify(args)) });
    setTimeout(function () {
      var id, p, it, v;
      if (fn === 'notes') return done(F.view());
      if (fn === 'noteArc') return done({ now: Date.now(), max: 300, items: F.arc.slice() });
      if (fn === 'noteSet') {
        id = args[1]; p = args[2];
        it = F.items.filter(function (x) { return x.id === id; })[0];
        if (p.arc === 0) {
          var old = F.arc.filter(function (x) { return x.id === id; })[0];
          if (!old) return refused && refused('not_found: none');
          F.arc = F.arc.filter(function (x) { return x !== old; });
          F.items.push({ id: old.id, text: old.text, due: 0, done: 0, k: old.k, pin: 0, c: old.c, ord: 99 });
        } else if (!it) { return refused && refused('not_found: none'); }
        else if (p.arc === 1) { F.arc.unshift({ id: it.id, text: it.text, k: it.k, c: it.c, at: Date.now(), arc: Date.now() }); F.items = F.items.filter(function (x) { return x !== it; }); }
        else { ['pin', 'c', 'text', 'done'].forEach(function (g) { if (p[g] !== undefined) it[g] = p[g]; }); }
        F.seq++;
        return done(F.view());
      }
      if (fn === 'noteDel') {
        var ids = [].concat(args[1]);
        F.items = F.items.filter(function (x) { return ids.indexOf(x.id) < 0; });
        F.arc = F.arc.filter(function (x) { return ids.indexOf(x.id) < 0; });
        F.seq++;
        return done(F.view());
      }
      if (fn === 'noteImport') {
        var list = args[1], c = { added: 0, archived: 0, skipped: 0, left: 0 };
        list.forEach(function (x) {
          if (F.items.concat(F.arc).some(function (y) { return y.id === x.id; })) { c.skipped++; return; }
          var open = F.items.filter(function (y) { return (y.k || 0) === x.k && !y.done; }).length;
          if (x.arc || open >= 50) { F.arc.push({ id: x.id, text: x.text, k: x.k, c: x.c, at: x.at, arc: x.at }); c.archived++; }
          else { F.items.push({ id: x.id, text: x.text, due: 0, done: 0, k: x.k, pin: x.pin, c: x.c, ord: 99 }); c.added++; }
        });
        F.seq++;
        v = F.view(); v.added = c.added; v.archived = c.archived; v.skipped = c.skipped; v.left = c.left;
        return done(v);
      }
      if (fn === 'noteDraft') return done({ draft: null });
      done(F.view());
    }, 0);
  };
  window.token = 'x';
})();
"""

SHOW = ("var e = document.getElementById('noteCard'); e.hidden = false; e.style.display = 'block'; "
        "while ((e = e.parentElement)) { e.hidden = false; e.style.display = 'block'; } nt.tab = 'memo'; localStorage.setItem('aimonNoteTab', 'memo');")

fails, passed = [], [0]


def check(ok, what):
    if ok:
        passed[0] += 1
    else:
        print('FAIL ' + what)
        fails.append(what)


def open_page(browser, width=900, scheme='light', init=''):
    ctx = browser.new_context(viewport={'width': width, 'height': 1000}, color_scheme=scheme, locale='ko-KR', permissions=['clipboard-read', 'clipboard-write'])
    if init:
        ctx.add_init_script(init)
    pg = ctx.new_page()
    pg.goto(URL)
    pg.wait_for_function("typeof nt === 'object' && typeof ntListen === 'function' && typeof ntKeepNote === 'function'")
    pg.evaluate(FAKE)
    pg.evaluate(SHOW)
    return ctx, pg


def load(pg, items=(), arc=(), feat=2):
    pg.evaluate("(function (items, arc, feat) { var F = __fake; F.items = []; F.arc = arc; F.feat = feat; items.forEach(function (o) { F.add(o); }); nt.arc.items = []; nt.arcOn = false; nt.label = '';"
                " ntRender(F.view()); })(%s, %s, %d)" % (json.dumps(list(items)), json.dumps(list(arc)), feat))


def wait_calls(pg, n):
    pg.wait_for_function("__fake.calls.length >= %d" % n)


def last_call(pg):
    return pg.evaluate("__fake.calls[__fake.calls.length - 1]")


def reset(pg):
    pg.evaluate("__fake.calls = []")


def vis(pg, sel):
    return pg.evaluate("(function (e) { return !!e && e.offsetWidth > 0 && getComputedStyle(e).display !== 'none'; })(document.querySelector(%s))" % json.dumps(sel))


CONTRAST = """
(function () {
  function parse(v) {
    var m = /^rgba?\\(([^)]+)\\)$/.exec(v), a;
    if (m) { a = m[1].split(/[ ,\\/]+/).map(Number); return [a[0], a[1], a[2], a.length > 3 ? a[3] : 1]; }
    m = /^color\\(srgb ([^)]+)\\)$/.exec(v);
    if (m) { a = m[1].split(/[ \\/]+/).map(Number); return [a[0] * 255, a[1] * 255, a[2] * 255, a.length > 3 ? a[3] : 1]; }
    return [0, 0, 0, 0];
  }
  function over(top, base) { var a = top[3]; return [top[0] * a + base[0] * (1 - a), top[1] * a + base[1] * (1 - a), top[2] * a + base[2] * (1 - a), 1]; }
  function bgOf(el) {
    var layers = [], n = el;
    while (n && n.nodeType === 1) { var c = parse(getComputedStyle(n).backgroundColor); if (c[3] > 0) layers.push(c); if (c[3] === 1) break; n = n.parentElement; }
    var base = [255, 255, 255, 1];
    for (var i = layers.length - 1; i >= 0; i--) base = over(layers[i], base);
    return base;
  }
  function lum(c) { var f = function (x) { x /= 255; return x <= 0.03928 ? x / 12.92 : Math.pow((x + 0.055) / 1.055, 2.4); }; return 0.2126 * f(c[0]) + 0.7152 * f(c[1]) + 0.0722 * f(c[2]); }
  window.__ratio = function (el) {
    var bg = bgOf(el), fg = over(parse(getComputedStyle(el).color), bg), a = lum(fg), b = lum(bg);
    return (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05);
  };
})();
"""


def old_server(pg):
    """no feat: the page as it was"""
    load(pg, [dict(text='[ ] a\n[x] b #tag', k=1, pin=0, c=3)], feat=0)
    check(not vis(pg, '#noteMenuBtn'), 'old: no head menu')
    check(not vis(pg, '.nt-ck'), 'old: no checklist button')
    check(not vis(pg, '.nt-pinb') and not vis(pg, '.nt-ckb') and not vis(pg, '.nt-tag'), 'old: no pin button, checkbox or label')
    check(pg.evaluate("document.querySelector('.nt-row').className.indexOf('nc') < 0"), 'old: no colour')
    check('[ ] a' in pg.evaluate("document.querySelector('.nt-text').textContent"), 'old: a checklist line stays text')
    pg.evaluate("document.querySelector('[data-nt-edit]').click()")
    check(not vis(pg, '.nt-swatches') and not vis(pg, '[data-nt-arc]') and not vis(pg, '[data-nt-keep]'), 'old: the panel has no swatches, 보관 or Keep')


def pin_and_colour(pg):
    load(pg, [dict(text='plain one', k=1), dict(text='plain two', k=1), dict(text='pinned', k=1, pin=1)])
    check(pg.evaluate("document.querySelector('.nt-row').textContent.indexOf('pinned') >= 0"), 'pin: the pinned note is first')
    caps = pg.evaluate("Array.prototype.map.call(document.querySelectorAll('.nt-cap2'), function (e) { return e.textContent; })")
    check(caps == ['고정됨', '기타'], 'pin: captions 고정됨 / 기타 (%r)' % caps)
    check(pg.evaluate("document.querySelector('.nt-pinb[aria-pressed=true]') !== null && document.querySelectorAll('.nt-pinb').length === 3"), 'pin: a button on each row, pressed on the pinned one')
    reset(pg)
    pg.evaluate("document.querySelectorAll('.nt-pinb')[2].click()")   # 'plain two' is the 3rd row
    wait_calls(pg, 1)
    c = last_call(pg)
    check(c['fn'] == 'noteSet' and c['args'][2] == {'pin': 1}, 'pin: noteSet {pin: 1} (%r)' % c)
    pg.wait_for_function("document.querySelectorAll('.nt-pinb[aria-pressed=true]').length === 2")
    # unpin: the note goes FIRST among the unpinned (the server's rule), so a pin pressed by mistake loses no place
    reset(pg)
    order = pg.evaluate("(function () { document.querySelector('.nt-pinb[aria-pressed=true]').click(); return Array.prototype.map.call(document.querySelectorAll('.nt-row .nt-text'), function (e) { return e.textContent.trim(); }); })()")   # the first pinned row; read before the fake server answers
    check(order == ['pinned', 'plain two', 'plain one'], 'pin: an unpinned note lands first among the unpinned (right under the pinned) (%r)' % order)
    # colour: the panel's 12 swatches, with names
    pg.evaluate("document.querySelector('[data-nt-edit]').click()")
    names = pg.evaluate("Array.prototype.map.call(document.querySelectorAll('.nt-sw'), function (b) { return b.getAttribute('aria-label'); })")
    check(len(names) == 12 and len(set(names)) == 12 and all(names), 'colour: 12 swatches with a name each (%r)' % names)
    check(pg.evaluate("(function () { var s = document.querySelectorAll('.nt-sw'); return s[6].getBoundingClientRect().top > s[0].getBoundingClientRect().top + 10 && s[5].getBoundingClientRect().top === s[0].getBoundingClientRect().top; })()"),
          'colour: two rows of six')
    reset(pg)
    pg.evaluate("document.querySelector('.nt-sw[data-c=\"4\"]').click()")
    wait_calls(pg, 1)
    c = last_call(pg)
    check(c['args'][2] == {'c': 4}, 'colour: noteSet {c: 4} (%r)' % c)
    pg.wait_for_function("document.querySelector('.nt-row.nc4') !== null")
    check(pg.evaluate("document.querySelector('.nt-sw[data-c=\"4\"]').getAttribute('aria-pressed') === 'true'"), 'colour: the swatch is pressed')


def contrast(pg, scheme):
    pg.evaluate(CONTRAST)
    worst = [99, '']
    for c in range(1, 12):
        load(pg, [dict(text='Heading line\n[ ] open item\n[x] done item\nsee #label and more', k=1, c=c),
                  dict(text='a to-do', k=0, c=c, due=1)])
        pg.evaluate("nt.tab = 'memo'; ntDraw()")
        pg.evaluate("document.querySelector('.nt-row').scrollIntoView()")
        row = pg.evaluate("""(function () {
            var r = document.querySelector('.nt-row'), out = {};
            out.text = __ratio(r.querySelector('.nt-ln'));
            out.tag = __ratio(r.querySelector('.nt-tag'));
            out.muted = __ratio(r.querySelector('.nt-cl.on .nt-clt'));
            out.chip = __ratio(r.querySelector('.nt-meta .chip'));
            out.act = __ratio(r.querySelector('.nt-act'));
            out.pin = __ratio(r.querySelector('.nt-pinb'));
            return out;
        })()""")
        for k, v in row.items():
            if v < worst[0]:
                worst = [v, 'c%d %s' % (c, k)]
            check(v >= 4.5, '%s: colour %d %s contrast %.2f >= 4.5' % (scheme, c, k, v))
        if c == 1 or c == 3:   # the late chip of a to-do
            pg.evaluate("nt.tab = 'todo'; ntDraw()")
            late = pg.evaluate("(function () { var e = document.querySelector('.nt-row .chip.late'); return e ? __ratio(e) : -1; })()")
            check(late >= 4.5, '%s: colour %d late chip contrast %.2f >= 4.5' % (scheme, c, late))
            pg.evaluate("nt.tab = 'memo'; ntDraw()")
    print('  %s worst contrast %.2f (%s)' % (scheme, worst[0], worst[1]))


def checklist(pg):
    load(pg, [dict(text='Shopping\n[ ] milk\n[x] eggs\n[ ] bread', k=1)])
    check(pg.evaluate("document.querySelectorAll('.nt-ckb').length") == 3, 'checklist: three checkboxes')
    check(pg.evaluate("document.querySelector('.nt-meta .chip').textContent.replace(/\\s|checklist/g, '')") == '1/3', 'checklist: the 1/3 chip')
    check(pg.evaluate("document.querySelectorAll('.nt-ckb.on').length") == 1, 'checklist: one checked')
    reset(pg)
    pg.evaluate("document.querySelectorAll('.nt-ckb')[0].click()")
    wait_calls(pg, 1)
    c = last_call(pg)
    check(c['fn'] == 'noteSet' and c['args'][2] == {'text': 'Shopping\n[x] milk\n[x] eggs\n[ ] bread'}, 'checklist: a tap changes that one line (%r)' % c)
    pg.wait_for_function("document.querySelectorAll('.nt-ckb.on').length === 2")
    check(pg.evaluate("document.querySelector('.nt-meta .chip').textContent.replace(/\\s|checklist/g, '')") == '2/3', 'checklist: 2/3 now')
    # the composer's button and Enter
    pg.evaluate("document.getElementById('memoForm').hidden = false")
    pg.fill('#memoText', 'one\ntwo')
    pg.evaluate("var f = document.getElementById('memoText'); f.focus(); f.setSelectionRange(0, f.value.length)")
    pg.click('#memoForm .nt-ck')
    check(pg.input_value('#memoText') == '[ ] one\n[ ] two', 'composer: the button puts [ ] on the selected lines (%r)' % pg.input_value('#memoText'))
    pg.click('#memoForm .nt-ck')
    check(pg.input_value('#memoText') == 'one\ntwo', 'composer: again takes it off (%r)' % pg.input_value('#memoText'))
    pg.fill('#memoText', '[ ] milk')
    pg.evaluate("var f = document.getElementById('memoText'); f.focus(); f.setSelectionRange(8, 8)")
    pg.keyboard.press('Enter')
    check(pg.input_value('#memoText') == '[ ] milk\n[ ] ', 'composer: Enter on a checklist line starts the next (%r)' % pg.input_value('#memoText'))
    pg.keyboard.press('Enter')
    check(pg.input_value('#memoText') == '[ ] milk\n', 'composer: Enter on an empty one ends the list (%r)' % pg.input_value('#memoText'))
    pg.fill('#memoText', '')
    # the 할 일 field: Enter on a checklist line does not send
    pg.evaluate("nt.tab = 'todo'; ntDraw()")
    reset(pg)
    pg.fill('#noteText', '[ ] a')
    pg.evaluate("var f = document.getElementById('noteText'); f.focus(); f.setSelectionRange(5, 5)")
    pg.keyboard.press('Enter')
    check(pg.input_value('#noteText') == '[ ] a\n[ ] ' and pg.evaluate("__fake.calls.filter(function (c) { return c.fn === 'noteAdd'; }).length") == 0,
          'composer: Enter on a checklist line in the 할 일 field adds a line, no send (%r)' % pg.input_value('#noteText'))
    pg.fill('#noteText', '')
    # the editor
    load(pg, [dict(text='alpha\nbeta', k=1)])
    pg.evaluate("nt.tab = 'memo'; ntDraw(); document.querySelector('[data-nt-edit]').click()")
    pg.evaluate("var f = document.getElementById('ntEditText'); f.focus(); f.setSelectionRange(0, 0)")
    pg.click('.nt-edit [data-ck]')
    check(pg.input_value('#ntEditText') == '[ ] alpha\nbeta', 'editor: the button works there too (%r)' % pg.input_value('#ntEditText'))


def labels(pg):
    load(pg, [dict(text='a #work note', k=1), dict(text='b #home note', k=1), dict(text='c #Work again', k=1), dict(text='d plain', k=1), dict(text='no #123 tag', k=1)])
    check(pg.evaluate("document.querySelectorAll('.nt-tag').length") == 3, 'labels: three drawn (a digits-only one is not a label)')
    chips = pg.evaluate("Array.prototype.map.call(document.querySelectorAll('.nt-lab'), function (b) { return b.textContent; })")
    check(chips == ['#home', '#work'], 'labels: chips %r' % chips)
    pg.click('.nt-lab[data-nt-lab=work]')
    check(pg.evaluate("document.querySelectorAll('.nt-row').length") == 2, 'labels: a chip filters')
    pg.click('.nt-lab[data-nt-lab=work]')
    check(pg.evaluate("document.querySelectorAll('.nt-row').length") == 5, 'labels: pressed again shows all')


def archive(pg):
    load(pg, [dict(text='keep me', k=1, pin=1), dict(text='archive me', k=1), dict(text='other', k=1)])
    pg.evaluate("document.querySelectorAll('[data-nt-edit]')[1].click()")
    reset(pg)
    pg.click('[data-nt-arc]')
    wait_calls(pg, 1)
    c = last_call(pg)
    check(c['fn'] == 'noteSet' and c['args'][2] == {'arc': 1}, '보관: noteSet {arc: 1} (%r)' % c)
    pg.wait_for_function("document.querySelectorAll('.nt-row').length === 2")
    try: pg.wait_for_function("document.getElementById('msg').classList.contains('undo')", timeout=5000)   # the row hides at once; the toast comes with the server's answer
    except Exception: pass
    check(pg.evaluate("document.getElementById('msg').classList.contains('undo')"), '보관: 되돌리기 shows')
    check('(1)' in pg.evaluate("document.getElementById('noteMenuArc').textContent"), '보관: the menu counts it')
    reset(pg)
    pg.click('#undoBtn')
    pg.wait_for_function("document.querySelectorAll('.nt-row').length === 3")
    # only the noteSet calls: the archive list's own reload (noteArc) may land before or after reset()
    sets = "__fake.calls.filter(function (c) { return c.fn === 'noteSet'; })"
    try: pg.wait_for_function(sets + ".length >= 2", timeout=5000)
    except Exception: pass
    c = pg.evaluate(sets + ".map(function (c) { return c.args[2]; })")
    check(len(c) == 2 and c[0] == {'arc': 0} and 'after' in c[1], '보관: 되돌리기 restores, then puts it back in place (%r)' % c)
    # the archive view
    pg.evaluate("__fake.arc = [{ id: 'n000000aa', text: 'old [x] note', k: 1, c: 2, at: 1, arc: 1700000000000 }, { id: 'n000000bb', text: 'older', k: 1, c: 0, at: 1, arc: 1600000000000 }]; ntRender(__fake.view())")
    pg.click('#noteMenuBtn')
    check(vis(pg, '#noteMenu') and pg.evaluate("document.getElementById('noteMenuBtn').getAttribute('aria-expanded')") == 'true', 'menu: opens')
    pg.click('[data-nt-mi=arc]')
    pg.wait_for_function("document.querySelectorAll('.nt-arcrow').length === 2")
    check(vis(pg, '#noteArcHead') and not vis(pg, '#noteForm') and not vis(pg, '#memoForm') and not vis(pg, '#noteTabs'), 'archive: its own view')
    check(pg.evaluate("document.getElementById('noteArcCount').textContent") != '', 'archive: the count')
    reset(pg)
    pg.click('[data-nt-unarc=n000000aa]')
    wait_calls(pg, 1)
    c = last_call(pg)
    check(c['fn'] == 'noteSet' and c['args'][2] == {'arc': 0}, 'archive: restore sends {arc: 0}')
    pg.wait_for_function("document.querySelectorAll('.nt-arcrow').length === 1")
    pg.click('[data-nt-del=n000000bb]')
    check(pg.evaluate("document.querySelectorAll('.nt-arcrow').length") == 0, 'archive: a delete takes the row away at once')
    pg.click('#undoBtn')
    check(pg.evaluate("document.querySelectorAll('.nt-arcrow').length") == 1, 'archive: 되돌리기 brings it back')
    pg.click('#noteArcBack')
    check(vis(pg, '#noteTabs') and not vis(pg, '#noteArcHead'), 'archive: back to the lists')


def keep_send(pg):
    load(pg, [dict(text='to keep', k=1)])
    pg.evaluate("window.__opened = []; window.open = function (u) { window.__opened.push(u); return null; }; 0")
    pg.evaluate("document.querySelector('[data-nt-edit]').click()")
    pg.click('[data-nt-keep]')
    pg.wait_for_function("__opened.length === 1")
    check(pg.evaluate("__opened[0]") == 'https://keep.new', 'Keep: keep.new opens')
    check(pg.evaluate("navigator.clipboard.readText()") == 'to keep', 'Keep: the text is copied')
    check('Keep' in pg.evaluate("document.getElementById('msg').textContent") or '복사' in pg.evaluate("document.getElementById('msg').textContent"), 'Keep: it says so')


def keep_note():
    pass


def takeout(tmp):
    """a Takeout: Keep/*.json + html + Labels.txt, in a zip (deflate, stored and a hand-made zip64) and as loose json files"""
    notes = {
        'Keep/a.json': dict(title='Groceries', listContent=[dict(text='milk', isChecked=False), dict(text='eggs', isChecked=True)], color='YELLOW', isPinned=True,
                            isArchived=False, isTrashed=False, labels=[dict(name='home life')], createdTimestampUsec=1700000000000000, userEditedTimestampUsec=1700000100000000),
        'Keep/b.json': dict(title='', textContent='plain text', color='DEFAULT', isTrashed=False, isArchived=True, createdTimestampUsec=1690000000000000, userEditedTimestampUsec=1690000000000000),
        'Keep/c.json': dict(title='trashed', textContent='x', isTrashed=True, createdTimestampUsec=1680000000000000),
        'Keep/d.json': dict(title='', textContent='', isTrashed=False, isArchived=False, createdTimestampUsec=1670000000000000),
        'Keep/e.json': dict(title='Pink one', textContent='한글 메모', color='PINK', isTrashed=False, createdTimestampUsec=1660000000000000, userEditedTimestampUsec=1660000000000000),
        'Keep/notanote.json': dict(foo=1),
        # a full Takeout also holds Google Photos' .json files (they have a title but none of Keep's own fields): never notes, never counted
        'Google Photos/IMG_1.json': dict(title='IMG_1.jpg', description='', imageViews='3', creationTime=dict(timestamp='1', formatted='x'), photoTakenTime=dict(timestamp='1')),
        'Google Photos/IMG_2.json': dict(title='IMG_2.jpg', textContent='', url='https://photos.google.com/x'),
    }
    z = Path(tmp) / 'takeout.zip'
    with zipfile.ZipFile(z, 'w', zipfile.ZIP_DEFLATED) as f:
        for n, o in notes.items():
            f.writestr('Takeout/' + n, json.dumps(o))
        f.writestr('Takeout/Keep/a.html', '<html></html>')
        f.writestr('Takeout/Keep/Labels.txt', 'home life\n')
        f.writestr('Takeout/Keep/pic.jpg', b'\xff\xd8not an image')
    stored = Path(tmp) / 'stored.zip'
    with zipfile.ZipFile(stored, 'w', zipfile.ZIP_STORED) as f:
        for n, o in notes.items():
            f.writestr('Takeout/' + n, json.dumps(o))
    loose = []
    for n, o in notes.items():
        p = Path(tmp) / n.split('/')[-1]
        p.write_text(json.dumps(o), encoding='utf-8')
        loose.append(str(p))
    # a zip64 archive made by hand: one stored entry, sizes and offset in the zip64 extra field, the zip64 end records
    name = b'Takeout/Keep/z.json'
    body = json.dumps(dict(title='Zip64', textContent='big zip', isTrashed=False, isArchived=False, createdTimestampUsec=1650000000000000)).encode()
    local = struct.pack('<IHHHHHIIIHH', 0x04034b50, 45, 0, 0, 0, 0, 0, 0xffffffff, 0xffffffff, len(name), 20) + name + struct.pack('<HHQQ', 1, 16, len(body), len(body))
    cd_off = len(local) + len(body)
    cd = struct.pack('<IHHHHHHIIIHHHHHII', 0x02014b50, 45, 45, 0, 0, 0, 0, 0, 0xffffffff, 0xffffffff, len(name), 28, 0, 0, 0, 0, 0xffffffff) + name + \
        struct.pack('<HHQQQ', 1, 24, len(body), len(body), 0)
    z64 = struct.pack('<IQHHIIQQQQ', 0x06064b50, 44, 45, 45, 0, 0, 1, 1, len(cd), cd_off)
    loc = struct.pack('<IIQI', 0x07064b50, 0, cd_off + len(cd), 1)
    eocd = struct.pack('<IHHHHIIH', 0x06054b50, 0xffff, 0xffff, 0xffff, 0xffff, 0xffffffff, 0xffffffff, 0)
    z4 = Path(tmp) / 'zip64.zip'
    z4.write_bytes(local + body + cd + z64 + loc + eocd)
    return z, stored, loose, z4


def importing(pg, tmp):
    z, stored, loose, z4 = takeout(tmp)
    load(pg, [], feat=2)
    # the note converter on its own
    n = pg.evaluate("ntKeepNote(%s)" % json.dumps(dict(title='T', listContent=[dict(text='a', isChecked=True), dict(text='', isChecked=False), dict(text='b')], color='TEAL', isPinned=True, isTrashed=False, isArchived=False,
                                                           labels=[dict(name='a b'), dict(name='a_b')], createdTimestampUsec=5000000, userEditedTimestampUsec=6000000)))
    check(n['text'] == 'T\n[x] a\n[ ] b\n#a_b' and n['c'] == 5 and n['pin'] == 1 and n['arc'] == 0 and n['at'] == 6000 and n['k'] == 1 and len(n['id']) == 9 and n['id'][0] == 'n', 'import: a Keep list note (%r)' % n)
    check(pg.evaluate("ntKeepNote({ title: 't', isTrashed: true })") is None and pg.evaluate("ntKeepNote({ foo: 1 })") is False and pg.evaluate("ntKeepNote({ title: 'IMG_1.jpg', description: '' })") is False and pg.evaluate("ntKeepNote({ title: ' ', textContent: '', isTrashed: false })") is None,
          'import: trashed and empty are left out; a Photos-style .json or a non-note is no Keep note at all (false, not counted)')
    check(pg.evaluate("ntKeepNote({ title: 't', isArchived: true, isPinned: true }).pin") == 0, 'import: an archived note is not pinned')
    for what, files, notes_, arc, skipped in (('zip', [z], 2, 1, 2), ('stored zip', [stored], 2, 1, 2), ('json files', loose, 2, 1, 2), ('zip64', [z4], 1, 0, 0)):
        pg.evaluate("document.getElementById('ntImpDlg').close && 0; ntImpOpen()")
        pg.set_input_files('#ntImpFile', [str(x) for x in files])
        pg.wait_for_function("document.getElementById('ntImpSum').textContent !== '' && document.getElementById('ntImpSum').textContent.indexOf('읽는') < 0 && document.getElementById('ntImpSum').textContent.indexOf('Reading') < 0")
        sumt = pg.evaluate("document.getElementById('ntImpSum').textContent")
        want = '메모 %d개 · 보관함 %d개 · 건너뜀 %d개' % (notes_, arc, skipped)
        check(sumt == want, 'import %s: the summary %r (want %r), error %r' % (what, sumt, want, pg.evaluate("document.getElementById('ntImpErr').textContent")))
        check(not pg.evaluate("document.getElementById('ntImpGo').disabled"), 'import %s: 가져오기 enabled' % what)
        pg.evaluate("document.getElementById('ntImpDlg').close()")
    # the real import: the zip
    pg.evaluate("ntImpOpen()")
    pg.set_input_files('#ntImpFile', [str(z)])
    pg.wait_for_function("!document.getElementById('ntImpGo').disabled")
    reset(pg)
    pg.click('#ntImpGo')
    pg.wait_for_function("document.getElementById('ntImpSum').textContent.indexOf('가져왔어요') >= 0")
    calls = pg.evaluate("__fake.calls.filter(function (c) { return c.fn === 'noteImport'; })")
    check(len(calls) == 1 and len(calls[0]['args'][1]) == 3, 'import: one lot of 3 notes (%d lots)' % len(calls))
    lot = calls[0]['args'][1]
    check([x['text'] for x in lot][0].startswith('Groceries') and lot[-1]['arc'] == 1, 'import: pinned first, the archived last')
    check(pg.evaluate("document.getElementById('ntImpSum').textContent") == '메모 2개와 보관함 1개를 가져왔어요.', 'import: result %r' % pg.evaluate("document.getElementById('ntImpSum').textContent"))
    check(pg.evaluate("__fake.items.length") == 2 and pg.evaluate("__fake.arc.length") == 1 and pg.evaluate("nt.arcN") == 1, 'import: the notes are in')
    # again: nothing new
    pg.evaluate("document.getElementById('ntImpDlg').close(); ntImpOpen()")
    pg.set_input_files('#ntImpFile', [str(z)])
    pg.wait_for_function("!document.getElementById('ntImpGo').disabled")
    pg.click('#ntImpGo')
    pg.wait_for_function("document.getElementById('ntImpSum').textContent.indexOf('가져왔어요') >= 0")
    check(pg.evaluate("__fake.items.length") == 2 and pg.evaluate("__fake.arc.length") == 1, 'import: a second import adds nothing')
    check('이미 있어서 건너뛴 것 3개' in pg.evaluate("document.getElementById('ntImpSum').textContent"), 'import: it says what was already there (%r)' % pg.evaluate("document.getElementById('ntImpSum').textContent"))
    pg.evaluate("document.getElementById('ntImpDlg').close()")
    # lots of at most 100
    big = [dict(title='n%d' % i, textContent='body %d' % i, isTrashed=False, isArchived=False, createdTimestampUsec=1600000000000000 + i * 1000000) for i in range(230)]
    for i, o in enumerate(big):
        (Path(tmp) / ('big%03d.json' % i)).write_text(json.dumps(o), encoding='utf-8')
    load(pg, [], feat=2)
    pg.evaluate("ntImpOpen()")
    pg.set_input_files('#ntImpFile', [str(Path(tmp) / ('big%03d.json' % i)) for i in range(230)])
    pg.wait_for_function("!document.getElementById('ntImpGo').disabled", timeout=20000)
    reset(pg)
    pg.click('#ntImpGo')
    pg.wait_for_function("document.getElementById('ntImpSum').textContent.indexOf('가져왔어요') >= 0", timeout=20000)
    sizes = pg.evaluate("__fake.calls.filter(function (c) { return c.fn === 'noteImport'; }).map(function (c) { return c.args[1].length; })")
    check(sizes == [100, 100, 30], 'import: lots of 100, 100, 30 (%r)' % sizes)
    check(pg.evaluate("__fake.items.length") == 50 and pg.evaluate("__fake.arc.length") == 180, 'import: a list takes 50, the rest goes to the archive (%d / %d)' % (pg.evaluate("__fake.items.length"), pg.evaluate("__fake.arc.length")))
    # a file that is no Takeout
    bad = Path(tmp) / 'bad.zip'
    bad.write_bytes(b'not a zip at all')
    pg.evaluate("document.getElementById('ntImpDlg').close(); ntImpOpen()")
    pg.set_input_files('#ntImpFile', [str(bad)])
    pg.wait_for_function("document.getElementById('ntImpErr').textContent !== ''")
    check(pg.evaluate("document.getElementById('ntImpGo').disabled"), 'import: a file that is no zip enables nothing')
    pg.evaluate("document.getElementById('ntImpDlg').close()")


def narrow(browser):
    ctx, pg = open_page(browser, 320)
    long_text = 'Title that is long enough to wrap at a narrow width ' + 'x' * 60 + '\n[ ] ' + 'a very long checklist item ' * 6 + '\n#' + 'l' * 30 + ' #another_label'
    load(pg, [dict(text=long_text, k=1, c=7, pin=1), dict(text=long_text, k=1, c=1), dict(text='short', k=1)])
    pg.evaluate("document.querySelectorAll('[data-nt-edit]')[0].click()")
    bad = pg.evaluate("""(function () {
        var card = document.getElementById('noteCard'), cb = card.getBoundingClientRect(), out = [];
        Array.prototype.forEach.call(card.querySelectorAll('button, .chip, .nt-text, .nt-clt, .nt-tag, .nt-sw, .nt-lab, .nt-edit, .nt-swatches'), function (e) {
            if (!e.offsetWidth) return;
            var r = e.getBoundingClientRect();
            if (r.right > cb.right + 1 || r.left < cb.left - 1) out.push(e.className + ' ' + Math.round(r.left) + '-' + Math.round(r.right) + ' vs ' + Math.round(cb.left) + '-' + Math.round(cb.right));
            if (e.scrollWidth > e.clientWidth + 1 && getComputedStyle(e).overflowX === 'visible' && e.children.length === 0 && /chip|btn/.test(e.className) && e.className.indexOf('nt-ckb') < 0) out.push('text spills ' + e.className);
        });
        return out;
    })()""")
    check(not bad, '320 px: nothing leaves the card (%r)' % bad[:4])
    if PICS:
        PIC_DIR.mkdir(parents=True, exist_ok=True)
        pg.locator('#noteCard').screenshot(path=str(PIC_DIR / 'narrow-320.png'))
    ctx.close()


def menu_a11y(pg):
    load(pg, [dict(text='x', k=1)])
    pg.focus('#noteMenuBtn')
    pg.keyboard.press('Enter')
    check(pg.evaluate("document.activeElement.dataset.ntMi") == 'arc', 'menu: Enter opens it and focuses the first item')
    pg.keyboard.press('ArrowDown')
    check(pg.evaluate("document.activeElement.dataset.ntMi") == 'imp', 'menu: the arrow keys move')
    pg.keyboard.press('Escape')
    check(not vis(pg, '#noteMenu') and pg.evaluate("document.activeElement.id") == 'noteMenuBtn', 'menu: Escape closes it and returns the focus')
    pg.click('#noteMenuBtn')
    pg.mouse.click(5, 5)
    check(not vis(pg, '#noteMenu'), 'menu: a click outside closes it')
    # a menu item chosen by key leads somewhere that holds the focus, and Back / Esc return it to the menu button
    pg.focus('#noteMenuBtn')
    pg.keyboard.press('Enter')
    pg.keyboard.press('Enter')
    pg.wait_for_function("document.getElementById('noteArcHead') && !document.getElementById('noteArcHead').hidden")
    at = pg.evaluate("document.activeElement.id || document.activeElement.tagName")
    check(at != 'BODY', 'menu: the archive view holds the focus (%s)' % at)
    pg.focus('#noteArcBack')
    pg.keyboard.press('Enter')
    at = pg.evaluate("document.activeElement.id || document.activeElement.tagName")
    check(at == 'noteMenuBtn', 'menu: Back from the archive returns the focus to the menu button (%s)' % at)
    pg.keyboard.press('Enter')
    pg.keyboard.press('ArrowDown')
    pg.keyboard.press('Enter')
    pg.wait_for_function("document.getElementById('ntImpDlg').open")
    pg.keyboard.press('Escape')
    pg.wait_for_timeout(150)
    at = pg.evaluate("document.activeElement.id || document.activeElement.tagName")
    check(at == 'noteMenuBtn', 'menu: Esc from the import sheet returns the focus to the menu button (%s)' % at)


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
        with sync_playwright() as p, tempfile.TemporaryDirectory() as tmp:
            browser = p.chromium.launch()
            ctx, pg = open_page(browser)
            old_server(pg)
            pin_and_colour(pg)
            checklist(pg)
            labels(pg)
            archive(pg)
            keep_send(pg)
            menu_a11y(pg)
            importing(pg, tmp)
            if PICS:
                PIC_DIR.mkdir(parents=True, exist_ok=True)
                load(pg, [dict(text='Groceries\n[ ] milk\n[x] eggs #home', k=1, c=3, pin=1), dict(text='Plain', k=1), dict(text='Coral note #work', k=1, c=1)])
                pg.locator('#noteCard').screenshot(path=str(PIC_DIR / 'light.png'))
            ctx.close()
            for scheme in ('light', 'dark'):
                ctx, pg = open_page(browser, scheme=scheme)
                contrast(pg, scheme)
                if PICS and scheme == 'dark':
                    load(pg, [dict(text='Groceries\n[ ] milk\n[x] eggs #home', k=1, c=3, pin=1), dict(text='Plain', k=1), dict(text='Coral note #work', k=1, c=1)])
                    pg.locator('#noteCard').screenshot(path=str(PIC_DIR / 'dark.png'))
                ctx.close()
            narrow(browser)
            browser.close()
    finally:
        srv.shutdown()
    print('notes keep web test: %d checks passed' % passed[0] if not fails else 'notes keep web test: %d FAILED, %d passed' % (len(fails), passed[0]))
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
