#!/usr/bin/env python3
"""Bake E72 icons and fonts only. Requires Pillow 13, DejaVu 2.37 and Node with
@napi-rs/canvas 0.1.80. Set E72_FONT_DIR to the directory containing the TTFs.
"""
import json
import os
import subprocess
import tempfile
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
MOCKUPS_HTML = ROOT / "design/mockups.html"
OUT_DIR = ROOT / "Api/Graphics/include/gbx/Api/Graphics"
FONTS = Path(os.getenv("E72_FONT_DIR", "/usr/share/fonts/truetype/dejavu"))
SIZES = [44, 32, 24, 16, 22]


def export_icons(tmp_dir, icon_ids, sizes):
    js = f"""
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const {{Canvas, Path2D, GlobalFonts}} = require('@napi-rs/canvas');
for (const face of ['DejaVuSansCondensed', 'DejaVuSansCondensed-Bold']) {{
  if (!GlobalFonts.registerFromPath(path.join({json.dumps(str(FONTS))},face+'.ttf'),'Arial'))
    throw new Error('Missing icon font '+face);
}}
const html = fs.readFileSync({json.dumps(str(MOCKUPS_HTML))}, 'utf8');
const script = html.split('<script>')[1].split('</script>')[0];
// Load the icon definitions without starting the interactive mockup.
const end = script.indexOf('const iconCache=');
if (end < 0) throw new Error('Missing E72 icon definitions');
const sandbox = {{window: {{}}, Path2D, document: {{createElement: () => new Canvas(320, 240)}}}};
vm.runInNewContext(script.slice(0, end), sandbox, {{filename: 'mockups.html'}});
// Draw the @ as paths so the icon never depends on system font fallback.
function email(size) {{
  const canvas = new Canvas(size, size), c = canvas.getContext('2d');
  c.scale(size/44, size/44);
  const {{box, gradient, path}} = sandbox.brushes(c);
  box(5,4,34,34,gradient(4,35,'#fff','#ddd7e5'),4,'#898493');
  box(6,5,32,14,gradient(5,14,'#ffffff8c','#ffffff06'),2);
  c.lineJoin = c.lineCap = 'round';
  path('M26 16L24 24C23 30 33 26 33 20C33 6 11 8 11 22C11 31 20 35 28 31'+
       ' M25 19C24 14 17 16 17 23C17 29 24 26 25 21', null, '#477afa', 2.8);
  return canvas;
}}
const outDir = {json.dumps(str(tmp_dir))};
for (const id of {json.dumps(icon_ids)}) {{
  for (const sz of {json.dumps(sizes)}) {{
    if (sz===22 && id!=="voicemail_pill") continue;
    const c = id === 'email' ? email(sz) : sandbox.renderE72Icon(id, sz);
    fs.writeFileSync(path.join(outDir, `${{id}}_${{sz}}.png`), c.toBuffer('image/png'));
  }}
}}
"""
    subprocess.run(["node", "-e", js], check=True)


def encode(indices):
    stream = bytearray()
    i = 0
    n = len(indices)
    while i < n:
        v = indices[i]
        run = 1
        while run < 64 and i + run < n and indices[i + run] == v:
            run += 1
        if not v or run >= 3:
            stream.append((64 if v else 0) + run - 1)
            if v:
                stream.append(v)
            i += run
        else:
            start = i
            while i < n and i - start < 64 and indices[i]:
                if i+2 < n and indices[i] == indices[i+1] == indices[i+2]:
                    break
                i += 1
            stream.append(128 + i - start - 1)
            stream.extend(indices[start:i])
    return stream


def sprite(img, limit):
    # Cluster in premultiplied space. Recover straight RGB from the original
    # alpha-weighted samples so transparent pixels never darken edge colors.
    pixels = img.convert("RGBA")
    premul = Image.frombytes("RGBA", img.size, pixels.convert("RGBa").tobytes())
    bins = premul.quantize(limit, Image.Quantize.FASTOCTREE, dither=0)
    groups = {}
    indices = []
    for k, (r, g, b, a) in zip(bins.get_flattened_data(), pixels.get_flattened_data()):
        if not a:
            indices.append(0)
            continue
        group = groups.setdefault(k, [len(groups)+1, 0, 0, 0, 0, 0])
        indices.append(group[0])
        for c, value in enumerate((r*a, g*a, b*a, a, 1), 1):
            group[c] += value
    palette = []
    for _, rr, gg, bb, total, count in groups.values():
        r, g, b = (round(c/total) for c in (rr, gg, bb))
        rgb = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
        palette.append(f"{{0x{rgb:04X}U,{round(total/count)}U}}")
    return palette, encode(indices)


def table(name, data, kind="std::uint8_t", stride=512):
    kind = f"std::array<{kind}, {len(data)}U> {name}"
    # Parse large initializers only in their owning renderer translation unit.
    flag = "GBX_DEFINE_E72_ICONS" if name.startswith("kE72Icon") else "GBX_DEFINE_E72_FONTS"
    rows = ["// clang-format off", f"extern constinit const {kind};",
            f"#ifdef {flag}", f"constinit const {kind}{{{{"]
    for start in range(0, len(data), stride):
        rows.append("    " + ",".join(map(str, data[start:start+stride])) + ",")
    return "\n".join(rows + ["}};", "#endif", "// clang-format on", ""])


def record(*fields):
    return "{" + ",".join(map(str, fields)) + "}"


def icons(tmp_dir, ids):
    palette, stream, entries = [], bytearray(), []
    for name in ids:
        slices = []
        for size, colors in zip(SIZES, (48, 40, 32, 28, 32)):
            if ((size == 22 and name != "voicemail_pill") or
                (size == 44 and name in ("swirl_badge","voicemail_pill","wifi_off","chat_icon","search_glass"))):
                slices.append(record(0, 0, size, 0, 0))
                continue
            with Image.open(tmp_dir / f"{name}_{size}.png") as image:
                pal, blob = sprite(image, colors)
            if not pal:
                raise ValueError(f"Empty sprite: {name} at {size}px")
            slices.append(record(len(palette), len(pal), size, len(stream), len(blob)))
            palette.extend(pal)
            stream.extend(blob)
        entries.append(record(*slices))
    enum_ids = [s.title().replace("_","") for s in ids]
    for index, name in enumerate(enum_ids):
        assert f"{name} = {index}U," in ICON_HEADER
    text = ICON_HEADER + table("kE72IconPalette", palette, "E72PaletteColor", 48)
    text += table("kE72IconRle", stream) + table("kE72Icons", entries, "E72IconRecord", 1)
    return text, len(palette)*4 + len(stream) + 12*len(SIZES)*len(entries)


def fonts():
    charset = sorted(set(range(32,127)) | set(range(0x410,0x450)) |
                     set(map(ord, "Ёё·•×°…↑↓→←±—–▸▾«»№©−")))
    regular = "DejaVuSansCondensed"
    light = "DejaVuSans-ExtraLight"
    faces = [(regular,16), (regular,17), (regular,16), (regular,14), (regular,14),
             (regular+"-Bold",14), (regular,13), ("DejaVuSansMono",14), (light,16), (light,16)]
    pixels, glyphs, metadata = bytearray(), [], []
    offsets = {}
    fallback = ImageFont.truetype(FONTS / (regular+".ttf"), 16)
    # Optical tracking for the compact E72 roles. Keep native outlines and heights.
    tracking = (0.95, 1, 0.85, 1, 0.89, 0.88, 1, 1, 0.86, 0.90)
    for (face, size), ratio in zip(faces, tracking, strict=True):
        font = ImageFont.truetype(FONTS / (face+".ttf"), size)
        asc, desc = font.getmetrics()
        cap = -font.getbbox("H", anchor="ls")[1]
        metadata.append(record(asc+desc, asc, cap, 0, len(glyphs), len(charset)))
        for cp in charset:
            ch = chr(cp)
            ft = fallback if face == light and ch in "•▸▾" else font
            x, y, right, bottom = ft.getbbox(ch, anchor="ls")
            advance = max(1, round(ft.getlength(ch) * ratio))
            canvas = Image.new("L", (right-x, bottom-y))
            ImageDraw.Draw(canvas).text((-x, -y), ch, font=ft, anchor="ls", fill=255)
            box = canvas.getbbox() or (0,0,0,0)
            crop = canvas.crop(box)
            q = [(v+8)//17 for v in crop.get_flattened_data()] + [0]
            blob = bytes(q[i] | q[i+1] << 4 for i in range(0,len(q)-1,2))
            if blob not in offsets:
                offsets[blob] = len(pixels)
                pixels.extend(blob)
            bearing = x + box[0]
            if ratio < 1 and crop.width:
                advance = max(advance, crop.width - 1)
                bearing = min(bearing, max(0, advance - crop.width))
            glyphs.append(record(cp, bearing, y+box[1], *crop.size, advance, 0, offsets[blob]))
    text = FONT_HEADER + table("kE72FontPixels", pixels)
    text += table("kE72Glyphs", glyphs, "E72Glyph", 16)
    text += table("kE72Fonts", metadata, "E72FontMeta", 1)
    return text, len(pixels) + len(glyphs)*12 + len(metadata)*8


ICON_HEADER = """/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   E72IconsData.hpp
 * Frozen pre-rasterised monochrome and RGB565 UI icon tables (generated asset).
 */
#pragma once

#include <array>
#include <cstdint>

// Generated by scripts/bake_e72_assets.py from design/mockups.html.
// Byte-exact RGBA palette + RLE sprites (44/32/24/22/16 px). Do NOT edit manually.

namespace gbx::api::graphics::e72
{

enum class E72IconId : std::uint8_t
{
    Calendar = 0U,
    Contacts = 1U,
    Log = 2U,
    Mesh = 3U,
    Internet = 4U,
    Telegram = 5U,
    Messaging = 6U,
    Media = 7U,
    Store = 8U,
    Aichat = 9U,
    Office = 10U,
    Email = 11U,
    ControlPanel = 12U,
    Help = 13U,
    Terminal = 14U,
    Games = 15U,
    Files = 16U,
    Notes = 17U,
    Reader = 18U,
    Rss = 19U,
    Security = 20U,
    Profiles = 21U,
    Clock = 22U,
    Maps = 23U,
    Music = 24U,
    SwirlBadge = 25U,
    VoicemailPill = 26U,
    WifiOff = 27U,
    ChatIcon = 28U,
    SearchGlass = 29U,
    Folder = 30U,
    Calc = 31U,
    Count = 32U,
};

struct E72PaletteColor
{
    std::uint16_t rgb565;
    std::uint8_t alpha;
};

struct E72SpriteSlice
{
    std::uint16_t paletteOffset;
    std::uint8_t paletteCount;
    std::uint8_t size;
    std::uint32_t dataOffset;
    std::uint16_t dataLength;
};

struct E72IconRecord
{
    E72SpriteSlice s44, s32, s24, s16, s22;
};

"""
FONT_HEADER = """/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   E72FontsData.hpp
 * Frozen pre-rasterised bitmap font glyph tables (generated asset data).
 */
#pragma once

#include <array>
#include <cstdint>

// Generated by scripts/bake_e72_assets.py (4-bit AA DejaVu Sans Condensed / ExtraLight / Mono).
// glyph.yOffset is relative to baseline (negative = above baseline). Do NOT edit manually.

namespace gbx::api::graphics::e72
{

enum class E72FontFace : std::uint8_t
{
    Title16 = 0U,
    Row17 = 1U,
    Soft16 = 2U,
    Time14 = 3U,
    Grid14 = 4U,
    Bold14 = 5U,
    Small13 = 6U,
    Mono14 = 7U,
    Standby16Light = 8U,
    Date16Light = 9U,
    Count = 10U,
};

struct E72Glyph
{
    std::uint16_t codepoint;
    std::int8_t xOffset;
    std::int8_t yOffset;
    std::uint8_t width;
    std::uint8_t height;
    std::uint8_t advance;
    std::uint8_t reserved;
    std::uint32_t dataOffset;
};

struct E72FontMeta
{
    std::uint8_t lineHeight;
    std::uint8_t ascent;
    std::uint8_t capHeight;
    std::uint8_t reserved;
    std::uint16_t firstGlyph;
    std::uint16_t glyphCount;
};

"""


def main():
    ids = json.loads((ROOT / "design/e72_theme_spec.json").read_text())["icons"]
    with tempfile.TemporaryDirectory(prefix="gbx_e72_") as folder:
        export_icons(Path(folder), ids, SIZES)
        sprites, icon_bytes = icons(Path(folder), ids)
    glyphs, font_bytes = fonts()
    total = icon_bytes + font_bytes + 120
    print(f"Fonts {font_bytes} B, icons {icon_bytes} B, total with themes {total} B")
    if total > 180 * 1024:
        raise SystemExit("E72 asset budget exceeded")
    for name, data in (("Icons", sprites), ("Fonts", glyphs)):
        (OUT_DIR / f"E72{name}Data.hpp").write_text(data+"} // namespace gbx::api::graphics::e72\n")


if __name__ == "__main__":
    main()
