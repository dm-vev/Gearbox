/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   E72TextRenderer.cpp
 *
 * Implementation of clipped bitmap text rendering, truncation, and alignment.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include "gbx/Api/Graphics/E72Renderer.hpp"

#include <algorithm>
#include <array>

namespace gbx::api::graphics::e72
{
namespace
{

constexpr std::uint16_t kEllipsisCp = 0x2026U;
constexpr std::uint16_t kMissingGlyphIndex = 0xFFFFU;

using AsciiFontLut = std::array<std::uint16_t, 128U>;
using AsciiLutTable = std::array<AsciiFontLut, kE72Fonts.size()>;

[[nodiscard]] consteval AsciiLutTable BuildAsciiGlyphLut() noexcept
{
    AsciiLutTable table{};
    for (std::size_t fi = 0U; fi < kE72Fonts.size(); ++fi)
    {
        table[fi].fill(kMissingGlyphIndex);
        const auto& font = kE72Fonts[fi];
        for (std::size_t g = 0U; g < font.glyphCount; ++g)
        {
            const std::size_t idx = static_cast<std::size_t>(font.firstGlyph) + g;
            const std::uint16_t cp = kE72Glyphs[idx].codepoint;
            if (cp < 128U)
            {
                table[fi][cp] = static_cast<std::uint16_t>(idx);
            }
        }
        const std::uint16_t fallbackIdx = table[fi][static_cast<std::size_t>('?')];
        if (fallbackIdx != kMissingGlyphIndex)
        {
            for (std::size_t cp = 0U; cp < 128U; ++cp)
            {
                if (table[fi][cp] == kMissingGlyphIndex)
                {
                    table[fi][cp] = fallbackIdx;
                }
            }
        }
    }
    return table;
}

constexpr AsciiLutTable kAsciiGlyphLut = BuildAsciiGlyphLut();

[[nodiscard]] std::size_t FontIndex(E72FontFace face) noexcept
{
    return std::min<std::size_t>(static_cast<std::size_t>(face), kE72Fonts.size() - 1U);
}

[[nodiscard]] const E72FontMeta& FontMeta(E72FontFace face) noexcept
{
    return kE72Fonts[FontIndex(face)];
}

[[nodiscard]] std::uint16_t DecodeUtf8(std::string_view text, std::size_t& pos) noexcept
{
    const auto b0 = static_cast<std::uint8_t>(text[pos++]);
    if (b0 < 0x80U)
    {
        return b0;
    }
    if ((b0 & 0xE0U) == 0xC0U && pos < text.size())
    {
        const auto b1 = static_cast<std::uint8_t>(text[pos++]);
        return static_cast<std::uint16_t>(((b0 & 0x1FU) << 6U) | (b1 & 0x3FU));
    }
    if ((b0 & 0xF0U) == 0xE0U && (pos + 1U) < text.size())
    {
        const auto b1 = static_cast<std::uint8_t>(text[pos++]);
        const auto b2 = static_cast<std::uint8_t>(text[pos++]);
        return static_cast<std::uint16_t>(((b0 & 0x0FU) << 12U) | ((b1 & 0x3FU) << 6U) |
                                          (b2 & 0x3FU));
    }
    if ((b0 & 0xF8U) == 0xF0U && (pos + 2U) < text.size())
    {
        pos += 3U;
    }
    return '?';
}

[[nodiscard]] const E72Glyph* FindGlyph(std::size_t fontIdx, std::uint16_t cp) noexcept
{
    if (cp < 128U)
    {
        const std::uint16_t idx = kAsciiGlyphLut[fontIdx][cp];
        return (idx != kMissingGlyphIndex) ? &kE72Glyphs[idx] : nullptr;
    }
    const E72FontMeta& font = kE72Fonts[fontIdx];
    std::size_t lo = font.firstGlyph;
    std::size_t hi = lo + font.glyphCount;
    while (lo < hi)
    {
        const std::size_t mid = lo + (hi - lo) / 2U;
        const std::uint16_t gcp = kE72Glyphs[mid].codepoint;
        if (gcp == cp)
        {
            return &kE72Glyphs[mid];
        }
        if (gcp < cp)
        {
            lo = mid + 1U;
        }
        else
        {
            hi = mid;
        }
    }
    const std::uint16_t fallbackIdx = kAsciiGlyphLut[fontIdx][static_cast<std::size_t>('?')];
    return (fallbackIdx != kMissingGlyphIndex) ? &kE72Glyphs[fallbackIdx] : nullptr;
}

[[nodiscard]] bool ExceedsWidth(std::string_view utf8, std::size_t fontIdx,
                                std::int32_t maxWidth) noexcept
{
    std::int32_t width = 0;
    std::size_t pos = 0U;
    while (pos < utf8.size())
    {
        if (const auto* g = FindGlyph(fontIdx, DecodeUtf8(utf8, pos)); g != nullptr)
        {
            width += g->advance;
            if (width > maxWidth)
            {
                return true;
            }
        }
    }
    return false;
}

void DrawGlyphMask(Rgb565Canvas& canvas, std::int32_t dstX, std::int32_t dstY,
                   const E72Glyph& glyph, ColorRgb565 color, std::uint8_t alpha) noexcept
{
    if (alpha == 0U || glyph.width == 0U || glyph.height == 0U)
    {
        return;
    }
    const auto clip = canvas.ClipRect();
    const std::int32_t clipX0 = std::max<std::int32_t>(clip.x, 0);
    const std::int32_t clipY0 = std::max<std::int32_t>(clip.y, 0);
    const std::int32_t clipX1 = std::min<std::int32_t>(clip.x + clip.width, canvas.Width());
    const std::int32_t clipY1 = std::min<std::int32_t>(clip.y + clip.height, canvas.Height());
    const std::int32_t x0 = std::max<std::int32_t>(dstX, clipX0);
    const std::int32_t y0 = std::max<std::int32_t>(dstY, clipY0);
    const std::int32_t x1 = std::min<std::int32_t>(dstX + glyph.width, clipX1);
    const std::int32_t y1 = std::min<std::int32_t>(dstY + glyph.height, clipY1);
    if (x0 >= x1 || y0 >= y1)
    {
        return;
    }
    const std::array<std::uint8_t, 4U> effAlpha{
        0U,
        static_cast<std::uint8_t>((85U * static_cast<std::uint32_t>(alpha)) / 255U),
        static_cast<std::uint8_t>((170U * static_cast<std::uint32_t>(alpha)) / 255U),
        alpha,
    };
    const std::uint16_t rawColor = color.raw();
    const std::uint32_t colSkipBits = static_cast<std::uint32_t>(x0 - dstX) * 2U;
    for (std::int32_t py = y0; py < y1; ++py)
    {
        auto rowPx = canvas.MutableRowPixels(static_cast<std::uint16_t>(py));
        const std::int32_t row = py - dstY;
        const std::uint32_t rowBitPos = static_cast<std::uint32_t>(row * glyph.width) * 2U;
        std::uint32_t bitPos = rowBitPos + colSkipBits;
        for (std::int32_t px = x0; px < x1; ++px)
        {
            const std::uint8_t byteVal = kE72FontPixels[glyph.dataOffset + (bitPos >> 3U)];
            const std::uint8_t q = (byteVal >> (bitPos & 6U)) & 0x03U;
            bitPos += 2U;
            if (q != 0U)
            {
                const std::uint8_t eff = effAlpha[q];
                const auto idx = static_cast<std::size_t>(px);
                if (eff == 255U)
                {
                    rowPx[idx] = rawColor;
                }
                else if (eff != 0U)
                {
                    rowPx[idx] =
                        E72Renderer::Blend(ColorRgb565::from_raw(rowPx[idx]), color, eff).raw();
                }
            }
        }
    }
}

std::int32_t DrawTextResolved(Rgb565Canvas& canvas, std::int32_t x, std::int32_t baselineY,
                              std::string_view utf8, ColorRgb565 color, std::size_t fontIdx,
                              std::int32_t maxWidth, std::uint8_t alpha,
                              bool needsEllipsis) noexcept
{
    const auto* ell = needsEllipsis ? FindGlyph(fontIdx, kEllipsisCp) : nullptr;
    const std::int32_t ellW = (ell != nullptr) ? ell->advance : 6;
    std::int32_t curX = x;
    std::size_t pos = 0U;
    while (pos < utf8.size())
    {
        const auto* g = FindGlyph(fontIdx, DecodeUtf8(utf8, pos));
        if (g == nullptr)
        {
            continue;
        }
        if (needsEllipsis && (curX - x + g->advance + ellW) > maxWidth)
        {
            if (ell != nullptr)
            {
                DrawGlyphMask(canvas, curX + ell->xOffset, baselineY + ell->yOffset, *ell, color,
                              alpha);
                curX += ell->advance;
            }
            break;
        }
        // glyph.yOffset is baseline-relative (negative = above baseline).
        DrawGlyphMask(canvas, curX + g->xOffset, baselineY + g->yOffset, *g, color, alpha);
        curX += g->advance;
    }
    return curX - x;
}

} // namespace

std::int32_t E72Renderer::CapHeight(E72FontFace face) noexcept
{
    return FontMeta(face).capHeight;
}

std::int32_t E72Renderer::LineHeight(E72FontFace face) noexcept
{
    return FontMeta(face).lineHeight;
}

std::int32_t E72Renderer::MeasureText(std::string_view utf8, E72FontFace face) noexcept
{
    const std::size_t fontIdx = FontIndex(face);
    std::int32_t width = 0;
    std::size_t pos = 0U;
    while (pos < utf8.size())
    {
        if (const auto* g = FindGlyph(fontIdx, DecodeUtf8(utf8, pos)); g != nullptr)
        {
            width += g->advance;
        }
    }
    return width;
}

std::int32_t E72Renderer::DrawText(Rgb565Canvas& canvas, std::int32_t x, std::int32_t baselineY,
                                   std::string_view utf8, ColorRgb565 color, E72FontFace face,
                                   std::int32_t maxWidth, std::uint8_t alpha) noexcept
{
    const std::size_t fontIdx = FontIndex(face);
    const bool needsEllipsis = ExceedsWidth(utf8, fontIdx, maxWidth);
    return DrawTextResolved(canvas, x, baselineY, utf8, color, fontIdx, maxWidth, alpha,
                            needsEllipsis);
}

void E72Renderer::DrawTextCentered(Rgb565Canvas& canvas, std::int32_t centerX,
                                   std::int32_t baselineY, std::string_view utf8, ColorRgb565 color,
                                   E72FontFace face, std::int32_t maxWidth,
                                   std::uint8_t alpha) noexcept
{
    const std::size_t fontIdx = FontIndex(face);
    const std::int32_t measured = MeasureText(utf8, face);
    const bool needsEllipsis = measured > maxWidth;
    const std::int32_t w = needsEllipsis ? maxWidth : measured;
    static_cast<void>(DrawTextResolved(canvas, centerX - w / 2, baselineY, utf8, color, fontIdx,
                                       maxWidth, alpha, needsEllipsis));
}

void E72Renderer::DrawTextRight(Rgb565Canvas& canvas, std::int32_t rightX, std::int32_t baselineY,
                                std::string_view utf8, ColorRgb565 color, E72FontFace face,
                                std::int32_t maxWidth, std::uint8_t alpha) noexcept
{
    const std::size_t fontIdx = FontIndex(face);
    const std::int32_t measured = MeasureText(utf8, face);
    const bool needsEllipsis = measured > maxWidth;
    const std::int32_t w = needsEllipsis ? maxWidth : measured;
    static_cast<void>(DrawTextResolved(canvas, rightX - w, baselineY, utf8, color, fontIdx,
                                       maxWidth, alpha, needsEllipsis));
}

void E72Renderer::DrawTextVertCentered(Rgb565Canvas& canvas, std::int32_t anchorX,
                                       std::int32_t boxY, std::int32_t boxH, std::string_view utf8,
                                       ColorRgb565 color, E72FontFace face, std::int32_t maxWidth,
                                       E72TextAlign align, std::uint8_t alpha) noexcept
{
    const std::int32_t baselineY = boxY + (boxH + CapHeight(face)) / 2;
    if (align == E72TextAlign::Center)
    {
        DrawTextCentered(canvas, anchorX, baselineY, utf8, color, face, maxWidth, alpha);
    }
    else if (align == E72TextAlign::End)
    {
        DrawTextRight(canvas, anchorX, baselineY, utf8, color, face, maxWidth, alpha);
    }
    else
    {
        static_cast<void>(DrawText(canvas, anchorX, baselineY, utf8, color, face, maxWidth, alpha));
    }
}

} // namespace gbx::api::graphics::e72
