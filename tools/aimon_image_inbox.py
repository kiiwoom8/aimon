"""Save images from a chatgpt.com tab to disk (docs/ANIMATION.md 8, "Batch requests"). Localhost only.

  python tools/aimon_image_inbox.py <out dir> [port, default 47900]

chatgpt.com's content security policy blocks a page script's fetch to localhost, so the page opens this server's
bridge page in a small popup (a real click is needed: window.open) and posts {id, name, blob} to it; the popup, on
this server's own origin, POSTs the bytes to /save?name=<file.png>, which writes <out dir>/<file.png>, and answers
{id, ok, text}. Only https://chatgpt.com may post; names are plain file names. Stops after 3 hours without a request.

The page side (paste with the browser tool's javascript, then click the yellow button once):
  window.__imgPending = window.__imgPending || {};
  if (!window.__imgListen) { window.__imgListen = true; addEventListener('message', e => {
    if (e.origin === 'http://127.0.0.1:47900' && e.data && e.data.id) { const p = window.__imgPending[e.data.id];
      if (p) { p(e.data); delete window.__imgPending[e.data.id]; } } }); }
  window.__visImgs = () => [...document.querySelectorAll('img[alt^="Generated image"]')]
    .filter(i => i.offsetParent !== null && i.naturalWidth > 500);
  window.__saveImg = async (name) => { const imgs = window.__visImgs(); const blob = await fetch(imgs[imgs.length - 1].src)
    .then(r => r.blob()); const id = Math.random().toString(36).slice(2); return await new Promise(res => {
    window.__imgPending[id] = res; window.__imgWin.postMessage({id, name, blob}, 'http://127.0.0.1:47900');
    setTimeout(() => res({ok: false, text: 'timeout'}), 20000); }); };
  (a fixed yellow button whose onclick runs: window.__imgWin = window.open('http://127.0.0.1:47900/', 'imginbox', 'width=300,height=200'))
Then `JSON.stringify(await window.__saveImg('<name>.png'))` saves the newest generated image of the open chat. Start a
new chat with the sidebar's New chat button (a page reload loses the helper). Close the popup when done.
"""
import re
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

PAGE = b"""<!doctype html><title>image inbox</title><body>image inbox bridge<script>
addEventListener('message', async e => {
  if (e.origin !== 'https://chatgpt.com') return;
  const d = e.data || {};
  try {
    const r = await fetch('/save?name=' + encodeURIComponent(d.name), {method: 'POST', body: d.blob});
    e.source.postMessage({id: d.id, ok: r.ok, text: await r.text()}, e.origin);
  } catch (err) { e.source.postMessage({id: d.id, ok: false, text: String(err)}, e.origin); }
});
setInterval(() => { try { if (!window.opener || window.opener.closed) window.close(); } catch (_) {} }, 3000);
</script>"""


def main():
    out = Path(sys.argv[1])
    port = int(sys.argv[2]) if len(sys.argv) > 2 else 47900
    out.mkdir(parents=True, exist_ok=True)
    last = [time.time()]

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            last[0] = time.time()
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.end_headers()
            self.wfile.write(PAGE)

        def do_POST(self):
            last[0] = time.time()
            name = parse_qs(urlparse(self.path).query).get("name", [""])[0]
            if not re.fullmatch(r"[A-Za-z0-9_.-]{1,80}\.(png|webp|jpg)", name):
                self.send_response(400)
                self.end_headers()
                return
            data = self.rfile.read(int(self.headers.get("content-length", 0)))
            (out / name).write_bytes(data)
            self.send_response(200)
            self.end_headers()
            self.wfile.write(f"saved {name} {len(data)}".encode())
            print("saved", name, len(data), flush=True)

        def log_message(self, *a):
            pass

    srv = ThreadingHTTPServer(("127.0.0.1", port), Handler)

    def idle():
        while time.time() - last[0] < 3 * 3600:
            time.sleep(30)
        srv.shutdown()

    threading.Thread(target=idle, daemon=True).start()
    print(f"image inbox on 127.0.0.1:{port} -> {out}", flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    main()
