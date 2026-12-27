#!/usr/bin/env python3
"""
FCEUmm-PS2 Box Art HTTP-to-HTTPS Proxy
======================================
PlayStation 2 (PS2SDK / GCC 3.2.3) has no TLS/HTTPS library, so it fetches
box art over plain HTTP on your local network. Run this script on any PC,
Mac, Linux box, Raspberry Pi, or Android Termux on the same Wi-Fi/LAN as
your PS2.

Usage:
    python3 tools/art_proxy.py [--host 0.0.0.0] [--port 8080] [--cache ./art_cache]

Optional (recommended for fast, small 256x256 baseline JPEGs on PS2):
    pip install pillow

Then set in your PS2 FCEUltra.cnf:
    ArtAutoFetch = 1
    ArtServerURL = http://<YOUR-PC-LAN-IP>:8080/nes/
"""

import argparse
import http.server
import io
import os
import re
import socket
import socketserver
import sys
import urllib.error
import urllib.parse
import urllib.request

LIBRETRO_BASE = (
    "https://thumbnails.libretro.com/"
    "Nintendo%20-%20Nintendo%20Entertainment%20System/Named_Boxarts/"
)
MAX_PS2_BYTES = 512 * 1024
USER_AGENT = "FCEUmm-PS2-ArtProxy/1.0"

try:
    from PIL import Image  # type: ignore
    HAS_PIL = True
except ImportError:
    Image = None
    HAS_PIL = False


def get_lan_ip() -> str:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("8.8.8.8", 80))
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


def sanitize_libretro_name(name: str) -> str:
    """Libretro thumbnail filename rules replace &*/:`<>?\\| with underscores."""
    return re.sub(r'[&*/:`<>?\\|"]', "_", name).strip()


def candidate_names(rom_stem: str) -> list:
    """Generate ordered candidate libretro box art base names for a ROM stem."""
    raw = rom_stem.strip()
    cands = []

    def add(n: str) -> None:
        n = n.strip()
        if n and n not in cands:
            cands.append(n)

    add(raw)
    add(sanitize_libretro_name(raw))

    # Strip common GoodNES/No-Intro bracket tags like [!], [h1], [T+Eng]
    no_brackets = re.sub(r"\s*\[[^\]]*\]", "", raw).strip()
    add(no_brackets)
    add(sanitize_libretro_name(no_brackets))

    # Strip trailing parenthetical tags like (Rev 1), (Beta), (USA) for fallback lookup
    base_title = re.sub(r"\s*\([^)]*\)", "", no_brackets).strip()
    base_title = sanitize_libretro_name(base_title)
    if base_title:
        # Handle "Title, The" / "The Title" swaps subtly? Keep simple first:
        for region in (
            "(USA)",
            "(USA, Europe)",
            "(World)",
            "(Europe)",
            "(Japan)",
            "(Japan, USA)",
        ):
            add(f"{base_title} {region}")
        add(base_title)

    return cands


def convert_image_for_ps2(data: bytes, want_jpg: bool) -> tuple:
    """
    If Pillow is installed, resize to fit 256x256 and output baseline JPEG or PNG.
    Otherwise return the original image bytes (PS2 detects PNG/JPG by magic bytes).
    """
    if not HAS_PIL:
        ext = "jpg" if data[:3] == b"\xff\xd8\xff" else "png"
        return data, ext

    img = Image.open(io.BytesIO(data))
    img.thumbnail((256, 256), Image.Resampling.LANCZOS)

    out = io.BytesIO()
    if want_jpg:
        # Flatten alpha over dark browser backdrop RGB(16, 16, 24)
        if img.mode in ("RGBA", "LA") or (img.mode == "P" and "transparency" in img.info):
            rgba = img.convert("RGBA")
            bg = Image.new("RGB", rgba.size, (16, 16, 24))
            bg.paste(rgba, mask=rgba.split()[3])
            img = bg
        else:
            img = img.convert("RGB")
        img.save(out, format="JPEG", quality=85, optimize=True, progressive=False)
        return out.getvalue(), "jpg"

    img.save(out, format="PNG", optimize=True)
    return out.getvalue(), "png"


def fetch_from_libretro(rom_stem: str) -> bytes:
    """Try downloading matching box art PNG from thumbnails.libretro.com over HTTPS."""
    for name in candidate_names(rom_stem):
        url = LIBRETRO_BASE + urllib.parse.quote(name + ".png", safe="")
        req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
        try:
            with urllib.request.urlopen(req, timeout=8) as resp:
                if resp.status == 200:
                    body = resp.read(8 * 1024 * 1024)
                    if body.startswith(b"\x89PNG\r\n\x1a\n") or body.startswith(b"\xff\xd8\xff"):
                        return body
        except urllib.error.HTTPError as exc:
            if exc.code == 404:
                continue
            print(f"[proxy] HTTP {exc.code} for {name}", file=sys.stderr)
        except Exception as exc:
            print(f"[proxy] Fetch error for {name}: {exc}", file=sys.stderr)
            break
    return b""


class ArtProxyHandler(http.server.BaseHTTPRequestHandler):
    cache_dir = "./art_cache"
    offline = False

    def log_message(self, fmt: str, *args) -> None:
        print(f"[proxy] {self.address_string()} - {fmt % args}")

    def _send_bytes(self, code: int, content_type: str, body: bytes) -> None:
        self.send_response(code)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        if body:
            self.wfile.write(body)

    def _safe_cache_path(self, filename: str) -> str:
        clean = os.path.basename(filename)
        if not clean or clean in (".", ".."):
            return ""
        root = os.path.realpath(self.cache_dir)
        path = os.path.realpath(os.path.join(root, clean))
        if not path.startswith(root + os.sep):
            return ""
        return path

    def do_GET(self) -> None:
        parsed = urllib.parse.urlparse(self.path)
        raw_path = urllib.parse.unquote(parsed.path)

        if raw_path in ("/", "/health"):
            msg = b"FCEUmm-PS2 Art Proxy OK\n"
            self._send_bytes(200, "text/plain", msg)
            return

        # Expect /nes/<rom_stem>.<ext> (or /<rom_stem>.<ext>)
        if raw_path.startswith("/nes/"):
            rel = raw_path[len("/nes/"):]
        else:
            rel = raw_path.lstrip("/")

        if not rel or "/" in rel or "\\" in rel:
            self._send_bytes(404, "text/plain", b"Not Found\n")
            return

        stem, ext = os.path.splitext(rel)
        ext = ext.lower()
        want_jpg = ext in (".jpg", ".jpeg", "")
        if not stem:
            self._send_bytes(404, "text/plain", b"Not Found\n")
            return

        # 1. Check local cache (exact requested format, then alternative)
        safe_stem = sanitize_libretro_name(stem)
        check_files = []
        for s in (stem, safe_stem):
            if want_jpg:
                check_files.extend([f"{s}.jpg", f"{s}.png"])
            else:
                check_files.extend([f"{s}.png", f"{s}.jpg"])

        for fname in check_files:
            cpath = self._safe_cache_path(fname)
            if cpath and os.path.isfile(cpath):
                with open(cpath, "rb") as f:
                    data = f.read()
                if len(data) <= MAX_PS2_BYTES:
                    ctype = "image/jpeg" if data[:3] == b"\xff\xd8\xff" else "image/png"
                    self._send_bytes(200, ctype, data)
                    return

        if self.offline:
            self._send_bytes(404, "text/plain", b"Not in cache (offline mode)\n")
            return

        # 2. Fetch over HTTPS from thumbnails.libretro.com
        raw_img = fetch_from_libretro(stem)
        if not raw_img:
            self._send_bytes(404, "text/plain", b"Box art not found\n")
            return

        out_img, out_ext = convert_image_for_ps2(raw_img, want_jpg=want_jpg)
        if len(out_img) > MAX_PS2_BYTES:
            print(
                f"[proxy] Warning: {stem} is {len(out_img)} bytes (> {MAX_PS2_BYTES}). "
                "Install Pillow (`pip install pillow`) to auto-resize to 256x256 JPEG.",
                file=sys.stderr,
            )
            self._send_bytes(413, "text/plain", b"Image too large for PS2; install pillow\n")
            return

        # 3. Cache locally for instant future loads
        os.makedirs(self.cache_dir, exist_ok=True)
        save_path = self._safe_cache_path(f"{safe_stem}.{out_ext}")
        if save_path:
            try:
                with open(save_path, "wb") as f:
                    f.write(out_img)
            except OSError as exc:
                print(f"[proxy] Could not cache {save_path}: {exc}", file=sys.stderr)

        ctype = "image/jpeg" if out_ext == "jpg" else "image/png"
        self._send_bytes(200, ctype, out_img)


class ThreadedTCPServer(socketserver.ThreadingMixIn, socketserver.TCPServer):
    allow_reuse_address = True
    daemon_threads = True


def main() -> int:
    parser = argparse.ArgumentParser(description="FCEUmm-PS2 Box Art HTTP->HTTPS Proxy")
    parser.add_argument("--host", default="0.0.0.0", help="Bind address (default: 0.0.0.0)")
    parser.add_argument("--port", type=int, default=8080, help="HTTP port (default: 8080)")
    parser.add_argument("--cache", default="./art_cache", help="Local art cache folder")
    parser.add_argument("--offline", action="store_true", help="Serve local cache only")
    args = parser.parse_args()

    os.makedirs(args.cache, exist_ok=True)
    ArtProxyHandler.cache_dir = args.cache
    ArtProxyHandler.offline = args.offline

    lan_ip = get_lan_ip()
    print("FCEUmm-PS2 Box Art Proxy running!")
    print(f"  Listening : http://{args.host}:{args.port}/nes/")
    print(f"  Cache dir : {os.path.abspath(args.cache)}")
    print(f"  Pillow    : {'enabled (auto-resize to 256x256 JPEG)' if HAS_PIL else 'not installed (serving original PNG; run `pip install pillow` for faster 256x256 JPEGs)'}")
    print(f"  Mode      : {'offline cache only' if args.offline else 'online (thumbnails.libretro.com)'}")
    print("")
    print("Put this in your PS2 FCEUltra.cnf:")
    print("  ArtAutoFetch = 1")
    print(f"  ArtServerURL = http://{lan_ip}:{args.port}/nes/")
    print("")

    try:
        with ThreadedTCPServer((args.host, args.port), ArtProxyHandler) as httpd:
            httpd.serve_forever()
    except KeyboardInterrupt:
        print("\nStopped.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
