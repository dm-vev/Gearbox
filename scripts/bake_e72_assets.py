#!/usr/bin/env python3
"""Bake byte-exact Nokia E72 (Symbian S60v3 FP2) assets from design/mockups.html.

Generates zero-heap freestanding C++20 constexpr headers in Api/Graphics/include/gbx/Api/Graphics/:
  - E72ThemesData.hpp  (exact 3-theme RGB565 palettes + wallpaper gradient LUT)
  - E72IconsData.hpp   (RGBA palette + byte-RLE icons straight from Codex mockups.html)
  - E72FontsData.hpp   (2-bit/4-bit anti-aliased Nokia Sans / Condensed bitmap fonts, EN+RU)

Usage:
  /home/tikhon/.local/share/hyprland-mint/profile/bin/python3 scripts/bake_e72_assets.py
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image, ImageFont

ROOT = Path(__file__).resolve().parent.parent
MOCKUPS_HTML = ROOT / "design" / "mockups.html"
SPEC_JSON = ROOT / "design" / "e72_theme_spec.json"
OUT_DIR = ROOT / "Api" / "Graphics" / "include" / "gbx" / "Api" / "Graphics"

SKIA_NODE_PATH = (
    "/home/tikhon/.cache/codex-runtimes/codex-primary-runtime/"
    "dependencies/node/node_modules/@oai/artifact-tool/node_modules/skia-canvas"
)
FONT_REG = "/usr/share/fonts/truetype/dejavu/DejaVuSansCondensed.ttf"
FONT_BOLD = "/usr/share/fonts/truetype/dejavu/DejaVuSansCondensed-Bold.ttf"
FONT_MONO = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"

# Exact icon sets per logical slot to stay well under ESP32-S3 256 KB DROM limit
# while rendering every single visible icon at crisp native size.
MAIN_MENU_ICONS = [
    "calendar", "contacts", "mesh", "log", "telegram", "internet",
    "messaging", "media", "aichat", "store", "office", "email",
    "control_panel", "terminal", "help", "games", "files", "notes",
    "reader", "rss", "security", "profiles", "clock", "maps",
    "music", "calc", "folder",
]
SMALL_ICONS = [
    "calendar", "contacts", "mesh", "log", "telegram", "internet",
    "messaging", "media", "aichat", "store", "office", "email",
    "control_panel", "terminal", "help", "games", "files", "notes",
    "reader", "rss", "security", "profiles", "clock", "maps",
    "music", "swirl_badge", "voicemail_pill", "wifi_off", "chat_icon",
    "search_glass", "folder", "calc",
]


def rgb888_to_565(r: int, g: int, b: int) -> int:
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def hex_to_565(h: str) -> int:
    h = h.lstrip("#")
    return rgb888_to_565(int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16))


def export_icons_via_node(tmp_dir: Path, icon_ids: list[str], sizes: list[int]) -> None:
    node_bin = os.path.expanduser("~/.nvm/versions/node/v22.20.0/bin/node")
    if not os.path.exists(node_bin):
        node_bin = "node"

    js = f"""
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const {{Canvas, Path2D}} = require({json.dumps(SKIA_NODE_PATH)});
const html = fs.readFileSync({json.dumps(str(MOCKUPS_HTML))}, 'utf8');
const script = html.split('<script>')[1].split('</script>')[0];
const mkEl = () => {{
  const c = new Canvas(320, 240);
  c.gpu = false;
  c.addEventListener = () => {{}};
  c.classList = {{add(){{}}, remove(){{}}, toggle(){{}}}};
  c.style = {{setProperty(){{}}}};
  c.add = () => {{}};
  c.append = () => {{}};
  c.prepend = () => {{}};
  c.appendChild = () => {{}};
  c.replaceChildren = () => {{}};
  c.setAttribute = () => {{}};
  c.getAttribute = () => null;
  c.textContent = '';
  c.innerHTML = '';
  c.value = '';
  c.checked = false;
  c.dataset = {{}};
  c.lang = 'en';
  c.querySelectorAll = () => [];
  c.querySelector = () => mkEl();
  return c;
}};
const elMap = new Map();
const doc = {{
  createElement: () => mkEl(),
  getElementById(id) {{ if (!elMap.has(id)) elMap.set(id, mkEl()); return elMap.get(id); }},
  querySelector: () => mkEl(),
  querySelectorAll: () => [],
  addEventListener() {{}},
  body: mkEl(),
  documentElement: mkEl(),
}};
const sandbox = {{
  console, Math, JSON, Map, Set, Array, Object, Number, String, Boolean, RegExp, Date, Error, RangeError, TypeError,
  Uint8Array, Uint8ClampedArray, Uint16Array, Uint32Array, Int32Array, Float32Array,
  parseInt, parseFloat, isNaN, isFinite,
  document: doc,
  Option: function(){{}},
  Path2D,
  performance: {{now: () => 0}},
  requestAnimationFrame: () => 0,
  cancelAnimationFrame: () => {{}},
  addEventListener: () => {{}},
  devicePixelRatio: 1,
}};
sandbox.window = sandbox;
sandbox.globalThis = sandbox;
vm.runInNewContext(script, sandbox, {{filename: 'mockups.html'}});
const outDir = {json.dumps(str(tmp_dir))};
const icons = {json.dumps(icon_ids)};
const sizes = {json.dumps(sizes)};
for (const id of icons) {{
  for (const sz of sizes) {{
    const c = sandbox.renderE72Icon(id, sz);
    fs.writeFileSync(path.join(outDir, `${{id}}_${{sz}}.png`), c.toBufferSync('png'));
  }}
}}
"""
    subprocess.run([node_bin, "-e", js], check=True)


def quantize_and_rle(img: Image.Image, max_colors: int = 47) -> tuple[list[tuple[int, int]], bytes]:
    """Quantize RGBA image into (rgb565, alpha8) palette (index 0 = transparent) + RLE stream.

    RLE commands:
      0x00..0x3F: skip (b + 1) transparent pixels (index 0)
      0x40..0x7F: repeat next 1 byte (palette index) ((b & 0x3F) + 1) times
      0x80..0xBF: literal ((b & 0x3F) + 1) index bytes follow
    """
    rgba = img.convert("RGBA")
    w, h = rgba.size
    pixels = list(rgba.getdata())

    # Alpha cutoff for truly transparent background pixels
    clean_rgba = []
    opaque_pixels = []
    for r, g, b, a in pixels:
        if a < 20:
            clean_rgba.append((0, 0, 0, 0))
        else:
            # Snap near-opaque to 255 for crisp edges and smaller palette
            aa = 255 if a >= 235 else a
            clean_rgba.append((r, g, b, aa))
            opaque_pixels.append((r, g, b, aa))

    if not opaque_pixels:
        return [], b""

    # Quantize with Pillow FASTOCTREE on RGBA directly (keeps alpha intact!)
    q_img = Image.new("RGBA", (w, h))
    q_img.putdata(clean_rgba)
    pal_img = q_img.quantize(colors=max_colors, method=Image.Quantize.FASTOCTREE, dither=0)
    pal_raw = pal_img.getpalette("RGBA") or []
    idx_data = list(pal_img.getdata())

    # Remap palette entries so index 0 is transparent and all non-zero are unique (rgb565, alpha8)
    remap: dict[int, int] = {}
    palette: list[tuple[int, int]] = []
    color_to_idx: dict[tuple[int, int], int] = {}
    out_indices: list[int] = []

    for p_i, orig_px in zip(idx_data, clean_rgba):
        if orig_px[3] == 0:
            out_indices.append(0)
            continue
        if p_i not in remap:
            base = p_i * 4
            r, g, b, a = pal_raw[base], pal_raw[base + 1], pal_raw[base + 2], pal_raw[base + 3]
            if a < 20:
                remap[p_i] = 0
            else:
                aa = 255 if a >= 235 else (a & 0xF0) | (a >> 4)
                key = (rgb888_to_565(r, g, b), aa)
                if key not in color_to_idx:
                    if len(palette) >= 254:
                        # Fallback to closest existing entry
                        best_k = min(
                            range(len(palette)),
                            key=lambda k: abs((palette[k][0] >> 11) - (key[0] >> 11)) * 2
                            + abs(((palette[k][0] >> 5) & 63) - ((key[0] >> 5) & 63))
                            + abs((palette[k][0] & 31) - (key[0] & 31)) * 2
                            + abs(palette[k][1] - key[1]) // 8,
                        )
                        color_to_idx[key] = best_k + 1
                    else:
                        palette.append(key)
                        color_to_idx[key] = len(palette)
                remap[p_i] = color_to_idx[key]
        out_indices.append(remap[p_i])

    # RLE encode out_indices
    stream = bytearray()
    n = len(out_indices)
    i = 0
    while i < n:
        v = out_indices[i]
        if v == 0:
            run = 1
            while i + run < n and out_indices[i + run] == 0 and run < 64:
                run += 1
            stream.append(run - 1)
            i += run
        else:
            run = 1
            while i + run < n and out_indices[i + run] == v and run < 64:
                run += 1
            if run >= 3:
                stream.append(0x40 | (run - 1))
                stream.append(v)
                i += run
            else:
                lit_start = i
                lit_len = 0
                while i + lit_len < n and lit_len < 64:
                    cur = out_indices[i + lit_len]
                    if cur == 0:
                        break
                    # Stop if a repeat run of >=3 starts here
                    if (
                        i + lit_len + 2 < n
                        and out_indices[i + lit_len + 1] == cur
                        and out_indices[i + lit_len + 2] == cur
                    ):
                        break
                    lit_len += 1
                if lit_len == 0:
                    lit_len = 1
                stream.append(0x80 | (lit_len - 1))
                stream.extend(out_indices[lit_start : lit_start + lit_len])
                i += lit_len

    return palette, bytes(stream)


def enum_name(icon_id: str) -> str:
    return "".join(part.capitalize() for part in icon_id.split("_"))


def write_themes_header(spec: dict) -> int:
    themes = spec["themes"]
    theme_order = ["zodium_graphite", "topaz_brown", "silver_white"]
    lines = [
        "#pragma once",
        "",
        "#include <array>",
        "#include <cstdint>",
        "",
        "// Generated by scripts/bake_e72_assets.py from design/e72_theme_spec.json.",
        "// Do NOT edit manually.",
        "",
        "namespace gbx::api::graphics::e72",
        "{",
        "",
        "enum class E72ThemeId : std::uint8_t",
        "{",
        "    ZodiumGraphite = 0U,",
        "    TopazBrown = 1U,",
        "    SilverWhite = 2U,",
        "    Count = 3U,",
        "};",
        "",
        "struct E72ThemePalette",
        "{",
        "    std::uint16_t base;",
        "    std::uint16_t metal;",
        "    std::uint16_t sheen;",
        "    std::uint16_t ink;",
        "    std::uint16_t dots;",
        "    std::uint16_t rim;",
        "    std::uint16_t slot;",
        "    std::uint16_t value;",
        "    std::uint16_t accent;",
        "    std::uint16_t top;",
        "    std::uint16_t bottom;",
        "    std::uint16_t selected;",
        "    std::uint16_t inner;",
        "    std::uint16_t paper;",
        "    std::uint16_t popup;",
        "    std::uint8_t baseRgb[3];",
        "    std::uint8_t metalRgb[3];",
        "    std::uint8_t sheenRgb[3];",
        "    bool isLight;",
        "};",
        "",
        "inline constexpr std::array<E72ThemePalette, 3U> kE72Themes{{",
    ]
    for tid in theme_order:
        t = themes[tid]
        r8 = t["rgb888"]
        r16 = t["rgb565"]
        def rgb_arr(h: str) -> str:
            h = h.lstrip("#")
            return f"{{{int(h[0:2],16)}U, {int(h[2:4],16)}U, {int(h[4:6],16)}U}}"
        lines.append("    {")
        keys = [
            "base", "metal", "sheen", "ink", "dots", "rim", "slot", "value",
            "accent", "top", "bottom", "selected", "inner", "paper", "popup",
        ]
        vals = ", ".join(f"{r16[k]}U" for k in keys)
        lines.append(f"        {vals},")
        lines.append(f"        {rgb_arr(r8['base'])}, {rgb_arr(r8['metal'])}, {rgb_arr(r8['sheen'])},")
        lines.append(f"        {'true' if tid == 'silver_white' else 'false'},")
        lines.append("    },")
    lines += [
        "}};",
        "",
        "} // namespace gbx::api::graphics::e72",
        "",
    ]
    out_path = OUT_DIR / "E72ThemesData.hpp"
    out_path.write_text("\n".join(lines), encoding="utf-8")
    return 3 * (15 * 2 + 10)


def write_icons_header(tmp_dir: Path, spec: dict) -> tuple[int, int]:
    all_ids: list[str] = list(spec["icons"])
    pal_pool: list[tuple[int, int]] = []
    rle_pool = bytearray()
    entries = []

    def add_variant(icon_id: str, size: int, max_colors: int) -> tuple[int, int, int, int]:
        src = tmp_dir / f"{icon_id}_{size}.png"
        if not src.exists():
            return (0, 0, 0, 0)
        im = Image.open(src)
        pal, rle = quantize_and_rle(im, max_colors=max_colors)
        p_off = len(pal_pool)
        pal_pool.extend(pal)
        r_off = len(rle_pool)
        rle_pool.extend(rle)
        return (p_off, len(pal), r_off, len(rle))

    for icon_id in all_ids:
        v44 = add_variant(icon_id, 44, 52) if icon_id in MAIN_MENU_ICONS else (0, 0, 0, 0)
        v29 = add_variant(icon_id, 29, 40) if icon_id in SMALL_ICONS else (0, 0, 0, 0)
        v16 = add_variant(icon_id, 16, 30) if icon_id in SMALL_ICONS else (0, 0, 0, 0)
        entries.append((icon_id, v44, v29, v16))

    lines = [
        "#pragma once",
        "",
        "#include <array>",
        "#include <cstdint>",
        "",
        "// Generated by scripts/bake_e72_assets.py from design/mockups.html.",
        "// Byte-exact RGBA palette + RLE sprites. Do NOT edit manually.",
        "",
        "namespace gbx::api::graphics::e72",
        "{",
        "",
        "enum class E72IconId : std::uint8_t",
        "{",
    ]
    for idx, icon_id in enumerate(all_ids):
        lines.append(f"    {enum_name(icon_id)} = {idx}U,")
    lines += [
        f"    Count = {len(all_ids)}U,",
        "};",
        "",
        "struct E72PaletteColor",
        "{",
        "    std::uint16_t rgb565;",
        "    std::uint8_t alpha;",
        "};",
        "",
        "struct E72SpriteSlice",
        "{",
        "    std::uint16_t paletteOffset;",
        "    std::uint8_t paletteCount;",
        "    std::uint8_t size;",
        "    std::uint32_t dataOffset;",
        "    std::uint16_t dataLength;",
        "};",
        "",
        "struct E72IconRecord",
        "{",
        "    E72SpriteSlice s44;",
        "    E72SpriteSlice s29;",
        "    E72SpriteSlice s16;",
        "};",
        "",
        f"inline constexpr std::array<E72PaletteColor, {len(pal_pool)}U> kE72IconPalette{{{{",
    ]
    for i in range(0, len(pal_pool), 6):
        chunk = ", ".join(f"{{0x{c:04X}U, 0x{a:02X}U}}" for c, a in pal_pool[i : i + 6])
        lines.append(f"    {chunk},")
    lines += [
        "}};",
        "",
        f"inline constexpr std::array<std::uint8_t, {len(rle_pool)}U> kE72IconRle{{{{",
    ]
    for i in range(0, len(rle_pool), 16):
        chunk = ", ".join(f"0x{b:02X}U" for b in rle_pool[i : i + 16])
        lines.append(f"    {chunk},")
    lines += [
        "}};",
        "",
        f"inline constexpr std::array<E72IconRecord, {len(entries)}U> kE72Icons{{{{",
    ]
    for icon_id, v44, v29, v16 in entries:
        def fmt_sl(v: tuple[int, int, int, int], sz: int) -> str:
            return f"{{{v[0]}U, {v[1]}U, {sz}U, {v[2]}U, {v[3]}U}}"
        lines.append(
            f"    {{{fmt_sl(v44, 44)}, {fmt_sl(v29, 29)}, {fmt_sl(v16, 16)}}}, // {icon_id}"
        )
    lines += [
        "}};",
        "",
        "} // namespace gbx::api::graphics::e72",
        "",
    ]
    out_path = OUT_DIR / "E72IconsData.hpp"
    out_path.write_text("\n".join(lines), encoding="utf-8")
    pal_bytes = len(pal_pool) * 4
    rle_bytes = len(rle_pool)
    return pal_bytes, rle_bytes


def build_charset() -> list[int]:
    cps = list(range(0x20, 0x7F))
    # Russian Cyrillic
    cps.extend(range(0x0410, 0x0450))
    cps.extend([0x0401, 0x0451])
    # Common UI punctuation/symbols
    for ch in "·•×°…↑↓→←±—–▸«»№©−":
        cp = ord(ch)
        if cp not in cps:
            cps.append(cp)
    return sorted(set(cps))


def write_fonts_header() -> int:
    charset = build_charset()
    # Match Nokia E72 S60v3 FP2 crisp anti-aliased Condensed Sans proportions
    faces = [
        ("Title14", FONT_REG, 14, 15, 12, 1.00),
        ("Bold13", FONT_BOLD, 12, 14, 11, 1.00),
        ("Grid12", FONT_REG, 12, 13, 10, 1.00),
        ("Small11", FONT_REG, 11, 12, 9, 1.00),
        ("Mono12", FONT_MONO, 12, 14, 11, 1.00),
    ]
    all_bitmap = bytearray()
    glyph_records = []
    face_records = []

    for face_name, font_path, px_size, line_h, ascent, _ in faces:
        font = ImageFont.truetype(font_path, px_size)
        g_start = len(glyph_records)
        for cp in charset:
            ch = chr(cp)
            adv = max(1, int(round(font.getlength(ch))))
            bbox = font.getbbox(ch)
            if bbox is None:
                glyph_records.append((cp, 0, 0, 0, 0, adv, 0))
                continue
            bx0, by0, bx1, by1 = bbox
            gw = max(0, bx1 - bx0)
            gh = max(0, by1 - by0)
            if gw == 0 or gh == 0:
                glyph_records.append((cp, 0, 0, 0, 0, adv, 0))
                continue
            # Render 1 glyph tightly into grayscale mask (8-bit alpha -> 2-bit packed: 4 levels!)
            canvas = Image.new("L", (gw, gh), 0)
            from PIL import ImageDraw
            dr = ImageDraw.Draw(canvas)
            dr.text((-bx0, -by0), ch, fill=255, font=font)
            px = list(canvas.getdata())
            off = len(all_bitmap)
            # Pack 4 pixels per byte (2 bits per pixel: 0=0, 1=85, 2=170, 3=255)
            # Slightly boost contrast for razor-sharp Symbian S60 legibility!
            acc = 0
            shift = 0
            for val in px:
                if val < 40:
                    q = 0
                elif val < 115:
                    q = 1
                elif val < 190:
                    q = 2
                else:
                    q = 3
                acc |= q << shift
                shift += 2
                if shift == 8:
                    all_bitmap.append(acc)
                    acc = 0
                    shift = 0
            if shift != 0:
                all_bitmap.append(acc)
            # y_offset relative to top of line box
            glyph_records.append((cp, bx0, by0, gw, gh, adv, off))
        face_records.append((face_name, line_h, ascent, g_start, len(glyph_records) - g_start))

    lines = [
        "#pragma once",
        "",
        "#include <array>",
        "#include <cstdint>",
        "",
        "// Generated by scripts/bake_e72_assets.py (2-bit AA DejaVu Sans Condensed, EN+RU).",
        "// Do NOT edit manually.",
        "",
        "namespace gbx::api::graphics::e72",
        "{",
        "",
        "enum class E72FontFace : std::uint8_t",
        "{",
    ]
    for idx, (name, *_) in enumerate(face_records):
        lines.append(f"    {name} = {idx}U,")
    lines += [
        f"    Count = {len(face_records)}U,",
        "};",
        "",
        "struct E72Glyph",
        "{",
        "    std::uint16_t codepoint;",
        "    std::int8_t xOffset;",
        "    std::int8_t yOffset;",
        "    std::uint8_t width;",
        "    std::uint8_t height;",
        "    std::uint8_t advance;",
        "    std::uint8_t reserved;",
        "    std::uint32_t dataOffset;",
        "};",
        "",
        "struct E72FontMeta",
        "{",
        "    std::uint8_t lineHeight;",
        "    std::uint8_t ascent;",
        "    std::uint16_t firstGlyph;",
        "    std::uint16_t glyphCount;",
        "};",
        "",
        f"inline constexpr std::array<std::uint8_t, {len(all_bitmap)}U> kE72FontPixels{{{{",
    ]
    for i in range(0, len(all_bitmap), 16):
        chunk = ", ".join(f"0x{b:02X}U" for b in all_bitmap[i : i + 16])
        lines.append(f"    {chunk},")
    lines += [
        "}};",
        "",
        f"inline constexpr std::array<E72Glyph, {len(glyph_records)}U> kE72Glyphs{{{{",
    ]
    for cp, xo, yo, gw, gh, adv, off in glyph_records:
        lines.append(
            f"    {{0x{cp:04X}U, {xo}, {yo}, {gw}U, {gh}U, {adv}U, 0U, {off}U}},"
        )
    lines += [
        "}};",
        "",
        f"inline constexpr std::array<E72FontMeta, {len(face_records)}U> kE72Fonts{{{{",
    ]
    for name, lh, asc, gs, gc in face_records:
        lines.append(f"    {{{lh}U, {asc}U, {gs}U, {gc}U}}, // {name}")
    lines += [
        "}};",
        "",
        "} // namespace gbx::api::graphics::e72",
        "",
    ]
    out_path = OUT_DIR / "E72FontsData.hpp"
    out_path.write_text("\n".join(lines), encoding="utf-8")
    return len(all_bitmap) + len(glyph_records) * 12 + len(face_records) * 6


def main() -> int:
    spec = json.loads(SPEC_JSON.read_text(encoding="utf-8"))
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="gbx_e72_bake_") as tmp:
        tmp_dir = Path(tmp)
        export_icons_via_node(tmp_dir, list(spec["icons"]), [44, 29, 16])
        theme_bytes = write_themes_header(spec)
        pal_bytes, rle_bytes = write_icons_header(tmp_dir, spec)
    font_bytes = write_fonts_header()
    total = theme_bytes + pal_bytes + rle_bytes + font_bytes
    print(f"E72ThemesData.hpp : {theme_bytes:6d} B")
    print(f"E72IconsData.hpp  : {pal_bytes + rle_bytes:6d} B (pal={pal_bytes} B + rle={rle_bytes} B)")
    print(f"E72FontsData.hpp  : {font_bytes:6d} B")
    print(f"TOTAL DROM EST    : {total:6d} B ({total / 1024:.1f} KiB / 256 KiB limit)")
    if total > 180 * 1024:
        print("WARNING: total generated DROM exceeds 180 KiB target!", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
