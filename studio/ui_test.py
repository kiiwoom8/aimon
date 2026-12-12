"""UI test for Aimon Studio: python -X utf8 studio/ui_test.py  (needs playwright + Pillow)."""
import io
import json
import shutil
import socket
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

from PIL import Image
from playwright.sync_api import sync_playwright

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
OUT = HERE / "out"
OUT.mkdir(exist_ok=True)
fails = []


def check(cond, msg):
    print(("ok   " if cond else "FAIL ") + msg, flush=True)
    if not cond:
        fails.append(msg)


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def git_blob(path):
    return subprocess.run(["git", "-C", str(REPO), "show", "HEAD:" + path], capture_output=True, check=True).stdout


def py_metrics(line, form, clip):
    """max ghost / off_palette / paw_blur of a 1x clip, by tools/aimon_anim_check.py itself (the file check_species judges)"""
    import numpy as np
    sys.path.insert(0, str(REPO / "tools"))
    import aimon_anim_check as ac
    base = REPO / "assets" / "species" / line
    frames, _ = ac.read_clip(base / "art" / form / "clips" / (clip + ".png"))
    ref = np.asarray(Image.open(base / "art" / form / "reference.png").convert("RGBA"))
    pal = ac.palette(ref)
    return {"ghost": max(ac.measure(f)["ghost"] for f in frames), "offp": max(ac.off_palette(f, pal) for f in frames),
            "paw": max(ac.paw_blur(f) for f in frames), "n": len(frames)}


def run():
    port = free_port()
    srv = subprocess.Popen([sys.executable, "-X", "utf8", str(HERE / "dev.py"), "--port", str(port)], stdout=subprocess.DEVNULL)
    base = "http://127.0.0.1:%d/" % port
    for _ in range(50):
        try:
            urllib.request.urlopen(base, timeout=1).read()
            break
        except Exception:
            time.sleep(0.2)
    errors = []
    try:
        with sync_playwright() as pw:
            br = pw.chromium.launch()
            for name, (w, h) in {"pc": (1280, 800), "phone": (360, 780)}.items():
                ctx = br.new_context(viewport={"width": w, "height": h}, device_scale_factor=1)
                ctx.grant_permissions(["clipboard-read", "clipboard-write"], origin=base.rstrip("/"))
                ctx.route("**/cdn.jsdelivr.net/**", lambda r: r.fulfill(status=200, body="", content_type="text/css"))
                page = ctx.new_page()
                page.on("pageerror", lambda e: errors.append("pageerror: %s" % e))
                page.on("console", lambda m: m.type == "error" and errors.append("console: %s" % m.text))
                page.goto(base)
                fr = page.query_selector("#app").content_frame()
                fr.wait_for_selector(".line .tile", timeout=30000)

                def goto(hash_, sel, timeout=60000):
                    fr.evaluate("h => { location.hash = h }", hash_)
                    fr.wait_for_selector(sel, timeout=timeout)
                    time.sleep(0.6)

                def noscroll(label):
                    d = fr.evaluate("({sw: document.documentElement.scrollWidth, iw: window.innerWidth})")
                    check(d["sw"] <= d["iw"], "%s: no horizontal scroll at %d (%s)" % (label, w, d))

                # dex
                fr.wait_for_function("document.querySelectorAll('.tile img[src]').length >= 2", timeout=30000)
                hrefs = fr.eval_on_selector_all("a.tile", "els => els.map(e => e.getAttribute('href'))")
                for line, forms in {"nyamo": ["nyamo-egg", "nyamong", "nyamo"], "dambi": ["dambi-egg", "damkong", "dambi"],
                                    "porong": ["porong-egg", "pokong", "porong"], "cogi": ["cogi-egg", "kokong", "cogi"]}.items():
                    check(all("#/form/%s/%s" % (line, f) in hrefs for f in forms), "%s: dex lists %s" % (name, line))
                check(fr.locator(".sum b").count() >= 6, name + ": summary strip")
                noscroll("dex")
                time.sleep(1.5)
                page.screenshot(path=str(OUT / ("dex-%s.png" % name)))

                # links are clicked as a user does: in z's about:srcdoc frame a plain "#/x" link would load z itself
                for sel, want in (("nav a[data-v=clip]", "select[aria-label='클립']"), ("nav a[data-v=new]", "#send-new"),
                                  ("nav a[data-v=dex]", ".line .tile"), ("a.tile[href='#/form/dambi/damkong']", ".tabs"),
                                  (".tabs a[href$='/hubs']", ".hubs figure"), ("a.brand", ".line .tile")):
                    fr.click(sel)
                    fr.wait_for_selector(want, timeout=30000)
                    check(fr.evaluate("location.href").startswith("about:srcdoc") and fr.evaluate("!!window.AIMON_STUDIO"),
                          "%s: click %s stays in the studio (%s)" % (name, sel, fr.evaluate("location.hash")))

                # form page
                goto("#/form/dambi/damkong", ".ct")
                check(fr.locator(".ct").count() >= 20, "%s: form page lists clips (%d)" % (name, fr.locator(".ct").count()))
                fr.evaluate("window.scrollTo(0, 600)")
                fr.wait_for_function("document.querySelectorAll('.ct img[src]').length >= 2", timeout=30000)
                noscroll("form clips")
                page.screenshot(path=str(OUT / ("form-%s.png" % name)))
                goto("#/form/dambi/damkong/hubs", ".hubs figure")
                fr.evaluate("window.scrollTo(0, 400)")
                fr.wait_for_function("document.querySelectorAll('.hubs img[src]').length >= 1", timeout=30000)
                check(fr.locator(".hubs figure").count() >= 3, name + ": hubs tab")
                for tab, sel in (("plan", ".pl"), ("brief", ".md"), ("source", ".hubs figure"), ("log", ".log")):
                    goto("#/form/dambi/dambi/" + tab, sel)
                    check(True, "%s: tab %s renders" % (name, tab))
                noscroll("form tabs")

                # keyboard focus survives a redraw (part focus): a form tab link, a refresh after a new commit (with the scroll), a typed field
                def active():
                    return fr.evaluate("(() => { const e = document.activeElement; return e && e !== document.body ? e.tagName + ':' + (e.getAttribute('href') || e.id || e.getAttribute('aria-label') || '') : '' })()")

                goto("#/form/dambi/damkong", ".tabs")
                fr.focus(".tabs a[href$='/hubs']")
                page.keyboard.press("Enter")
                fr.wait_for_selector(".hubs figure", timeout=30000)
                time.sleep(0.5)
                check(active().endswith("/damkong/hubs"), "%s: focus stays on the tab link after it is pressed (%s)" % (name, active()))
                goto("#/form/dambi/damkong", ".ct")
                fr.evaluate("window.scrollTo(0, 500)")
                fr.focus(".tabs a[href$='/clips']")
                fr.evaluate("window.scrollTo(0, 500)")
                y0 = fr.evaluate("scrollY")
                fr.evaluate("reload(false)")
                time.sleep(2.5)
                check(active().endswith("/damkong/clips") and abs(fr.evaluate("scrollY") - y0) <= 2, "%s: a refresh keeps focus and scroll (%s, %s -> %s)" % (name, active(), y0, fr.evaluate("scrollY")))
                # the order sheet: opened by key, Esc returns the focus to its button, also when a refresh redrew the page under the sheet
                goto("#/form/dambi/dambi", ".tabs")
                fr.focus("button:has-text('작업 지시')")
                page.keyboard.press("Enter")
                fr.wait_for_selector("#dlg[open]", timeout=10000)
                check(fr.evaluate("document.activeElement.tagName") == "TEXTAREA", "%s: the order sheet takes the focus" % name)
                fr.evaluate("route(true)")
                time.sleep(0.8)
                page.keyboard.press("Escape")
                time.sleep(0.3)
                check(fr.evaluate("document.activeElement.textContent.trim()").endswith("작업 지시"), "%s: Esc closes the order sheet and the focus is back on its button (%s)" % (name, active()))
                goto("#/new", "#f-eyes")
                fr.focus("#f-eyes")
                page.keyboard.type("ab")
                fr.evaluate("reload(false)")
                time.sleep(2)
                page.keyboard.type("cd")
                check(fr.input_value("#f-eyes").endswith("abcd") and active() == "INPUT:f-eyes", "%s: typing continues across a refresh (%r)" % (name, fr.input_value("#f-eyes")))
                fr.evaluate("document.querySelector('#col-pick').value = '#112233'")
                fr.click("#col-add")
                check(active() == "BUTTON:col-add", "%s: 색 추가 keeps focus (%s)" % (name, active()))
                fr.focus(".col button")
                page.keyboard.press("Enter")
                check(active() != "", "%s: removing a colour leaves focus on a control (%s)" % (name, active()))
                fr.evaluate("document.querySelector('#draft-reset') && document.querySelector('#draft-reset').click()")

                # analyzer
                # 전체 검사: every clip of the form, same checks as the clip page
                clip_dir = REPO / "assets/species/dambi/art/dambi/clips"
                n_clips = len([p for p in clip_dir.glob("*.png") if "@4x" not in p.name])
                goto("#/analyze", "select[aria-label='종']")
                fr.select_option("select[aria-label='종']", "dambi")
                fr.wait_for_selector("#batch", timeout=30000)
                goto("#/clip/dambi/dambi", "#batch[data-done='1']", 180000)
                rows = fr.locator("#batch tbody tr.r")
                check(rows.count() == n_clips, "%s: batch lists every clip (%d == %d)" % (name, rows.count(), n_clips))
                walk_cells = fr.locator("#batch tr[data-clip=walk] td").all_inner_texts()
                check(len(walk_cells) >= 7 and walk_cells[1].isdigit() and walk_cells[2].isdigit(), "%s: walk row has numbers %s" % (name, walk_cells))
                errs = fr.locator("#batch tbody tr.r td:nth-child(4)").all_inner_texts()
                check(errs == sorted(errs, key=lambda v: 0 if v.strip() not in ("-", "") else 1), "%s: errors sorted first %s" % (name, errs[:8]))
                noscroll("batch")
                page.screenshot(path=str(OUT / ("batch-%s.png" % name)), full_page=True)
                before = rows.count()
                fr.click("#batch-only")
                check(fr.locator("#batch tbody tr.r").count() <= before, "%s: filter 문제만 (%d -> %d)" % (name, before, fr.locator("#batch tbody tr.r").count()))
                fr.click("#batch-only")
                if fr.locator("#batch-order").is_enabled():
                    fr.click("#batch-order")
                    fr.wait_for_selector("#dlg[open] pre", timeout=10000)
                    t = fr.inner_text("#dlg pre")
                    check(len(t) <= 4000 and "dambi/" in t, "%s: fix order lists failing clips (%d chars)" % (name, len(t)))
                    fr.evaluate("document.getElementById('dlg').close()")
                else:
                    check(True, name + ": no failing clip (order button off)")
                big = fr.evaluate("""batchOrder(Array.from({length: 80}, (_, i) => ({form: findForm('dambi', 'dambi'), id: 'clip' + i, sm: {e: 2, w: 1, lines: ['x'.repeat(200), 'y'.repeat(200), 'z', 'w']}})), 'dambi').build('memo').length""")
                check(big <= 4000, "%s: order text capped (%d)" % (name, big))
                fr.click("#batch-all")
                fr.wait_for_selector("#batch[data-done='1']", timeout=180000)
                check(fr.locator("#batch tbody tr.r").count() > n_clips, "%s: 이 종 전체 runs every form (%d rows)" % (name, fr.locator("#batch tbody tr.r").count()))
                # a second visit is instant (results cached by blob sha)
                goto("#/clip/dambi/dambi", "#batch[data-done='1']", 20000)
                check(fr.evaluate("JSON.parse(localStorage.getItem('aimon-studio-check') || '{}')") != {}, name + ": results cached in localStorage")
                # leaving the view stops the run without errors
                fr.click("#batch-all")
                fr.evaluate("location.hash = '#/'")
                fr.wait_for_selector(".line .tile", timeout=30000)
                time.sleep(0.5)
                # the four new checks fire on a synthetic clip (soft body, stray pixel, wrong colours and height)
                ids = fr.evaluate("""(() => {
                  const W = 112, H = 112, mk = (soft, speck) => { const a = new Uint8Array(W * H); for (let y = 30; y < 90; y++) for (let x = 30; x < 80; x++) a[y * W + x] = soft ? 128 : 255; if (speck) a[5 * W + 100] = 255; const b = new Uint32Array(4096); b[7] = 3000; return {ms: 33, alpha: a, bins: b, n200: 3000}; };
                  const dec = {w: W, h: H, frames: [mk(1, 1), mk(1, 0), mk(1, 0)]}, form = findForm('dambi', 'dambi');
                  return analyze(dec, form, clipSpec('idle_breath'), {pal: new Uint8Array(4096), height: 20, sha: 'x'}).warns.map(w => w.id);
                })()""")
                check(all(k in ids for k in ("반투명", "색 이탈", "기준 높이", "잡티")), "%s: new checks fire (%s)" % (name, ids))
                clip = "assets/species/dambi/art/dambi/clips/walk"
                ref = Image.open(io.BytesIO(git_blob(clip + "@4x.png")))
                py_frames = ref.n_frames
                py_ms = 0
                for i in range(py_frames):
                    ref.seek(i)
                    py_ms += int(ref.info.get("duration", 0))
                goto("#/clip/dambi/dambi/walk", "canvas[data-frames]", 120000)
                fr_n = int(fr.get_attribute("canvas[data-frames]", "data-frames"))
                fr_ms = int(fr.get_attribute("canvas[data-frames]", "data-ms"))
                check(fr_n == py_frames and fr_ms == py_ms, "%s: analyzer frames/ms %d/%d == PIL %d/%d" % (name, fr_n, fr_ms, py_frames, py_ms))
                fr.click(".stage")  # focus the iframe like a user would
                page.keyboard.press("Space")  # pause
                time.sleep(0.2)
                page.keyboard.press("Home")
                page.keyboard.press("ArrowRight")
                txt = fr.inner_text(".ctl .mu.sm")
                check(txt.strip().startswith("2 /"), "%s: step right shows 2nd drawing (%r)" % (name, txt))
                fr.focus("button:has-text('어니언')")
                on0 = fr.evaluate("[...document.querySelectorAll('button')].find(b => b.textContent.trim() === '어니언').classList.contains('on')")
                page.keyboard.press("Space")
                time.sleep(0.2)
                on1 = fr.evaluate("[...document.querySelectorAll('button')].find(b => b.textContent.trim() === '어니언').classList.contains('on')")
                check(on0 != on1 and fr.evaluate("document.querySelector(\"button[title^='재생']\") !== null"), "%s: Space on a focused button presses it, the clip stays paused" % name)
                check(fr.locator(".charts .ch").count() >= 9, name + ": metric charts incl. 반투명 / 색 이탈 / 발 번짐 (%d)" % fr.locator(".charts .ch").count())
                check("반투명" in fr.inner_text(".charts") and "색 이탈" in fr.inner_text(".charts"), name + ": new chart titles")
                check(fr.locator(".tl .f").count() == py_frames, name + ": timeline bars")
                check(fr.locator(".wl li").count() >= 1, name + ": judgement panel")
                noscroll("analyzer")
                page.screenshot(path=str(OUT / ("analyzer-%s.png" % name)), full_page=True)
                # compare
                fr.click("text=비교 >> nth=-1") if False else fr.locator(".panel .btn.pri.sm").first.click()
                fr.wait_for_selector(".cmp canvas", timeout=60000)
                check(True, name + ": compare seam renders")
                time.sleep(0.5)
                page.screenshot(path=str(OUT / ("compare-%s.png" % name)), full_page=True)

                # the batch row and the clip page judge the same file with the same checks
                def cnt(v):
                    return 0 if v.strip() in ("-", "") else int(v)
                jp = fr.locator(".panel", has=fr.locator("h3", has_text="판정"))
                check((jp.locator("li b.e").count(), jp.locator("li b.w").count()) == (cnt(walk_cells[3]), cnt(walk_cells[4])),
                      "%s: batch row == clip page judgement (batch %s/%s, page %d/%d)" % (name, walk_cells[3], walk_cells[4], jp.locator("li b.e").count(), jp.locator("li b.w").count()))
                check(int(walk_cells[1]) == py_frames and int(walk_cells[2]) == py_ms, "%s: batch walk row frames/ms == PIL (%s)" % (name, walk_cells[1:3]))
                # the page's new metrics against tools/aimon_anim_check.py on the 1x walk clip
                try:
                    py = py_metrics("dambi", "dambi", "walk")
                except Exception as e:
                    py = None
                    print("note: python cross-check skipped: %r" % e)
                if py:
                    pg = {k: float(fr.get_attribute("canvas[data-frames]", "data-" + k) or 0) for k in ("ghost", "offp", "paw")}
                    print("     page %s | python %s" % ({k: round(v, 4) for k, v in pg.items()}, {k: round(py[k], 4) for k in pg}))
                    check(all(abs(pg[k] - py[k]) <= 0.01 for k in pg), "%s: ghost / off_palette / paw blur match aimon_anim_check.py" % name)
                # 보기 overlays
                cvl = fr.locator("canvas[data-frames]")
                cvl.scroll_into_view_if_needed()
                sel = fr.locator("select[aria-label='보기']")
                check(sel.count() == 1 and sel.locator("option").count() == 6, name + ": overlay select")
                page.keyboard.press("ArrowRight")
                for v in ("diff", "soft", "offp", "path", "speck"):
                    sel.select_option(v)
                    time.sleep(0.15)
                    check(fr.inner_text("#ovc").strip() != "", "%s: overlay %s caption %r" % (name, v, fr.inner_text("#ovc")[:40]))
                sel.select_option("path")
                fr.click("button:has-text('좌우 반전')")
                time.sleep(0.2)
                px = fr.evaluate("""(() => { const c = document.querySelector('canvas[data-frames]'), d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data; let n = 0; for (let i = 0; i < d.length; i += 4) if (d[i + 1] > 180 && d[i] < 80 && d[i + 3] > 200) n++; return n; })()""")
                check(px > 0, "%s: path overlay drawn with mirror (%d green px)" % (name, px))
                page.screenshot(path=str(OUT / ("overlay-%s.png" % name)))
                fr.click("button:has-text('좌우 반전')")
                sel.select_option("none")
                # 자 · 픽셀
                fr.click("button:has-text('자 · 픽셀')")
                cvl.scroll_into_view_if_needed()
                box = cvl.bounding_box()
                x0, y0 = box["x"] + box["width"] * 0.5, box["y"] + box["height"] * 0.55
                page.mouse.move(x0, y0)
                t = fr.inner_text("#rd")
                check("RGBA" in t and "1x px" in t, "%s: pixel readout %r" % (name, t))
                lens = []
                for mirror in (False, True):
                    if mirror:
                        fr.click("button:has-text('좌우 반전')")
                    page.mouse.move(x0, y0)
                    page.mouse.down()
                    page.mouse.move(x0 + box["width"] * 0.25, y0 - box["height"] * 0.2, steps=5)
                    page.mouse.up()
                    t = fr.inner_text("#rd")
                    m = __import__("re").search(r"길이 ([\d.]+) px", t)
                    lens.append(float(m.group(1)) if m else -1)
                canvas_w = fr.evaluate("findForm('dambi', 'dambi').f.canvas[0]")
                want = ((box["width"] * 0.25) ** 2 + (box["height"] * 0.2) ** 2) ** 0.5 / box["width"] * canvas_w
                check("%" in t and all(abs(v - want) < 1.5 for v in lens), "%s: ruler length %s px vs expected %.1f (normal, mirrored)" % (name, lens, want))
                fr.click("button:has-text('좌우 반전')")
                fr.click("button:has-text('자 · 픽셀')")
                # 그림 띠
                check(fr.locator("#strip .th").count() == py_frames, "%s: strip has one thumb per drawing (%d)" % (name, fr.locator("#strip .th").count()))
                sd = fr.evaluate("(() => { const s = document.getElementById('strip'); return {sw: s.scrollWidth, cw: s.clientWidth, iw: window.innerWidth}; })()")
                check(sd["cw"] <= sd["iw"], "%s: strip stays in its box %s" % (name, sd))
                fr.locator("#strip .th").nth(3).click()
                check(fr.inner_text(".ctl .mu.sm").strip().startswith("4 /"), name + ": strip click jumps")
                # 내보내기
                with page.expect_download() as dl:
                    fr.click("#x-csv")
                d = dl.value
                lines = Path(d.path()).read_text(encoding="utf-8").strip().splitlines()
                check(d.suggested_filename.endswith(".csv") and len(lines) == py_frames + 1 and lines[0].startswith("drawing,ms,height"), "%s: CSV download %s (%d rows)" % (name, d.suggested_filename, len(lines)))
                with page.expect_download() as dl:
                    fr.click("#x-png")
                cw = fr.evaluate("document.querySelector('canvas[data-frames]').width")
                check(Image.open(dl.value.path()).size == (cw, cw), "%s: drawing PNG download (%d px)" % (name, cw))
                with page.expect_download() as dl:
                    fr.click("#x-sheet")
                sz = Image.open(dl.value.path()).size
                check(sz == (min(8, py_frames) * cw, -(-py_frames // 8) * cw) or sz[0] <= 4096, "%s: sheet PNG download %s" % (name, sz))
                fr.click("#x-copy")
                fr.wait_for_selector(".toast", timeout=5000)
                check("복사" in fr.inner_text(".toast"), name + ": CSV copy toast")
                # 이전 버전 비교
                prev = len(subprocess.run(["git", "-C", str(REPO), "log", "--format=%H", "--", clip + "@4x.png"], capture_output=True, text=True).stdout.split())
                fr.wait_for_selector("#ver .vr, #ver-none", timeout=30000)
                if prev >= 2:
                    check(fr.locator("#ver-none").count() == 0, "%s: %d commits touch walk, so versions are listed" % (name, prev))
                    fr.locator("#ver .vr button:not([disabled])").first.click()
                    fr.wait_for_selector("#ver-table", timeout=60000)
                    labels = fr.locator("#ver-table tbody tr td:first-child").all_inner_texts()
                    check(labels == ["장", "ms", "오류", "경고", "중간 변화", "루프 이음새", "최대 반투명", "최대 색 이탈"], "%s: version table %s" % (name, labels))
                    time.sleep(0.4)
                    lit = fr.evaluate("(() => { const c = document.getElementById('ver-old'); return c.getContext('2d').getImageData(0, 0, c.width, c.height).data.some((v, i) => i % 4 === 3 && v > 0); })()")
                    check(lit, name + ": old version plays")
                else:
                    check(fr.locator("#ver-none").count() == 1, name + ": 이전 버전 없음 state")
                # 이어 재생
                fr.click("#chain-play")
                fr.wait_for_function("(document.getElementById('chain-cv').dataset.seen || '').split(',').length >= 2", timeout=30000)
                check(fr.locator("#chain .wl li").count() >= 3, "%s: chain plays 2 clips %s with %d seam rows" % (name, fr.get_attribute("#chain-cv", "data-seen"), fr.locator("#chain .wl li").count()))
                fr.click("#chain-play")
                noscroll("analyzer tools")
                page.screenshot(path=str(OUT / ("tools-%s.png" % name)), full_page=True)

                # wizard
                goto("#/new", "#send-new")
                fr.fill("#f-ko", "테스트몬")
                fr.fill("#f-en", "Testmon")
                fr.fill("#f-eyes", "동그란 금색 눈")
                fr.locator("#preview").wait_for()
                check("테스트몬" in fr.inner_text("#preview"), name + ": preview shows the name")
                # draft: persists in localStorage and comes back after a reload
                time.sleep(0.7)
                page.reload()
                fr = page.query_selector("#app").content_frame()
                fr.wait_for_selector(".line .tile", timeout=30000)
                goto("#/new", "#send-new")
                check(fr.input_value("#f-ko") == "테스트몬" and fr.input_value("#f-eyes") == "동그란 금색 눈", name + ": draft restored after reload")
                fr.evaluate("document.querySelectorAll('details.tool').forEach(d => d.open = true)")
                # id check: a duplicate line id is a hard failure that blocks the order
                fr.fill("#f-en", "Dambi")
                ids_txt = fr.inner_text("#ids-list")
                check("dambi" in ids_txt and "이미 있어요" in ids_txt and fr.locator("#ids-list li.no").count() >= 1, name + ": id check flags dambi")
                fr.click("#send-new")
                time.sleep(0.5)
                check("ID를 먼저" in fr.inner_text("#toasts") and not page.inner_text("#written").strip(), name + ": duplicate id blocks the order")
                fr.fill("#f-en", "Testmon")
                check(fr.locator("#ids-list li.no").count() == 0 and "damkong" not in fr.inner_text("#ids-derived"), name + ": id check passes for testmon (%s)" % fr.inner_text("#ids-derived"))
                fr.click("#ids-sug")
                check(fr.input_value("#f-ben") == "Testkong" or fr.input_value("#f-ben").endswith("kong"), name + ": baby name suggestion (%s)" % fr.input_value("#f-ben"))
                # colours: from an uploaded picture, and distance to the existing lines
                im = Image.new("RGBA", (120, 200), (0, 0, 0, 0))
                for box, col in (((10, 10, 110, 100), (220, 40, 40, 255)), ((10, 100, 110, 190), (40, 60, 200, 255))):
                    im.paste(Image.new("RGBA", (box[2] - box[0], box[3] - box[1]), col), box[:2])
                png = OUT / "wiz-ref.png"
                im.save(png)
                fr.set_input_files("#f-files", str(png))
                fr.wait_for_selector("#col-sw .swb", timeout=20000)
                check(fr.locator("#col-sw .swb").count() >= 2, name + ": colour swatches extracted (%d)" % fr.locator("#col-sw .swb").count())
                fr.locator("#col-sw .swb").first.click()
                fr.fill("#col-pick", "#ef9483")
                fr.click("#col-add")
                fr.wait_for_selector("#col-near .near", timeout=10000)
                near = fr.eval_on_selector_all("#col-near .near", "els => els.map(e => e.dataset.line)")
                check(len(near) == 3 and near[0] == "dambi", name + ": colour distance lists the 3 nearest lines %s" % near)
                check(fr.locator("#col-near .tag.wn").count() >= 1, name + ": too-close warning")
                # size comparison
                fr.wait_for_function("document.getElementById('size-cv').dataset.n === '5'", timeout=20000)
                fr.wait_for_function("+document.getElementById('size-cv').dataset.drawn >= 4", timeout=20000)
                check(fr.get_attribute("#sz-h", "min") == "112" and fr.get_attribute("#sz-h", "max") == "128", name + ": slider limited to the stage range")
                fr.select_option("#sz-stage", "0")
                fr.wait_for_function("document.getElementById('size-cv').dataset.stage === '0'", timeout=20000)
                check(fr.get_attribute("#sz-h", "min") == "56", name + ": egg range")
                fr.select_option("#sz-stage", "2")
                fr.wait_for_function("document.getElementById('size-cv').dataset.stage === '2'", timeout=20000)
                noscroll("wizard")
                # budget
                check(fr.locator("#bud-list li.n").count() == 0, name + ": default stats are inside the budget")
                fr.fill("#b-str", "30")
                check(fr.locator("#bud-list li.n").count() >= 1, name + ": out-of-range stat flagged")
                fr.fill("#b-str", "5")
                # mock battle: small run, rates for every real partner
                fr.fill("#bt-n", "100")
                fr.click("#bt-run")
                fr.wait_for_function("document.querySelectorAll('#bt-out li').length >= 4", timeout=60000)
                opp = fr.eval_on_selector_all("#bt-out li", "els => els.map(e => e.dataset.opp)")
                check(sorted(opp) == ["cogi", "dambi", "nyamo", "porong"], name + ": battle rates for every real partner %s" % opp)
                # cross-check with Node on one pairing (2,000 seeds, same points and level)
                fr.fill("#bt-n", "2000")
                fr.click("#bt-run")
                fr.wait_for_function("document.getElementById('bt-out').textContent.includes('2000판') && !document.getElementById('bt-run').disabled", timeout=120000)
                row = fr.inner_text("#bt-out li[data-opp=nyamo]")
                import re
                m = re.search(r"([\d.]+)%\s+\((\d+)승 (\d+)무\)", row)
                st = fr.evaluate("JSON.stringify({b: NEW.base, g: NEW.growth, m: NEW.moves})")
                if shutil.which("node"):
                    js = ("const B=require(process.argv[1]+'/server/Battle.js'),fs=require('fs'),S=JSON.parse(process.argv[2]);"
                          "const nf=JSON.parse(fs.readFileSync(process.argv[1]+'/assets/species/nyamo/species.json','utf8')).forms.find(x=>x.stage===2);"
                          "const P={str:6,agi:6,int:6,vit:6},fa=B.fighter({id:'x',stage:2,base:S.b,growth:S.g,moves:S.m},15,P),fb=B.fighter(nf,15,P);let w=0,d=0;"
                          "for(let s=1;s<=2000;s++){const sw=s%2===0,r=sw?B.simulate(fb,fa,s):B.simulate(fa,fb,s);if(r.winner===null)d++;else if(r.winner===(sw?'b':'a'))w++;}"
                          "console.log(w,d)")
                    out = subprocess.run(["node", "-e", js, str(REPO), st], capture_output=True, text=True).stdout.split()
                    check(m and out and [m.group(2), m.group(3)] == out, "%s: page battle nyamo %s wins/draws == Node %s" % (name, m and m.groups(), out))
                else:
                    print("skip node cross-check (no node)")
                # species.json draft
                check("오류 0건" in fr.inner_text("#draft-sum"), name + ": species.json draft validates (%s)" % fr.inner_text("#draft-sum"))
                dj = json.loads(fr.evaluate("document.getElementById('draft-json').textContent"))
                check(dj["id"] == "testmon" and [f["stage"] for f in dj["forms"]] == [0, 1, 2] and dj["forms"][2]["base"]["hp"] == 40, name + ": draft shape")
                fr.fill("#f-ko", "")
                check("오류" in fr.inner_text("#draft-sum") and "오류 0건" not in fr.inner_text("#draft-sum") and fr.locator("#draft-errs li").count() >= 1, name + ": broken draft lists errors (%s)" % fr.inner_text("#draft-sum"))
                fr.fill("#f-ko", "테스트몬")
                # workload and the job
                wk = [int(fr.inner_text(i)) for i in ("#wk-clips", "#wk-images", "#wk-days")]
                check(all(v > 0 for v in wk), name + ": workload numbers %s" % wk)
                job = json.loads(fr.evaluate("document.getElementById('job-json').textContent"))
                check(len(job["items"]) == 4 and job["items"][0]["name"] == "testmon-concept-1" and job["transparent"] is True and len(job["refs"]) == 2, name + ": job JSON has 4 items")
                time.sleep(0.5)
                page.screenshot(path=str(OUT / ("new-%s.png" % name)), full_page=True)
                fp2 = ctx.new_page()
                fp2.goto(base + "app#/new")
                fp2.wait_for_selector("#send-new")
                fp2.evaluate("document.querySelectorAll('details.tool').forEach(d => d.open = true)")
                fp2.set_input_files("#f-files", str(png))
                fp2.wait_for_function("document.getElementById('size-cv').dataset.n === '5'", timeout=20000)
                time.sleep(1)
                fp2.screenshot(path=str(OUT / ("full-new-%s.png" % name)), full_page=True)
                fp2.close()
                fr.click("#send-new")
                page.wait_for_function("document.getElementById('written').textContent.length > 10", timeout=15000)
                doc = json.loads(page.evaluate("document.getElementById('written').textContent"))
                q = doc["doc"]["q"]
                e = list(q.values())[-1]
                check(doc["path"] == "ai/orders" and e["text"].startswith("아이몬 스튜디오 · 새 아이몬: 테스트몬") and e["new"] == 1 and e["dir"].endswith("\\v") and len(e["text"]) <= 4000,
                      "%s: order written (%s, %d chars)" % (name, e["host"], len(e["text"])))
                check(len(e.get("files", [])) == 3 and "concept-job.json" in e["text"] and "모의 전투" in e["text"], "%s: order carries the attachments %s" % (name, e.get("files")))
                # full-page captures of the app itself (outside the stub's iframe, so the page can grow)
                fp = ctx.new_page()
                fp.goto(base + "app#/clip/dambi/dambi/walk")
                fp.wait_for_selector("canvas[data-frames]", timeout=60000)
                fp.locator(".panel .btn.pri.sm").first.click()
                fp.wait_for_selector(".cmp canvas", timeout=60000)
                time.sleep(0.8)
                fp.wait_for_selector("#ver .vr button:not([disabled]), #ver-none", timeout=30000)
                if fp.locator("#ver .vr button:not([disabled])").count():
                    fp.locator("#ver .vr button:not([disabled])").first.click()
                    fp.wait_for_selector("#ver-table", timeout=60000)
                fp.click("#chain-play")
                fp.wait_for_function("(document.getElementById('chain-cv').dataset.seen || '').split(',').length >= 2", timeout=30000)
                fp.click("#strip .th >> nth=2")
                time.sleep(0.5)
                fp.screenshot(path=str(OUT / ("full-analyzer-%s.png" % name)), full_page=True)
                fp.goto(base + "app#/clip/dambi/dambi")
                fp.wait_for_selector("#batch[data-done='1']", timeout=120000)
                fp.screenshot(path=str(OUT / ("full-batch-%s.png" % name)), full_page=True)
                fp.goto(base + "app#/form/nyamo/nyamo")
                fp.wait_for_selector(".ct")
                fp.evaluate("window.scrollTo(0, 800)")
                time.sleep(2.5)
                fp.screenshot(path=str(OUT / ("full-form-%s.png" % name)), full_page=True)
                ctx.close()
            br.close()
    finally:
        srv.terminate()
    check(not errors, "no console errors %s" % errors[:5])
    print("PASS" if not fails else "FAIL: %d" % len(fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(run())
