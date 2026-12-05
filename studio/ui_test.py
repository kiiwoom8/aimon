"""UI test for Aimon Studio: python -X utf8 studio/ui_test.py  (needs playwright + Pillow)."""
import io
import json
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

                # analyzer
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
                check(fr.locator(".charts .ch").count() >= 5, name + ": metric charts (%d)" % fr.locator(".charts .ch").count())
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

                # wizard
                goto("#/new", "#send-new")
                fr.fill("#f-ko", "테스트몬")
                fr.fill("#f-eyes", "동그란 금색 눈")
                fr.locator("#preview").wait_for()
                check("테스트몬" in fr.inner_text("#preview"), name + ": preview shows the name")
                noscroll("wizard")
                page.screenshot(path=str(OUT / ("new-%s.png" % name)), full_page=True)
                fr.click("#send-new")
                page.wait_for_function("document.getElementById('written').textContent.length > 10", timeout=15000)
                doc = json.loads(page.inner_text("#written")) if page.inner_text("#written").strip() else None
                if doc is None:
                    doc = json.loads(page.evaluate("document.getElementById('written').textContent"))
                q = doc["doc"]["q"]
                e = list(q.values())[-1]
                check(doc["path"] == "ai/orders" and e["text"].startswith("아이몬 스튜디오 · 새 아이몬: 테스트몬") and e["new"] == 1 and e["dir"].endswith("\\v") and len(e["text"]) <= 4000,
                      "%s: order written (%s, %d chars)" % (name, e["host"], len(e["text"])))
                # full-page captures of the app itself (outside the stub's iframe, so the page can grow)
                fp = ctx.new_page()
                fp.goto(base + "app#/clip/dambi/dambi/walk")
                fp.wait_for_selector("canvas[data-frames]", timeout=60000)
                fp.locator(".panel .btn.pri.sm").first.click()
                fp.wait_for_selector(".cmp canvas", timeout=60000)
                time.sleep(0.8)
                fp.screenshot(path=str(OUT / ("full-analyzer-%s.png" % name)), full_page=True)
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
