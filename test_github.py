"""Plays GitHub for test.sh: serves a folder, and has bad days. test_github.py <folder> <file for the port>"""
import http.server, os, re, sys, time

ROOT = sys.argv[1]


class Page(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        path = ROOT + self.path
        with open(ROOT + "/asked", "a") as f: f.write(f"{self.path} {self.headers.get('Range', '')}\n")
        if self.path.startswith("/moved"):
            self.send_response(302); self.send_header("Location", self.path[6:]); self.end_headers(); return
        if not os.path.isfile(path): self.send_error(404); return
        data = open(path, "rb").read()
        start = int(m[1]) if (m := re.match(r"bytes=(\d+)-$", self.headers.get("Range", ""))) else 0
        self.send_response(206 if start else 200)
        if start: self.send_header("Content-Range", f"bytes {start}-{len(data) - 1}/{len(data)}")
        self.send_header("Content-Length", str(len(data) - start)); self.end_headers()
        piece = data[start:]
        if os.path.exists(ROOT + "/drops"): piece = piece[:400000]  # hangs up in the middle, every time
        if os.path.exists(ROOT + "/slow") and len(piece) > 200000:
            half = len(piece) // 2
            self.wfile.write(piece[:half]); self.wfile.flush(); time.sleep(0.35)
            self.wfile.write(piece[half:])
            return
        self.wfile.write(piece)

    def log_message(self, *a): pass


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Page)
with open(sys.argv[2] + ".new", "w") as f: f.write(str(server.server_port))
os.rename(sys.argv[2] + ".new", sys.argv[2])
server.serve_forever()
