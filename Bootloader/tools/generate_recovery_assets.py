#!/usr/bin/env python3
"""
Generate Bootloader/include/gbx/Bootloader/RecoveryAssets.hpp from Codex's
approved design/recovery/recovery_mockups.html and fastboot_mascot_128.png.

Reads design/recovery/ strictly read-only. Emits self-contained constexpr C++20
data tables (zero heap, zero external deps, zero *And* identifiers).
"""
from __future__ import annotations

import json
import pathlib
import re
import sys

try:
    from PIL import Image
except ImportError:
    print("ERROR: Pillow (PIL) is required to convert fastboot_mascot_128.png", file=sys.stderr)
    raise SystemExit(1)

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
MOCKUPS_HTML = ROOT / "design" / "recovery" / "recovery_mockups.html"
MASCOT_PNG = ROOT / "design" / "recovery" / "fastboot_mascot_128.png"
OUT_HPP = ROOT / "Bootloader" / "include" / "gbx" / "Bootloader" / "RecoveryAssets.hpp"

# Supported Unicode symbols mapped cleanly to ASCII-range indices or explicit table.
# Characters 0x20..0x7E are indexed directly; extra symbols live in kExtraGlyphs.
EXTRA_SYMBOLS = [
    ("\u00b7", "0x00B7U"),  # middle dot '·'
    ("\u2191", "0x2191U"),  # up arrow '↑'
    ("\u2193", "0x2193U"),  # down arrow '↓'
    ("\u2192", "0x2192U"),  # right arrow '→'
    ("\u2190", "0x2190U"),  # left arrow '←'
    ("\u2713", "0x2713U"),  # check mark '✓'
    ("\u00d7", "0x00D7U"),  # multiplication sign '×'
]


def rgb_to_rgb565(r: int, g: int, b: int) -> int:
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def extract_fonts(html: str) -> list[dict[str, list[int]]]:
    m = re.search(r"^const fonts=(\[.*\])\s*$", html, re.M)
    if not m:
        raise RuntimeError("Could not locate 'const fonts=[...]' in recovery_mockups.html")
    return json.loads(m.group(1))


def extract_icons(html: str) -> dict[str, list[int]]:
    def parse_array(name: str) -> list[int]:
        m = re.search(rf"const {name}=\[([^\]]+)\]", html)
        if not m:
            raise RuntimeError(f"Could not locate icon '{name}'")
        return [int(x.strip()) for x in m.group(1).split(",") if x.strip()]

    m_sym = re.search(r"const symbols=\[([\s\S]*?)\n\]", html)
    if not m_sym:
        raise RuntimeError("Could not locate 'const symbols=[...]'")
    raw_sym = m_sym.group(1).replace("\n", "")
    # Replace bare 'usb' identifier with parsed usb array
    usb = parse_array("usb")
    gear = parse_array("gear")
    arrow = parse_array("arrow")
    parts: list[list[int]] = []
    # Tokenize top-level arrays or 'usb'
    for tok in re.findall(r"\[[^\]]*\]|\busb\b", raw_sym):
        if tok == "usb":
            parts.append(usb)
        else:
            parts.append([int(x.strip()) for x in tok[1:-1].split(",") if x.strip()])
    if len(parts) != 10:
        raise RuntimeError(f"Expected 10 menu symbols, got {len(parts)}")

    return {
        "gear": gear,
        "usb": usb,
        "arrow": arrow,
        **{f"menu_{i}": parts[i] for i in range(10)},
    }


def extract_mascot() -> tuple[int, int, list[int]]:
    img = Image.open(MASCOT_PNG).convert("RGB")
    w, h = img.size
    if (w, h) != (128, 112):
        raise RuntimeError(f"Expected mascot 128x112, got {w}x{h}")
    pixels: list[int] = []
    for y in range(h):
        for x in range(w):
            r, g, b = img.getpixel((x, y))
            pixels.append(rgb_to_rgb565(r, g, b))
    return w, h, pixels


def emit_font(lines: list[str], font_idx: int, name: str, font_map: dict[str, list[int]]) -> None:
    ascii_entries: list[tuple[int, int, int, int, int]] = []
    row_pool: list[int] = []
    for code in range(0x20, 0x7F):
        ch = chr(code)
        g = font_map.get(ch, font_map[" "])
        adv, dx, dy = int(g[0]), int(g[1]), int(g[2])
        rows = [int(v) for v in g[3:]]
        offset = len(row_pool)
        row_pool.extend(rows)
        ascii_entries.append((adv, dx, dy, offset, len(rows)))

    extra_entries: list[tuple[str, int, int, int, int, int]] = []
    for ch, cp_lit in EXTRA_SYMBOLS:
        g = font_map.get(ch)
        if g is None:
            continue
        adv, dx, dy = int(g[0]), int(g[1]), int(g[2])
        rows = [int(v) for v in g[3:]]
        offset = len(row_pool)
        row_pool.extend(rows)
        extra_entries.append((cp_lit, adv, dx, dy, offset, len(rows)))

    lines.append(f"// Font {font_idx}: {name}")
    lines.append(f"inline constexpr std::array<std::uint16_t, {len(row_pool)}U> kFont{font_idx}Rows{{{{")
    for i in range(0, len(row_pool), 16):
        chunk = ", ".join(f"0x{v:04X}U" for v in row_pool[i : i + 16])
        lines.append(f"    {chunk},")
    lines.append("}};")
    lines.append(f"inline constexpr std::array<BitmapGlyph, 95U> kFont{font_idx}Ascii{{{{")
    for adv, dx, dy, off, cnt in ascii_entries:
        lines.append(f"    BitmapGlyph{{{adv}, {dx}, {dy}, {off}U, {cnt}U}},")
    lines.append("}};")
    lines.append(f"inline constexpr std::array<ExtraBitmapGlyph, {len(extra_entries)}U> kFont{font_idx}Extra{{{{")
    for cp_lit, adv, dx, dy, off, cnt in extra_entries:
        lines.append(f"    ExtraBitmapGlyph{{{cp_lit}, {{{adv}, {dx}, {dy}, {off}U, {cnt}U}}}},")
    lines.append("}};")
    lines.append("")


def emit_icon_rows(lines: list[str], var_name: str, rows: list[int]) -> None:
    vals = ", ".join(f"0x{v:04X}U" for v in rows)
    lines.append(f"inline constexpr std::array<std::uint16_t, {len(rows)}U> {var_name}{{{{{vals}}}}};")


def main() -> int:
    html = MOCKUPS_HTML.read_text(encoding="utf-8")
    fonts = extract_fonts(html)
    icons = extract_icons(html)
    mw, mh, mascot_pixels = extract_mascot()

    lines: list[str] = [
        "#pragma once",
        "",
        "// Auto-generated by Bootloader/tools/generate_recovery_assets.py",
        "// Sources: design/recovery/recovery_mockups.html & fastboot_mascot_128.png (read-only).",
        "// Bitmap fonts derived from DejaVu fonts (Bitstream Vera / public domain license).",
        "",
        "#include <array>",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace gbx::bootloader::assets {",
        "",
        "struct BitmapGlyph {",
        "  std::int8_t advance{0};",
        "  std::int8_t dx{0};",
        "  std::int8_t dy{0};",
        "  std::uint16_t row_offset{0U};",
        "  std::uint8_t row_count{0U};",
        "};",
        "",
        "struct ExtraBitmapGlyph {",
        "  std::uint32_t codepoint{0U};",
        "  BitmapGlyph glyph{};",
        "};",
        "",
        "struct BitmapFont {",
        "  const BitmapGlyph* ascii{nullptr};",
        "  const ExtraBitmapGlyph* extra{nullptr};",
        "  std::size_t extra_count{0U};",
        "  const std::uint16_t* rows{nullptr};",
        "};",
        "",
        "struct BitmapIcon {",
        "  const std::uint16_t* rows{nullptr};",
        "  std::uint8_t row_count{0U};",
        "};",
        "",
    ]

    emit_font(lines, 0, "Deck UI Regular 12", fonts[0])
    emit_font(lines, 1, "Deck UI Bold 12", fonts[1])
    emit_font(lines, 2, "Deck UI Mono 11", fonts[2])

    lines.append("inline constexpr std::array<BitmapFont, 3U> kRecoveryFonts{{")
    for i in range(3):
        lines.append(
            f"    BitmapFont{{kFont{i}Ascii.data(), kFont{i}Extra.data(), kFont{i}Extra.size(), kFont{i}Rows.data()}},"
        )
    lines.append("}};")
    lines.append("")

    emit_icon_rows(lines, "kIconGearRows", icons["gear"])
    emit_icon_rows(lines, "kIconUsbRows", icons["usb"])
    emit_icon_rows(lines, "kIconArrowRows", icons["arrow"])
    emit_icon_rows(lines, "kIconFastbootChevronRows", [24, 24, 12, 12, 6, 6, 3])
    for i in range(10):
        emit_icon_rows(lines, f"kIconMenu{i}Rows", icons[f"menu_{i}"])

    lines.append("")
    lines.append("inline constexpr BitmapIcon kIconGear{kIconGearRows.data(), static_cast<std::uint8_t>(kIconGearRows.size())};")
    lines.append("inline constexpr BitmapIcon kIconUsb{kIconUsbRows.data(), static_cast<std::uint8_t>(kIconUsbRows.size())};")
    lines.append("inline constexpr BitmapIcon kIconArrow{kIconArrowRows.data(), static_cast<std::uint8_t>(kIconArrowRows.size())};")
    lines.append("inline constexpr BitmapIcon kIconFastbootChevron{kIconFastbootChevronRows.data(), static_cast<std::uint8_t>(kIconFastbootChevronRows.size())};")
    lines.append("inline constexpr std::array<BitmapIcon, 10U> kMenuIcons{{")
    for i in range(10):
        lines.append(f"    BitmapIcon{{kIconMenu{i}Rows.data(), static_cast<std::uint8_t>(kIconMenu{i}Rows.size())}},")
    lines.append("}};")
    lines.append("")

    # 5x7 glyphs for "FASTBOOT" banner
    banner_glyphs = [
        ("F", [31, 1, 1, 15, 1, 1, 1]),
        ("A", [14, 17, 17, 31, 17, 17, 17]),
        ("S", [30, 1, 1, 14, 16, 16, 15]),
        ("T", [31, 4, 4, 4, 4, 4, 4]),
        ("B", [15, 17, 17, 15, 17, 17, 15]),
        ("O", [14, 17, 17, 17, 17, 17, 14]),
    ]
    lines.append("struct BannerGlyph5x7 {")
    lines.append("  char ch{0};")
    lines.append("  std::array<std::uint8_t, 7U> rows{};")
    lines.append("};")
    lines.append(f"inline constexpr std::array<BannerGlyph5x7, {len(banner_glyphs)}U> kFastbootBannerGlyphs{{{{")
    for ch, rows in banner_glyphs:
        vals = ", ".join(f"0x{v:02X}U" for v in rows)
        lines.append(f"    BannerGlyph5x7{{'{ch}', {{{{{vals}}}}}}},")
    lines.append("}};")
    lines.append("")

    lines.append(f"inline constexpr std::uint16_t kMascotWidth = {mw}U;")
    lines.append(f"inline constexpr std::uint16_t kMascotHeight = {mh}U;")
    lines.append(
        f"inline constexpr std::array<std::uint16_t, {len(mascot_pixels)}U> kFastbootMascotRgb565{{{{"
    )
    for i in range(0, len(mascot_pixels), 16):
        chunk = ", ".join(f"0x{v:04X}U" for v in mascot_pixels[i : i + 16])
        lines.append(f"    {chunk},")
    lines.append("}};")
    lines.append("")
    lines.append("}  // namespace gbx::bootloader::assets")
    lines.append("")

    OUT_HPP.parent.mkdir(parents=True, exist_ok=True)
    OUT_HPP.write_text("\n".join(lines), encoding="utf-8")
    print(f"Generated {OUT_HPP} ({OUT_HPP.stat().st_size} bytes, mascot {mw}x{mh})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
