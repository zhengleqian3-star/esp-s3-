#!/usr/bin/env python3
"""
Badge-5 LCD v2 PC Visual Simulator & Bezel-Safe Previewer (Zero external dependencies).
Serves a local 127.0.0.1 interactive 240x320 / 320x240 Badge-5 workbench in your browser:
  - Pixel-accurate 240x320 LCD with 3D-printed shell bezel safe-margin overlay (y=22..294)
  - Rotary encoder (mouse wheel / Up/Down / J/K), OK (Enter/Space), A Back (A/Esc), B Home (B/H)
  - QMI8658A 6-axis IMU tilt simulator (exact Badge-5 axes: upright=-X, CW landscape=-Y)
  - Built-in live previews (MagicBox Launcher, Retro Green BB-Pager, PocketBox Dark Grid)
  - Load any local PNG / raw RGB565BE .bin framebuffer dump, or custom HTML5 prototype (--project)
  - One-click 240x320 PNG screenshot export

Usage:
  python tools/badge5_sim/sim.py
  python tools/badge5_sim/sim.py --port 8765 --no-browser
  python tools/badge5_sim/sim.py --image preview.png
"""
import argparse
import http.server
import json
import mimetypes
import socketserver
import threading
import urllib.parse
import webbrowser
from pathlib import Path

HERE = Path(__file__).resolve().parent
WEB_DIR = HERE / "web"

STATE = {
    "board": "Badge-5 LCD v2 (ESP32-S3 N16R8)",
    "width": 240,
    "height": 320,
    "safe_top": 22,
    "safe_bottom": 294,
    "image_path": None,
    "project_dir": None,
}


class SimHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def _send(self, code: int, ctype: str, body: bytes):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path

        if path == "/api/status":
            payload = json.dumps({
                "ok": True,
                "board": STATE["board"],
                "width": STATE["width"],
                "height": STATE["height"],
                "safe_top": STATE["safe_top"],
                "safe_bottom": STATE["safe_bottom"],
                "has_image": STATE["image_path"] is not None,
                "has_project": STATE["project_dir"] is not None,
            }, ensure_ascii=False).encode("utf-8")
            return self._send(200, "application/json; charset=utf-8", payload)

        if path == "/api/image" and STATE["image_path"]:
            p = Path(STATE["image_path"])
            if p.is_file():
                ctype = mimetypes.guess_type(str(p))[0] or "application/octet-stream"
                return self._send(200, ctype, p.read_bytes())
            return self._send(404, "text/plain", b"Image not found")

        if path.startswith("/project/") and STATE["project_dir"]:
            rel = path[len("/project/"):].lstrip("/")
            base = Path(STATE["project_dir"]).resolve()
            target = (base / rel).resolve()
            if str(target).startswith(str(base)) and target.is_file():
                ctype = mimetypes.guess_type(str(target))[0] or "application/octet-stream"
                return self._send(200, ctype, target.read_bytes())
            return self._send(404, "text/plain", b"Not found")

        if path == "/":
            path = "/index.html"
        target = (WEB_DIR / path.lstrip("/")).resolve()
        if str(target).startswith(str(WEB_DIR.resolve())) and target.is_file():
            ctype = mimetypes.guess_type(str(target))[0] or "application/octet-stream"
            if ctype.startswith("text/") or ctype.endswith("javascript"):
                ctype += "; charset=utf-8"
            return self._send(200, ctype, target.read_bytes())
        return self._send(404, "text/plain", b"Not found")


def main():
    ap = argparse.ArgumentParser(description="Badge-5 LCD v2 PC Visual Simulator")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--image", help="Optional local PNG/RGB565 image to inspect inside Badge-5 bezel")
    ap.add_argument("--project", help="Optional local HTML5 Canvas prototype directory")
    ap.add_argument("--no-browser", action="store_true")
    args = ap.parse_args()

    if args.image:
        STATE["image_path"] = str(Path(args.image).resolve())
    if args.project:
        STATE["project_dir"] = str(Path(args.project).resolve())

    socketserver.TCPServer.allow_reuse_address = True
    httpd = socketserver.TCPServer(("127.0.0.1", args.port), SimHandler)
    url = f"http://127.0.0.1:{args.port}/"
    print(f"Badge-5 PC Visual Simulator running at {url}", flush=True)
    if not args.no_browser:
        threading.Timer(0.4, lambda: webbrowser.open(url)).start()
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        httpd.server_close()


if __name__ == "__main__":
    main()
