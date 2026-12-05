"""Local dev server for Aimon Studio: serves studio.html and emulates the GitHub REST endpoints it uses,
backed by this repo's committed HEAD, plus a fake z bridge so orders can be tested.

    python -X utf8 studio/dev.py [--port 8765]
"""
import argparse
import json
import re
import subprocess
import sys
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
OWNER, NAME, REF = "kiiwoom8", "aimon", "master"


def git(*args, text=True):
    r = subprocess.run(["git", "-C", str(REPO), *args], capture_output=True)
    if r.returncode:
        raise RuntimeError(r.stderr.decode("utf8", "replace"))
    return r.stdout.decode("utf8", "replace") if text else r.stdout


# an absolute api, as z gives it: location.origin is "null" in an about:srcdoc frame
CFG = 'window.AIMON_STUDIO={api:"http://%s",token:"dev",owner:"' + OWNER + '",repo:"' + NAME + '",ref:"' + REF + '"};'

PARENT = """<!DOCTYPE html><html lang="ko"><head><meta charset="utf-8"><title>z (dev stub)</title>
<style>html,body{margin:0;height:100%;background:#222}iframe{border:0;width:100%;height:100%;display:block}
#written{position:fixed;left:-99999px;top:0;width:600px;height:200px}</style></head><body>
<iframe id="app" title="studio"></iframe><pre id="written"></pre>
<script>
// like z: the page runs as an about:srcdoc frame (relative links resolve against this page's URL, not the page's own)
fetch("/app").then(r => r.text()).then(t => { document.getElementById("app").srcdoc = t; });
window.__combo = true;
window.__comboOpen = function(u){ window.open(u, "_blank", "noopener"); };
const store = {};
const db = { doc(path){ return {
  get: async () => ({ exists: path in store, data: () => store[path] ? JSON.parse(JSON.stringify(store[path])) : undefined }),
  set: async (obj) => { store[path] = JSON.parse(JSON.stringify(obj)); document.getElementById("written").textContent = JSON.stringify({path: path, doc: store[path]}, null, 1); },
  onSnapshot: (cb) => { cb({exists: path in store, data: () => store[path]}); return () => {}; } }; } };
const ai = {
  wait: async () => ({stamp: "1", now: Date.now(), at: {"DEV-PC": Date.now()}, pcs: {"DEV-PC": {dirs: [{p: "C:\\\\Users\\\\kiiwo\\\\me", n: "me"}, {p: "C:\\\\Users\\\\kiiwo\\\\v", n: "v"}]}}}),
  filePut: async (file, name) => ({id: "file-" + Math.random().toString(36).slice(2, 8), name: name || file.name, type: file.type, size: file.size}) };
window.claude = { use: async (n) => n === "db" ? db : n === "ai" ? ai : null };
</script></body></html>"""


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def send(self, code, body, ctype="application/json", extra=None):
        if isinstance(body, (dict, list)):
            body = json.dumps(body).encode()
        elif isinstance(body, str):
            body = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype + ("; charset=utf-8" if ctype.startswith("text") or "json" in ctype else ""))
        self.send_header("Content-Length", str(len(body)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        try:
            self.wfile.write(body)
        except (ConnectionError, OSError):
            pass

    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        q = urllib.parse.parse_qs(u.query)
        p = u.path
        try:
            if p == "/":
                return self.send(200, PARENT, "text/html")
            if p in ("/app", "/studio.html"):
                html = (HERE / "studio.html").read_text(encoding="utf8")
                html = html.replace("<head>", "<head><script>" + CFG % self.headers.get("Host", "127.0.0.1") + "</script>", 1)
                return self.send(200, html, "text/html", {"Cache-Control": "no-store"})
            m = re.match(r"^/repos/%s/%s(/.*)$" % (OWNER, NAME), p)
            if not m:
                return self.send(404, {"message": "Not Found"})
            return self.api(m.group(1), q)
        except Exception as e:  # noqa: BLE001
            import traceback
            traceback.print_exc()
            return self.send(500, {"message": repr(e)})

    def commit_json(self, line):
        sha, tree, date, subj = line.split("\x1f")
        return {"sha": sha, "html_url": "https://github.com/%s/%s/commit/%s" % (OWNER, NAME, sha),
                "commit": {"message": subj, "tree": {"sha": tree}, "committer": {"date": date}, "author": {"date": date}}}

    def api(self, p, q):
        fmt = "--format=%H\x1f%T\x1f%cI\x1f%s"
        if p == "/commits/" + REF:
            return self.send(200, self.commit_json(git("log", "-1", fmt, "HEAD").strip()))
        if p == "/commits":
            path = q.get("path", [""])[0]
            n = q.get("per_page", ["10"])[0]
            out = git("log", "-n", n, fmt, "HEAD", "--", path) if path else git("log", "-n", n, fmt, "HEAD")
            return self.send(200, [self.commit_json(x) for x in out.splitlines() if x])
        m = re.match(r"^/git/trees/([0-9a-f]{40})$", p)
        if m:
            args = ["ls-tree", "-l", "-z"] + (["-r", "-t"] if q.get("recursive") else []) + [m.group(1)]
            tree = []
            for rec in git(*args).split("\0"):
                if not rec:
                    continue
                meta, path = rec.split("\t", 1)
                mode, typ, sha, size = meta.split()
                tree.append({"path": path, "mode": mode, "type": typ, "sha": sha, **({"size": int(size)} if size != "-" else {})})
            return self.send(200, {"sha": m.group(1), "tree": tree, "truncated": False})
        m = re.match(r"^/git/blobs/([0-9a-f]{40})$", p)
        if m:
            return self.send(200, git("cat-file", "blob", m.group(1), text=False), "application/octet-stream",
                             {"Cache-Control": "max-age=31536000"})
        m = re.match(r"^/contents/(.+)$", p)
        if m:   # GET /contents/<path>?ref=<commit>: the file's blob sha at that commit (404 when the commit has no such file)
            path, ref = urllib.parse.unquote(m.group(1)), q.get("ref", ["HEAD"])[0]
            ref = "HEAD" if ref == REF else ref
            if ref.startswith("-") or not re.fullmatch(r"[\w./^~-]+", ref):
                return self.send(404, {"message": "Not Found"})
            try:
                sha = git("rev-parse", "%s:%s" % (ref, path)).strip()
                if git("cat-file", "-t", sha).strip() != "blob":
                    return self.send(404, {"message": "Not Found"})
                size = int(git("cat-file", "-s", sha).strip())
            except RuntimeError:
                return self.send(404, {"message": "Not Found"})
            return self.send(200, {"type": "file", "path": path, "sha": sha, "size": size})
        if p == "/actions/runs":
            def run(name, st, concl, i):
                return {"id": i, "name": name, "status": st, "conclusion": concl, "html_url": "https://github.com/%s/%s/actions/runs/%d" % (OWNER, NAME, i)}
            return self.send(200, {"workflow_runs": [run("Release", "completed", "success", 3), run("Aimon Android", "in_progress", None, 2), run("Release", "completed", "failure", 1)]})
        return self.send(404, {"message": "Not Found"})


class Server(ThreadingHTTPServer):
    def handle_error(self, request, client_address):  # a browser that closes a connection is not an error
        if not isinstance(sys.exc_info()[1], (ConnectionError, OSError)):
            super().handle_error(request, client_address)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8765)
    a = ap.parse_args()
    srv = Server(("127.0.0.1", a.port), H)
    print("Aimon Studio dev server: http://127.0.0.1:%d/  (repo %s, HEAD %s)" % (a.port, REPO, git("rev-parse", "--short", "HEAD").strip()), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    sys.exit(main())
