#!/usr/bin/env python3
"""Download real OpenStreetMap 256x256 PNG tiles and convert them to Gearbox6 .gbt SD tiles.

Output format (.gbt):
  16-byte header: magic "GBXT" (4B), uint16 width=256, uint16 height=256,
                  uint8 zoom, uint8 fmt=0 (raw RGB565 LE), uint16 reserved=0,
                  uint32 tile_bytes=131072
  Followed by 256*256 little-endian RGB565 pixels (ready for /sd/maps/osm/{z}/{x}/{y}.gbt).
"""

from __future__ import annotations

import argparse
import io
import math
import struct
import time
import urllib.request
from pathlib import Path
from PIL import Image


def deg2tile(lat: float, lon: float, z: int) -> tuple[int, int]:
    lat_r = math.radians(lat)
    n = 1 << z
    tx = int((lon + 180.0) / 360.0 * n)
    ty = int((1.0 - math.asinh(math.tan(lat_r)) / math.pi) / 2.0 * n)
    return tx, ty


def image_to_gbt(img: Image.Image, zoom: int) -> bytes:
    rgb = img.convert("RGB").resize((256, 256))
    raw = bytearray(256 * 256 * 2)
    px = list(rgb.getdata())
    for i, (r, g, b) in enumerate(px):
        c565 = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
        raw[i * 2] = c565 & 0xFF
        raw[i * 2 + 1] = (c565 >> 8) & 0xFF
    header = struct.pack("<4sHHBBHI", b"GBXT", 256, 256, zoom, 0, 0, len(raw))
    return header + bytes(raw)


def main() -> int:
    ap = argparse.ArgumentParser(description="Fetch OSM tiles and convert to Gearbox6 .gbt")
    ap.add_argument("--lat", type=float, default=55.706, help="Center latitude")
    ap.add_argument("--lon", type=float, default=37.641, help="Center longitude")
    ap.add_argument("--zoom", type=int, default=14, choices=range(1, 19))
    ap.add_argument("--radius", type=int, default=1, help="Tile radius around center")
    ap.add_argument("--out", type=Path, default=Path("sd_maps/osm"))
    args = ap.parse_args()

    cx, cy = deg2tile(args.lat, args.lon, args.zoom)
    for x in range(cx - args.radius, cx + args.radius + 1):
        for y in range(cy - args.radius, cy + args.radius + 1):
            dest = args.out / str(args.zoom) / str(x) / f"{y}.gbt"
            dest.parent.mkdir(parents=True, exist_ok=True)
            if dest.exists():
                print(f"SKIP {dest}")
                continue
            url = f"https://tile.openstreetmap.org/{args.zoom}/{x}/{y}.png"
            req = urllib.request.Request(url, headers={"User-Agent": "Gearbox6-OS-TilePrep/1.0"})
            with urllib.request.urlopen(req, timeout=15) as resp:
                data = resp.read()
            img = Image.open(io.BytesIO(data))
            dest.write_bytes(image_to_gbt(img, args.zoom))
            print(f"OK   {dest} ({dest.stat().st_size} B)")
            time.sleep(0.25)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
