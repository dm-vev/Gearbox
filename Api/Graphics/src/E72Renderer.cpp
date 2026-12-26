/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   E72Renderer.cpp
 * Implementation of themed UI cards, chrome, dividers, and icon rendering.
 */
#include "gbx/Api/Graphics/E72Renderer.hpp"
#include <algorithm>
#include <array>
namespace gbx::api::graphics::e72
{
namespace
{
constexpr std::int32_t kMaxIconSide = 44;
using IconIndices = std::array<std::uint8_t, kMaxIconSide * kMaxIconSide>;
constexpr std::array<std::int16_t, 36U> kSinDeg10Q8{
    0,    44,   88,   128,  165,  196,  222,  241,  252,  256,  252,  241,
    222,  196,  165,  128,  88,   44,   0,    -44,  -88,  -128, -165, -196,
    -222, -241, -252, -256, -252, -241, -222, -196, -165, -128, -88,  -44,
};
[[nodiscard]] const E72SpriteSlice& SelectSlice(E72IconId id, E72IconSize sizeSlot) noexcept
{
    const auto idx = std::min<std::size_t>(static_cast<std::size_t>(id),
                                           static_cast<std::size_t>(E72IconId::Count) - 1U);
    const E72IconRecord& rec = kE72Icons[idx];
    const E72SpriteSlice& primary = (sizeSlot == E72IconSize::S44)   ? rec.s44
                                    : (sizeSlot == E72IconSize::S32) ? rec.s32
                                    : (sizeSlot == E72IconSize::S24) ? rec.s24
                                                                     : rec.s16;
    const E72SpriteSlice& fallback = (sizeSlot == E72IconSize::S32) ? rec.s16 : rec.s32;
    return (primary.dataLength > 0U) ? primary : fallback;
}
[[nodiscard]] std::int32_t CornerInset(std::int32_t row, std::int32_t h,
                                       std::int32_t radius) noexcept
{
    const std::int32_t dist =
        (radius <= 0) ? -1 : ((row < radius) ? (radius - 1 - row) : (row - (h - radius)));
    return (dist < 0)
               ? 0
               : ((radius == 1) ? 1 : ((dist >= radius - 1) ? 2 : ((dist >= radius - 2) ? 1 : 0)));
}

void DecodeSpriteIndices(const E72SpriteSlice& sl, IconIndices& out) noexcept
{
    const std::size_t total = static_cast<std::size_t>(sl.size) * static_cast<std::size_t>(sl.size);
    std::size_t px = 0U;
    std::size_t pos = sl.dataOffset;
    const std::size_t end = pos + sl.dataLength;
    while (pos < end && px < total)
    {
        const std::uint8_t cmd = kE72IconRle[pos++];
        const std::uint8_t type = cmd & 0xC0U;
        const std::size_t count = static_cast<std::size_t>(cmd & 0x3FU) + 1U;
        if (type == 0x00U || type == 0x40U)
        {
            const std::uint8_t val = (type == 0x40U && pos < end) ? kE72IconRle[pos++] : 0U;
            const std::size_t n = std::min(count, total - px);
            std::fill_n(out.data() + px, n, val);
            px += n;
        }
        else
        {
            const std::size_t n = std::min({count, total - px, end - pos});
            std::copy_n(kE72IconRle.data() + pos, n, out.data() + px);
            pos += n;
            px += n;
        }
    }
}

struct ClipRect
{
    std::int32_t x0;
    std::int32_t y0;
    std::int32_t x1;
    std::int32_t y1;
};

[[nodiscard]] ClipRect ClipToCanvas(const Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                    std::int32_t w, std::int32_t h) noexcept
{
    const auto clip = canvas.ClipRect();
    const std::int32_t clipX0 = std::max<std::int32_t>(clip.x, 0);
    const std::int32_t clipY0 = std::max<std::int32_t>(clip.y, 0);
    const std::int32_t clipX1 = std::min<std::int32_t>(clip.x + clip.width, canvas.Width());
    const std::int32_t clipY1 = std::min<std::int32_t>(clip.y + clip.height, canvas.Height());
    return {std::max(x, clipX0), std::max(y, clipY0), std::min(x + w, clipX1),
            std::min(y + h, clipY1)};
}

void WriteSpritePixel(std::uint16_t& dstPx, const E72SpriteSlice& sl, std::uint8_t pi,
                      std::uint8_t alpha) noexcept
{
    if (pi == 0U || pi > sl.paletteCount)
    {
        return;
    }
    const E72PaletteColor& pc = kE72IconPalette[sl.paletteOffset + pi - 1U];
    if (alpha == 255U && pc.alpha == 255U)
    {
        dstPx = pc.rgb565;
        return;
    }
    const std::uint8_t eff =
        (alpha == 255U)
            ? pc.alpha
            : static_cast<std::uint8_t>((static_cast<std::uint16_t>(pc.alpha) * alpha) / 255U);
    if (eff == 0U)
    {
        return;
    }
    dstPx = (eff >= 252U) ? pc.rgb565
                          : E72Renderer::Blend(ColorRgb565::from_raw(dstPx),
                                               E72Renderer::C565(pc.rgb565), eff)
                                .raw();
}
} // namespace

ColorRgb565 E72Renderer::Blend(ColorRgb565 dst, ColorRgb565 src, std::uint8_t alpha) noexcept
{
    if (alpha == 0U)
    {
        return dst;
    }
    if (alpha >= 252U)
    {
        return src;
    }
    const std::uint32_t a = (static_cast<std::uint32_t>(alpha) + 4U) >> 3U;
    const std::uint32_t inv = 32U - a;
    const std::uint32_t s = src.raw();
    const std::uint32_t d = dst.raw();
    const std::uint32_t rb = (((s & 0xF81FU) * a + (d & 0xF81FU) * inv) >> 5U) & 0xF81FU;
    const std::uint32_t g = (((s & 0x07E0U) * a + (d & 0x07E0U) * inv) >> 5U) & 0x07E0U;
    return ColorRgb565::from_raw(static_cast<std::uint16_t>(rb | g));
}

void E72Renderer::FillRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                           std::int32_t h, ColorRgb565 color) noexcept
{
    if (w <= 0 || h <= 0)
    {
        return;
    }
    canvas.FillRect({static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                     static_cast<std::uint16_t>(w), static_cast<std::uint16_t>(h)},
                    color);
}

void E72Renderer::FillRectAlpha(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                std::int32_t w, std::int32_t h, ColorRgb565 color,
                                std::uint8_t alpha) noexcept
{
    if (w <= 0 || h <= 0 || alpha == 0U)
    {
        return;
    }
    if (alpha == 255U)
    {
        FillRect(canvas, x, y, w, h, color);
        return;
    }
    const ClipRect r = ClipToCanvas(canvas, x, y, w, h);
    if (r.x0 >= r.x1 || r.y0 >= r.y1)
    {
        return;
    }
    for (std::int32_t py = r.y0; py < r.y1; ++py)
    {
        auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(py));
        for (std::int32_t px = r.x0; px < r.x1; ++px)
        {
            const auto idx = static_cast<std::size_t>(px);
            row[idx] = Blend(ColorRgb565::from_raw(row[idx]), color, alpha).raw();
        }
    }
}

void E72Renderer::FillRoundRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                std::int32_t w, std::int32_t h, std::int32_t radius,
                                ColorRgb565 color, std::uint8_t alpha) noexcept
{
    for (std::int32_t row = 0; row < h; ++row)
    {
        const std::int32_t ins = CornerInset(row, h, radius);
        FillRectAlpha(canvas, x + ins, y + row, w - 2 * ins, 1, color, alpha);
    }
}

void E72Renderer::StrokeRoundRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                  std::int32_t w, std::int32_t h, std::int32_t radius,
                                  ColorRgb565 color, std::uint8_t alpha) noexcept
{
    for (std::int32_t row = 0; row < h; ++row)
    {
        const std::int32_t ins = CornerInset(row, h, radius);
        if (row == 0 || row == (h - 1))
        {
            FillRectAlpha(canvas, x + ins, y + row, w - 2 * ins, 1, color, alpha);
        }
        else
        {
            FillRectAlpha(canvas, x + ins, y + row, 1, 1, color, alpha);
            FillRectAlpha(canvas, x + w - 1 - ins, y + row, 1, 1, color, alpha);
        }
    }
}

void E72Renderer::FillRoundGradV(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                 std::int32_t w, std::int32_t h, std::int32_t radius,
                                 ColorRgb565 top, ColorRgb565 bottom, std::uint8_t alpha) noexcept
{
    const std::int32_t denom = std::max<std::int32_t>(h - 1, 1);
    for (std::int32_t row = 0; row < h; ++row)
    {
        const std::uint8_t t = static_cast<std::uint8_t>((row * 255) / denom);
        const std::int32_t ins = CornerInset(row, h, radius);
        FillRectAlpha(canvas, x + ins, y + row, w - 2 * ins, 1, Blend(top, bottom, t), alpha);
    }
}

void E72Renderer::DrawLine(Rgb565Canvas& canvas, std::int32_t x0, std::int32_t y0, std::int32_t x1,
                           std::int32_t y1, ColorRgb565 color, std::int32_t thickness) noexcept
{
    const std::int32_t dx = x1 - x0;
    const std::int32_t dy = y1 - y0;
    const std::int32_t steps =
        std::max<std::int32_t>({(dx < 0) ? -dx : dx, (dy < 0) ? -dy : dy, 1});
    for (std::int32_t i = 0; i <= steps; ++i)
    {
        FillRect(canvas, x0 + (dx * i + steps / 2) / steps, y0 + (dy * i + steps / 2) / steps,
                 thickness, thickness, color);
    }
}

void E72Renderer::DrawIcon(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot, std::int32_t x,
                           std::int32_t y, std::uint8_t alpha) noexcept
{
    const E72SpriteSlice& sl = SelectSlice(id, sizeSlot);
    if (alpha == 0U || sl.size == 0U || sl.paletteCount == 0U || sl.dataLength == 0U)
    {
        return;
    }
    const ClipRect r = ClipToCanvas(canvas, x, y, sl.size, sl.size);
    if (r.x0 >= r.x1 || r.y0 >= r.y1)
    {
        return;
    }
    IconIndices indices{};
    DecodeSpriteIndices(sl, indices);
    for (std::int32_t py = r.y0; py < r.y1; ++py)
    {
        auto rowPx = canvas.MutableRowPixels(static_cast<std::uint16_t>(py));
        const std::size_t rowBase =
            static_cast<std::size_t>(py - y) * static_cast<std::size_t>(sl.size);
        for (std::int32_t px = r.x0; px < r.x1; ++px)
        {
            const std::uint8_t pi = indices[rowBase + static_cast<std::size_t>(px - x)];
            WriteSpritePixel(rowPx[static_cast<std::size_t>(px)], sl, pi, alpha);
        }
    }
}

void E72Renderer::DrawIconScaled(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot,
                                 std::int32_t cx, std::int32_t cy, std::uint16_t scaleQ8,
                                 std::uint8_t alpha) noexcept
{
    const E72SpriteSlice& sl = SelectSlice(id, sizeSlot);
    const std::int32_t dstSide = (static_cast<std::int32_t>(sl.size) * scaleQ8 + 128) >> 8;
    if (scaleQ8 == 0U || alpha == 0U || dstSide <= 1 || sl.paletteCount == 0U ||
        sl.dataLength == 0U)
    {
        return;
    }
    if (scaleQ8 == 256U)
    {
        DrawIcon(canvas, id, sizeSlot, cx - sl.size / 2, cy - sl.size / 2, alpha);
        return;
    }
    const std::int32_t ox = cx - dstSide / 2;
    const std::int32_t oy = cy - dstSide / 2;
    const ClipRect r = ClipToCanvas(canvas, ox, oy, dstSide, dstSide);
    if (r.x0 >= r.x1 || r.y0 >= r.y1)
    {
        return;
    }
    IconIndices indices{};
    DecodeSpriteIndices(sl, indices);
    for (std::int32_t py = r.y0; py < r.y1; ++py)
    {
        auto rowPx = canvas.MutableRowPixels(static_cast<std::uint16_t>(py));
        const std::size_t rowBase = static_cast<std::size_t>(((py - oy) * sl.size) / dstSide) *
                                    static_cast<std::size_t>(sl.size);
        for (std::int32_t px = r.x0; px < r.x1; ++px)
        {
            const std::uint8_t pi =
                indices[rowBase + static_cast<std::size_t>(((px - ox) * sl.size) / dstSide)];
            WriteSpritePixel(rowPx[static_cast<std::size_t>(px)], sl, pi, alpha);
        }
    }
}

void E72Renderer::DrawIconRotated(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot,
                                  std::int32_t cx, std::int32_t cy, std::uint16_t angleDeg,
                                  std::uint8_t alpha) noexcept
{
    const E72SpriteSlice& sl = SelectSlice(id, sizeSlot);
    if (sl.size == 0U || sl.paletteCount == 0U || sl.dataLength == 0U || alpha == 0U)
    {
        return;
    }
    const std::size_t step = (static_cast<std::size_t>(angleDeg) / 10U) % 36U;
    if (step == 0U)
    {
        DrawIcon(canvas, id, sizeSlot, cx - sl.size / 2, cy - sl.size / 2, alpha);
        return;
    }
    const std::int32_t half = sl.size / 2;
    const ClipRect r = ClipToCanvas(canvas, cx - half, cy - half, sl.size, sl.size);
    if (r.x0 >= r.x1 || r.y0 >= r.y1)
    {
        return;
    }
    IconIndices indices{};
    DecodeSpriteIndices(sl, indices);
    const std::int32_t s = kSinDeg10Q8[step];
    const std::int32_t c = kSinDeg10Q8[(step + 9U) % 36U];
    for (std::int32_t py = r.y0; py < r.y1; ++py)
    {
        auto rowPx = canvas.MutableRowPixels(static_cast<std::uint16_t>(py));
        const std::int32_t dy = py - cy;
        for (std::int32_t px = r.x0; px < r.x1; ++px)
        {
            const std::int32_t dx = px - cx;
            const std::int32_t sx = ((dx * c + dy * s + 128) >> 8) + half;
            const std::int32_t sy = ((-dx * s + dy * c + 128) >> 8) + half;
            if (sx < 0 || sy < 0 || sx >= sl.size || sy >= sl.size)
            {
                continue;
            }
            const std::uint8_t pi =
                indices[static_cast<std::size_t>(sy) * static_cast<std::size_t>(sl.size) +
                        static_cast<std::size_t>(sx)];
            WriteSpritePixel(rowPx[static_cast<std::size_t>(px)], sl, pi, alpha);
        }
    }
}
} // namespace gbx::api::graphics::e72
