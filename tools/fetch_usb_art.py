#!/usr/bin/env python3
"""
FCEUmm-PS2 Bulk USB Box Art Downloader
======================================
Scans a folder of NES ROMs (.nes, .zip, .fds, .unf, .unif), downloads matching
official NES box art from thumbnails.libretro.com, and saves each image under
the EXACT filename FCEUmm-PS2 looks for in the `art/` folder!

Usage:
    python3 fetch_usb_art.py <roms_folder> <output_art_folder>

Examples:
    # Windows (USB drive E:)
    python fetch_usb_art.py E:\\NES E:\\FCEUMM\\art

    # macOS / Linux
    python3 fetch_usb_art.py /media/usb/NES /media/usb/FCEUMM/art

Optional (recommended for fast, small 256x256 JPEGs on PS2):
    pip install pillow
"""

import argparse
import io
import os
import re
import sys
import urllib.error
import urllib.parse
import urllib.request

ROM_EXTS = {".nes", ".zip", ".fds", ".unf", ".unif"}
LIBRETRO_BASE = (
    "https://thumbnails.libretro.com/"
    "Nintendo%20-%20Nintendo%20Entertainment%20System/Named_Boxarts/"
)
USER_AGENT = "FCEUmm-PS2-USBArtFetcher/1.0"

try:
    from PIL import Image  # type: ignore
    HAS_PIL = True
except ImportError:
    Image = None
    HAS_PIL = False


def sanitize_libretro_name(name: str) -> str:
    return re.sub(r'[&*/:`<>?\\|"]', "_", name).strip()


def candidate_names(rom_stem: str) -> list:
    raw = rom_stem.strip()
    cands = []

    def add(n: str) -> None:
        n = n.strip()
        if n and n not in cands:
            cands.append(n)

    add(raw)
    add(sanitize_libretro_name(raw))

    no_brackets = re.sub(r"\s*\[[^\]]*\]", "", raw).strip()
    add(no_brackets)
    add(sanitize_libretro_name(no_brackets))

    base_title = re.sub(r"\s*\([^)]*\)", "", no_brackets).strip()
    base_title = sanitize_libretro_name(base_title)
    if base_title:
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


def convert_for_ps2(data: bytes) -> tuple:
    if not HAS_PIL:
        ext = "jpg" if data[:3] == b"\xff\xd8\xff" else "png"
        return data, ext

    img = Image.open(io.BytesIO(data))
    img.thumbnail((256, 256), Image.Resampling.LANCZOS)
    if img.mode in ("RGBA", "LA") or (img.mode == "P" and "transparency" in img.info):
        rgba = img.convert("RGBA")
        bg = Image.new("RGB", rgba.size, (16, 16, 24))
        bg.paste(rgba, mask=rgba.split()[3])
        img = bg
    else:
        img = img.convert("RGB")

    out = io.BytesIO()
    img.save(out, format="JPEG", quality=85, optimize=True, progressive=False)
    return out.getvalue(), "jpg"


def fetch_art(rom_stem: str) -> tuple:
    for name in candidate_names(rom_stem):
        url = LIBRETRO_BASE + urllib.parse.quote(name + ".png", safe="")
        req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
        try:
            with urllib.request.urlopen(req, timeout=10) as resp:
                if resp.status == 200:
                    body = resp.read(8 * 1024 * 1024)
                    if body.startswith(b"\x89PNG\r\n\x1a\n") or body.startswith(b"\xff\xd8\xff"):
                        return body, name
        except urllib.error.HTTPError as exc:
            if exc.code == 404:
                continue
            print(f"    HTTP {exc.code} for '{name}'", file=sys.stderr)
        except Exception as exc:
            print(f"    Network error for '{name}': {exc}", file=sys.stderr)
            break
    return b"", ""


def find_roms(roms_dir: str, recursive: bool) -> list:
    roms = []
    if recursive:
        for root, _, files in os.walk(roms_dir):
            for f in sorted(files):
                stem, ext = os.path.splitext(f)
                if ext.lower() in ROM_EXTS and stem:
                    roms.append((stem, os.path.join(root, f)))
    else:
        for f in sorted(os.listdir(roms_dir)):
            full = os.path.join(roms_dir, f)
            if not os.path.isfile(full):
                continue
            stem, ext = os.path.splitext(f)
            if ext.lower() in ROM_EXTS and stem:
                roms.append((stem, full))
    return roms


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Download NES box art into an FCEUmm-PS2 USB art/ folder."
    )
    parser.add_argument("roms_dir", help="Folder containing your .nes/.zip ROMs")
    parser.add_argument(
        "art_dir",
        nargs="?",
        default=None,
        help="Destination art folder (default: <roms_dir>/art)",
    )
    parser.add_argument(
        "--recursive", "-r", action="store_true", help="Scan subfolders inside roms_dir"
    )
    parser.add_argument(
        "--overwrite", action="store_true", help="Re-download existing images"
    )
    args = parser.parse_args()

    if not os.path.isdir(args.roms_dir):
        print(f"Error: ROM folder not found: {args.roms_dir}", file=sys.stderr)
        return 1

    art_dir = args.art_dir or os.path.join(args.roms_dir, "art")
    os.makedirs(art_dir, exist_ok=True)

    roms = find_roms(args.roms_dir, args.recursive)
    if not roms:
        print(f"No NES ROM files found in: {args.roms_dir}")
        return 0

    print(f"Found {len(roms)} ROM(s) in: {args.roms_dir}")
    print(f"Saving box art to: {os.path.abspath(art_dir)}")
    print(
        "Pillow: "
        + (
            "enabled (saving fast 256x256 JPEGs)"
            if HAS_PIL
            else "not installed (saving original PNGs; run `pip install pillow` for faster 256x256 JPEGs)"
        )
    )
    print("")

    seen = set()
    saved = 0
    skipped = 0
    missing = 0

    for stem, _ in roms:
        if stem in seen:
            continue
        seen.add(stem)

        existing_jpg = os.path.join(art_dir, f"{stem}.jpg")
        existing_png = os.path.join(art_dir, f"{stem}.png")
        if not args.overwrite and (os.path.isfile(existing_jpg) or os.path.isfile(existing_png)):
            print(f"[skip] {stem} (already exists)")
            skipped += 1
            continue

        print(f"[get ] {stem} ...", end=" ", flush=True)
        raw_img, matched = fetch_art(stem)
        if not raw_img:
            print("NOT FOUND")
            missing += 1
            continue

        out_img, out_ext = convert_for_ps2(raw_img)
        dest = os.path.join(art_dir, f"{stem}.{out_ext}")
        with open(dest, "wb") as f:
            f.write(out_img)
        print(f"SAVED ({os.path.basename(dest)}, {len(out_img) // 1024} KB, matched '{matched}')")
        saved += 1

    print("")
    print(f"Done! Saved: {saved}, Skipped: {skipped}, Missing: {missing}")
    print("Copy the `art/` folder into `USB:/FCEUMM/art/` (or `USB:/<your ROM folder>/art/`).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
