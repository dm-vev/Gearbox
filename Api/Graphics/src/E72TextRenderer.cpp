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

#define GBX_DEFINE_E72_FONTS
#include "gbx/Api/Graphics/E72Renderer.hpp"
#undef GBX_DEFINE_E72_FONTS

#include <algorithm>
#include <array>

namespace gbx::api::graphics::e72
{
namespace
{

constexpr std::uint16_t kEllipsisCp = 0x2026U;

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
    const E72FontMeta& font = kE72Fonts[fontIdx];
    const std::size_t base = font.firstGlyph;
    const std::size_t end = base + font.glyphCount;
    if (cp >= 32U && cp <= 126U)
    {
        const std::size_t direct = base + static_cast<std::size_t>(cp - 32U);
        if (direct < end && kE72Glyphs[direct].codepoint == cp)
        {
            return &kE72Glyphs[direct];
        }
    }
    std::size_t lo = base;
    std::size_t hi = end;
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
    const std::size_t fallback = base + static_cast<std::size_t>('?' - 32U);
    return (fallback < end && kE72Glyphs[fallback].codepoint == '?') ? &kE72Glyphs[fallback]
                                                                     : nullptr;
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

// Masks are packed continuously, low nibble first, including across odd-width rows.
std::uint8_t Coverage(const E72Glyph& glyph, unsigned index, std::uint8_t alpha) noexcept
{
    const auto pair = kE72FontPixels[glyph.dataOffset + index / 2U];
    const unsigned level = (pair >> ((index & 1U) * 4U)) & 15U;
    return static_cast<std::uint8_t>((level * alpha + 7U) / 15U);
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
    for (int py = y0; py < y1; ++py)
    {
        auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(py));
        auto offset = static_cast<unsigned>((py - dstY) * glyph.width + x0 - dstX);
        for (int px = x0; px < x1; ++px)
        {
            const auto a = Coverage(glyph, offset++, alpha);
            if (a != 0)
            {
                auto& pixel = row[static_cast<std::size_t>(px)];
                pixel = a == 255 ? color.raw()
                                 : E72Renderer::Blend(E72Renderer::C565(pixel), color, a).raw();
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

void E72Renderer::DrawGridLabel(Rgb565Canvas& canvas, int cx, int baseline, std::string_view text,
                                ColorRgb565 color, E72FontFace face, int scaleQ8,
                                std::uint8_t alpha) noexcept
{
    const int width = MeasureText(text, face);
    if (width <= 0 || scaleQ8 <= 0 || alpha == 0U)
    {
        return;
    }
    if (width <= 76 && scaleQ8 == 256)
    {
        (void)DrawTextResolved(canvas, cx - width / 2, baseline, text, color, FontIndex(face), 76,
                               alpha, false);
        return;
    }
    const std::size_t fontIdx = FontIndex(face);
    const int span = (std::min(width, 76) * scaleQ8 + 128) / 256;
    const auto mapX = [=](int v) { return cx - span / 2 + (v * span + width / 2) / width; };
    const auto mapY = [=](int v) { return baseline + ((v * scaleQ8 + 128) >> 8); };
    int pen = 0;
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const auto* g = FindGlyph(fontIdx, DecodeUtf8(text, pos));
        if (g == nullptr)
        {
            continue;
        }
        const int x0 = mapX(pen + g->xOffset);
        const int x1 = mapX(pen + g->xOffset + g->width);
        const int y0 = mapY(g->yOffset);
        const int y1 = mapY(g->yOffset + g->height);
        const auto clip = canvas.ClipRect();
        for (int y = std::max<int>(y0, clip.top()); y < std::min<int>(y1, clip.bottom()); ++y)
        {
            const int sy = ((2 * (y - y0) + 1) * g->height) / (2 * (y1 - y0));
            auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(y));
            for (int x = std::max<int>(x0, clip.left()); x < std::min<int>(x1, clip.right()); ++x)
            {
                const int sx = ((2 * (x - x0) + 1) * g->width) / (2 * (x1 - x0));
                const auto a = Coverage(*g, static_cast<unsigned>(sy * g->width + sx), alpha);
                if (a != 0U)
                {
                    auto& pixel = row[static_cast<std::size_t>(x)];
                    pixel = a == 255U ? color.raw() : Blend(C565(pixel), color, a).raw();
                }
            }
        }
        pen += g->advance;
    }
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
