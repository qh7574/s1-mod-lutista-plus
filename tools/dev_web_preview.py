#!/usr/bin/env python3
"""Local development & visual preview mock server for Lutista+ REMOTE Web UI.

Run: python3 tools/dev_web_preview.py
Open: http://127.0.0.1:18080/
"""
from http.server import HTTPServer, BaseHTTPRequestHandler
from urllib.parse import urlparse, parse_qs, unquote_plus
from pathlib import Path
import io
import json
import struct
import zipfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
HTML_PATH = ROOT / "firmware/linux/web/index.html"

ICON_SVG = b'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64">
<rect x="8" y="8" width="12" height="48" rx="3" fill="#FF4D4F"/>
<rect x="26" y="8" width="12" height="48" rx="3" fill="#2DD4BF"/>
<rect x="44" y="8" width="12" height="48" rx="3" fill="#3B82F6"/>
</svg>'''

def make_bars_png(size: int) -> bytes:
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)
    s = size / 64.0
    r = size * 0.22
    y0, y1 = int(round(14 * s)), int(round(50 * s))
    bars = [
        (int(round(14 * s)), int(round(23 * s)), (0xFF, 0x4D, 0x4F)),
        (int(round(27.5 * s)), int(round(36.5 * s)), (0x2D, 0xD4, 0xBF)),
        (int(round(41 * s)), int(round(50 * s)), (0x3B, 0x82, 0xF6)),
    ]
    bg = (0x0B, 0x0D, 0x11)
    r2_in = (r - 0.8) ** 2
    r2_out = (r + 0.8) ** 2
    raw = bytearray()
    for y in range(size):
        raw.append(0)
        dy = (r - y - 0.5) if y < r else ((y + 0.5 - (size - r)) if y >= size - r else 0.0)
        in_bar_y = (y0 <= y < y1)
        for x in range(size):
            dx = (r - x - 0.5) if x < r else ((x + 0.5 - (size - r)) if x >= size - r else 0.0)
            alpha = 255
            if dx > 0.0 and dy > 0.0:
                d2 = dx * dx + dy * dy
                if d2 >= r2_out: alpha = 0
                elif d2 > r2_in: alpha = int(max(0.0, min(255.0, (r + 0.8 - (d2 ** 0.5)) / 1.6 * 255.0)))
            if alpha == 0:
                raw.extend((0, 0, 0, 0))
            else:
                rgb = bg
                if in_bar_y:
                    for bx0, bx1, col in bars:
                        if bx0 <= x < bx1:
                            rgb = col
                            break
                raw.extend((rgb[0], rgb[1], rgb[2], alpha))
    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")

PNG_192 = make_bars_png(192)
PNG_512 = make_bars_png(512)

MANIFEST_JSON = json.dumps({
    "id": "/",
    "name": "Lutista+ DC-S1 Remote",
    "short_name": "Lutista+",
    "description": "Lumix DC-S1 Wireless Control & Gallery",
    "start_url": "/",
    "scope": "/",
    "display": "standalone",
    "orientation": "any",
    "background_color": "#0B0D11",
    "theme_color": "#0B0D11",
    "icons": [
        {"src": "/icon-192.png?v=2", "sizes": "192x192", "type": "image/png", "purpose": "any"},
        {"src": "/icon-512.png?v=2", "sizes": "512x512", "type": "image/png", "purpose": "any"},
    ],
}).encode()

SW_JS = b"self.addEventListener('install',e=>{self.skipWaiting();});\nself.addEventListener('activate',e=>{e.waitUntil(self.clients.claim());});\nself.addEventListener('fetch',e=>{if(e.request.method==='GET')e.respondWith(fetch(e.request));});\n"

MOCK_TREE = [
    {"idx": 0, "title": "LUT", "file": "LUT.S1P", "items": [
        {"p": "0", "t": 0, "l": "启用实时 3D LUT", "v": 1},
        {"p": "1", "t": 6, "l": "3D LUT 预设", "v": 1, "opts": ["NONE (关闭)", "KODAK 2383", "FUJI ETERNA", "CLASSIC CHROME", "V-LOG -> 709"]},
        {"p": "2", "t": 2, "l": "混合强度", "v": 85, "min": 0, "max": 100, "step": 5, "dec": 0, "u": "%"},
        {"p": "3", "t": 0, "l": "照片直出烘焙", "v": 1},
        {"p": "4", "t": 4, "l": "LUT 进阶管线", "sum": "标准", "items": [
            {"p": "4.0", "t": 0, "l": "高光 Rolloff 保护", "v": 1},
            {"p": "4.1", "t": 2, "l": "副 LUT 混合强度", "v": 65, "min": 0, "max": 100, "step": 5, "dec": 0, "u": "%"},
            {"p": "4.2", "t": 3, "l": "重命名当前预设", "btn": "改名"},
        ]},
        {"p": "5", "t": 3, "l": "刷新卡内 LUT", "btn": "扫描"},
        {"p": "6", "t": 3, "l": "生成高速缓存", "btn": "生成"},
        {"p": "7", "t": 5, "l": "当前管线状态", "txt": "KODAK 2383 · 85%"},
    ]},
    {"idx": 1, "title": "UNLOCK", "file": "UNLOCK.S1P", "items": [
        {"p": "0", "t": 0, "l": "视频录制不限时", "v": 1},
        {"p": "1", "t": 4, "l": "视频规格解锁", "sum": "ALL-I + 3K OG", "items": [
            {"p": "1.0", "t": 0, "l": "ALL-I 高码率全家桶", "v": 1},
            {"p": "1.1", "t": 0, "l": "3K Open Gate (2880x1920 60p)", "v": 1},
        ]},
    ]},
    {"idx": 2, "title": "TOOLS", "file": "TOOLS.S1P", "items": [
        {"p": "0", "t": 6, "l": "关机快门帘保护", "v": 2, "opts": ["关闭", "仅一次", "始终"]},
        {"p": "1", "t": 0, "l": "MF 陷阱对焦总开关", "v": 1},
        {"p": "2", "t": 4, "l": "陷阱对焦设置", "sum": "低 · 2060", "items": [
            {"p": "2.0", "t": 6, "l": "合焦灵敏度", "v": 1, "opts": ["极低", "低", "中", "高", "20-60 F5.6"]},
            {"p": "2.1", "t": 0, "l": "峰值指示器", "v": 1},
        ]},
    ]},
    {"idx": 3, "title": "REMOTE", "file": "REMOTE.S1P", "items": [
        {"p": "0", "t": 0, "l": "相机热点 (AP + Web)", "v": 0},
        {"p": "1", "t": 0, "l": "连接外部热点 (5G + Web)", "v": 1},
        {"p": "2", "t": 5, "l": "服务地址与状态", "txt": "5G 192.168.43.128:8080"},
    ]},
]

MOCK_DIRS = {
    "A:\\DCIM": [
        {"name": "102_PANA", "size": 0, "dir": 1},
        {"name": "P1028901.JPG", "size": 9421800, "dir": 0},
        {"name": "P1028901.RW2", "size": 36280440, "dir": 0},
        {"name": "P1028902.JPG", "size": 10248120, "dir": 0},
        {"name": "P1028903.MOV", "size": 284192000, "dir": 0},
        {"name": "P1028904.JPG", "size": 8742100, "dir": 0},
        {"name": "P1028905.JPG", "size": 11384220, "dir": 0},
        {"name": "P1028906.RW2", "size": 37912000, "dir": 0},
        {"name": "P1028907.MOV", "size": 412800000, "dir": 0},
        {"name": "P1028908.JPG", "size": 9182000, "dir": 0},
    ],
    "A:\\DCIM\\102_PANA": [
        {"name": "P1028880.JPG", "size": 9821000, "dir": 0},
        {"name": "P1028881.MOV", "size": 192800000, "dir": 0},
    ],
    "A:\\": [
        {"name": "DCIM", "size": 0, "dir": 1},
        {"name": "LUT", "size": 0, "dir": 1},
        {"name": "S1_DK.BIN", "size": 49324, "dir": 0},
        {"name": "REMOTE.S1P", "size": 9728, "dir": 0},
        {"name": "S1_WEB.ELF", "size": 30464, "dir": 0},
        {"name": "S1_PLUG.LST", "size": 92, "dir": 0},
    ],
}

MOCK_WIFI = {
    "ap_ssid": "Lumix-S1-Mod", "ap_pass": "12345678",
    "sta_ssid": "iPhone-5G", "sta_pass": "********",
    "ip": "192.168.43.128", "wifi_state": 3,
}
MOCK_RATINGS = {
    "A:\\DCIM\\P1028908.JPG": 5,
    "A:\\DCIM\\P1028906.RW2": 3,
    "A:\\DCIM\\P1028904.JPG": 4,
}

def make_mock_thumb_svg(name: str) -> bytes:
    h = sum(ord(c) for c in name) % 360
    h2 = (h + 52) % 360
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 320 320">
<defs><linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
  <stop offset="0" stop-color="hsl({h},52%,34%)"/><stop offset="1" stop-color="hsl({h2},58%,18%)"/>
</linearGradient></defs>
<rect width="320" height="320" fill="url(#bg)"/>
<circle cx="220" cy="95" r="42" fill="rgba(255,220,160,0.45)"/>
<path d="M0 240 L95 145 L175 215 L235 160 L320 245 L320 320 L0 320 Z" fill="rgba(10,14,22,0.55)"/>
<path d="M0 275 L120 205 L215 260 L320 215 L320 320 L0 320 Z" fill="rgba(10,14,22,0.78)"/>
</svg>'''.encode()

class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args): pass
    def send_bytes(self, code, ctype, data):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        u = urlparse(self.path)
        qs = parse_qs(u.query)
        if u.path == "/":
            self.send_bytes(200, "text/html; charset=utf-8", HTML_PATH.read_bytes())
        elif u.path in ("/icon.svg", "/favicon.ico"):
            self.send_bytes(200, "image/svg+xml", ICON_SVG)
        elif u.path == "/icon-192.png":
            self.send_bytes(200, "image/png", PNG_192)
        elif u.path == "/icon-512.png":
            self.send_bytes(200, "image/png", PNG_512)
        elif u.path == "/sw.js":
            self.send_bytes(200, "application/javascript; charset=utf-8", SW_JS)
        elif u.path == "/manifest.webmanifest":
            self.send_bytes(200, "application/manifest+json", MANIFEST_JSON)
        elif u.path == "/api/status":
            self.send_bytes(200, "application/json", json.dumps({
                "bridge_ver": 6, "rtos_ready": 1, "rtos_hb": 1240, "drive": "A",
                "plugins": 5, "hooks": 18, "linux_pid": 7850, "linux_hb": 910,
                "req_count": 42, "wifi_state": 3, "fast_kb": 512, "fast_ram": 1,
                "ip": "192.168.43.128"
            }).encode())
        elif u.path == "/api/ui/tree":
            self.send_bytes(200, "application/json; charset=utf-8", json.dumps(MOCK_TREE).encode())
        elif u.path == "/api/wifi/config":
            self.send_bytes(200, "application/json", json.dumps(MOCK_WIFI).encode())
        elif u.path == "/api/ls":
            p = qs.get("path", ["A:\\DCIM"])[0].rstrip("\\")
            key = p + "\\" if len(p) == 2 else p
            self.send_bytes(200, "application/json", json.dumps(MOCK_DIRS.get(key, MOCK_DIRS["A:\\DCIM"])).encode())
        elif u.path == "/api/rating":
            p = qs.get("path", [""])[0]
            self.send_bytes(200, "application/json", json.dumps({"rating": MOCK_RATINGS.get(p, 0)}).encode())
        elif u.path == "/api/thumb":
            p = qs.get("path", ["IMG"])[0]
            data = make_mock_thumb_svg(p)
            self.send_response(200)
            self.send_header("Content-Type", "image/svg+xml")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("X-S1-Rating", str(MOCK_RATINGS.get(p, 0)))
            self.send_header("Access-Control-Expose-Headers", "X-S1-Rating")
            self.end_headers()
            self.wfile.write(data)
        elif u.path == "/api/file":
            p = qs.get("path", [""])[0]
            if p.upper().endswith("LIST.TXT"):
                self.send_bytes(200, "text/plain", b"KODAK238.CUB|Kodak 2383 Warm\r\nETERNA01.CUB|Fuji Eterna 250D\r\nCHRM001.CUB|Classic Chrome\r\n")
            else:
                self.send_bytes(200, "image/svg+xml", make_mock_thumb_svg(p))
        elif u.path == "/api/dmesg":
            long_line = "[   53.401] [s1_web] " + ("LONG_KERNEL_DIAG_TRACE_0x83900000_DMA_BURST_512K_" * 6) + "\n"
            self.send_bytes(200, "text/plain", (
                "[   45.351] [MTK-WIFI] WMT turn on WIFI success!\n"
                "[   52.100] [s1_web] fast_buf pa=0x83900000 sz=524288\n" + long_line
            ).encode())
        elif u.path == "/api/bench":
            self.send_bytes(200, "application/octet-stream", b"\0" * (16 * 1024 * 1024))
        else:
            self.send_bytes(404, "text/plain", b"not found")

    def do_POST(self):
        u = urlparse(self.path)
        qs = parse_qs(u.query)
        n = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(n) if n > 0 else b""
        if u.path == "/api/rating":
            p = qs.get("path", [""])[0]
            v = max(0, min(5, int(qs.get("v", ["0"])[0])))
            MOCK_RATINGS[p] = v
            self.send_bytes(200, "application/json", json.dumps({"ok": 1, "rating": v, "patched": 1}).encode())
            return
        if u.path == "/api/zip":
            txt = body.decode("utf-8", errors="ignore")
            if txt.startswith("paths="): txt = unquote_plus(txt[6:])
            paths = [ln.strip() for ln in txt.splitlines() if ln.strip()]
            buf = io.BytesIO()
            with zipfile.ZipFile(buf, "w", compression=zipfile.ZIP_STORED) as zf:
                for p in paths:
                    bn = p.replace("/", "\\").split("\\")[-1]
                    zf.writestr(bn, make_mock_thumb_svg(bn))
            data = buf.getvalue()
            self.send_response(200)
            self.send_header("Content-Type", "application/zip")
            self.send_header("Content-Disposition", 'attachment; filename="LUTISTA_BATCH.zip"')
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        if u.path == "/api/ui/set":
            pidx = int(qs.get("p", ["0"])[0])
            path = qs.get("path", ["0"])[0]
            val = int(qs.get("v", ["0"])[0])
            if pidx == 0 and path == "4.2":
                self.send_bytes(200, "application/json; charset=utf-8", json.dumps({
                    "ok": 1, "input": {"title": "重命名预设", "initial": "KODAK_2383", "max": 15}
                }).encode())
                return
            for pl in MOCK_TREE:
                if pl["idx"] == pidx:
                    for it in pl["items"]:
                        if it["p"] == path: it["v"] = val
                        for sub in it.get("items", []):
                            if sub["p"] == path: sub["v"] = val
        elif u.path == "/api/ui/text":
            self.send_bytes(200, "application/json", b'{"ok":1}')
            return
        self.send_bytes(200, "application/json", b'{"ok":1}')

    def do_DELETE(self):
        self.send_bytes(200, "application/json", b'{"ok":1}')

if __name__ == "__main__":
    srv = HTTPServer(("127.0.0.1", 18080), Handler)
    print("Preview server running at http://127.0.0.1:18080/")
    srv.serve_forever()
