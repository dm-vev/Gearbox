/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   Rgb565Canvas.cpp
 *
 * Software RGB565 primitive rasteriser (rects, rounded boxes, lines, blits).
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include "gbx/Api/Graphics/Rgb565Canvas.hpp"

#include <cstddef>

#include "gbx/Foundation/Crc32.hpp"

namespace gbx::api::graphics
{

namespace
{

[[nodiscard]] std::uint32_t UpdateCrcRowLe(std::uint32_t state,
                                           std::span<const std::uint16_t> row) noexcept
{
    std::uint8_t buffer[64]{};
    std::size_t idx = 0U;
    for (const std::uint16_t px : row)
    {
        buffer[idx++] = static_cast<std::uint8_t>(px & 0xFFU);
        buffer[idx++] = static_cast<std::uint8_t>((px >> 8U) & 0xFFU);
        if (idx == sizeof(buffer))
        {
            state = foundation::Crc32::Update(state, std::span<const std::uint8_t>{buffer, idx});
            idx = 0U;
        }
    }
    if (idx > 0U)
    {
        state = foundation::Crc32::Update(state, std::span<const std::uint8_t>{buffer, idx});
    }
    return state;
}

} // namespace

Rgb565Canvas::Rgb565Canvas(std::span<std::uint16_t> pixels, std::uint16_t width,
                           std::uint16_t height, std::uint16_t stride) noexcept
    : m_pixels(pixels)
    , m_width(width)
    , m_height(height)
    , m_stride((stride == 0U) ? width : stride)
{
    if (m_width == 0U || m_height == 0U || m_stride < m_width)
    {
        m_valid = false;
        return;
    }
    const std::size_t needed =
        static_cast<std::size_t>(m_stride) * static_cast<std::size_t>(m_height - 1U) +
        static_cast<std::size_t>(m_width);
    if (m_pixels.size() < needed)
    {
        m_valid = false;
        return;
    }
    m_valid = true;
    m_clip = Bounds();
    m_dirty = Rectangle{};
}

void Rgb565Canvas::SetClipRect(const Rectangle& clip) noexcept
{
    if (!m_valid)
    {
        return;
    }
    m_clip = Bounds().intersection(clip);
}

void Rgb565Canvas::MarkDirty(const Rectangle& rect) noexcept
{
    if (!m_valid)
    {
        return;
    }
    const Rectangle clipped = Bounds().intersection(rect);
    if (!clipped.is_empty())
    {
        m_dirty = m_dirty.bounding_union(clipped);
    }
}

void Rgb565Canvas::SetPixel(std::int32_t x, std::int32_t y, ColorRgb565 color) noexcept
{
    if (!m_valid || x < m_clip.left() || x >= m_clip.right() || y < m_clip.top() ||
        y >= m_clip.bottom())
    {
        return;
    }
    PutClippedPixel(x, y, color.raw());
    MarkDirty(Rectangle::from_ltrb(x, y, x + 1, y + 1));
}

ColorRgb565 Rgb565Canvas::GetPixel(std::int32_t x, std::int32_t y) const noexcept
{
    if (!m_valid || x < 0 || y < 0 || x >= m_width || y >= m_height)
    {
        return colors::kBlack;
    }
    const std::size_t offset = static_cast<std::size_t>(y) * static_cast<std::size_t>(m_stride) +
                               static_cast<std::size_t>(x);
    return ColorRgb565::from_raw(m_pixels[offset]);
}

void Rgb565Canvas::DrawHLine(std::int32_t x, std::int32_t y, std::int32_t length,
                             ColorRgb565 color) noexcept
{
    if (length <= 0)
    {
        return;
    }
    FillRect(Rectangle::from_ltrb(x, y, x + length, y + 1), color);
}

void Rgb565Canvas::DrawVLine(std::int32_t x, std::int32_t y, std::int32_t length,
                             ColorRgb565 color) noexcept
{
    if (length <= 0)
    {
        return;
    }
    FillRect(Rectangle::from_ltrb(x, y, x + 1, y + length), color);
}

void Rgb565Canvas::FillRect(const Rectangle& rect, ColorRgb565 color) noexcept
{
    const Rectangle clipped = IntersectClip(rect);
    if (clipped.is_empty())
    {
        return;
    }
    const std::uint16_t rawColor = color.raw();
    for (std::int32_t y = clipped.top(); y < clipped.bottom(); ++y)
    {
        FillRowSpanUnchecked(clipped.left(), clipped.right(), y, rawColor);
    }
    MarkDirty(clipped);
}

void Rgb565Canvas::FillGradientV(const Rectangle& rect, ColorRgb565 topColor,
                                 ColorRgb565 bottomColor) noexcept
{
    const Rectangle clipped = IntersectClip(rect);
    if (clipped.is_empty())
    {
        return;
    }
    const std::int32_t totalH = static_cast<std::int32_t>(rect.height);
    for (std::int32_t y = clipped.top(); y < clipped.bottom(); ++y)
    {
        const std::int32_t relY = y - rect.top();
        std::uint8_t factor = 0U;
        if (totalH > 1)
        {
            const std::int32_t clamped = (relY < 0) ? 0 : ((relY >= totalH) ? totalH - 1 : relY);
            factor = static_cast<std::uint8_t>((clamped * 255) / (totalH - 1));
        }
        const ColorRgb565 rowColor = ColorRgb565::lerp(topColor, bottomColor, factor);
        FillRowSpanUnchecked(clipped.left(), clipped.right(), y, rowColor.raw());
    }
    MarkDirty(clipped);
}

void Rgb565Canvas::StrokeRect(const Rectangle& rect, ColorRgb565 color) noexcept
{
    if (!m_valid || rect.is_empty())
    {
        return;
    }
    DrawHLine(rect.left(), rect.top(), rect.width, color);
    if (rect.height > 1U)
    {
        DrawHLine(rect.left(), rect.bottom() - 1, rect.width, color);
    }
    if (rect.height > 2U)
    {
        DrawVLine(rect.left(), rect.top() + 1, rect.height - 2U, color);
        if (rect.width > 1U)
        {
            DrawVLine(rect.right() - 1, rect.top() + 1, rect.height - 2U, color);
        }
    }
}

void Rgb565Canvas::FillRoundedRect(const Rectangle& rect, ColorRgb565 color) noexcept
{
    if (!m_valid || rect.is_empty())
    {
        return;
    }
    if (rect.width < 4U || rect.height < 4U)
    {
        FillRect(rect, color);
        return;
    }
    DrawHLine(rect.left() + 1, rect.top(), rect.width - 2U, color);
    DrawHLine(rect.left() + 1, rect.bottom() - 1, rect.width - 2U, color);
    FillRect(Rectangle::from_ltrb(rect.left(), rect.top() + 1, rect.right(), rect.bottom() - 1),
             color);
}

void Rgb565Canvas::StrokeRoundedRect(const Rectangle& rect, ColorRgb565 color) noexcept
{
    if (!m_valid || rect.is_empty())
    {
        return;
    }
    if (rect.width < 4U || rect.height < 4U)
    {
        StrokeRect(rect, color);
        return;
    }
    const std::int32_t l = rect.left();
    const std::int32_t t = rect.top();
    const std::int32_t r = rect.right() - 1;
    const std::int32_t b = rect.bottom() - 1;
    DrawHLine(l + 1, t, rect.width - 2U, color);
    DrawHLine(l + 1, b, rect.width - 2U, color);
    DrawVLine(l, t + 1, rect.height - 2U, color);
    DrawVLine(r, t + 1, rect.height - 2U, color);
}

void Rgb565Canvas::BlitRegion(const Rgb565Canvas& src, const Rectangle& srcRect, std::int32_t dstX,
                              std::int32_t dstY) noexcept
{
    if (!m_valid || !src.IsValid() || srcRect.is_empty())
    {
        return;
    }
    const Rectangle validSrc = src.Bounds().intersection(srcRect);
    if (validSrc.is_empty())
    {
        return;
    }
    const std::int32_t offsetX = dstX - srcRect.left();
    const std::int32_t offsetY = dstY - srcRect.top();
    const Rectangle dstTarget =
        Rectangle::from_ltrb(validSrc.left() + offsetX, validSrc.top() + offsetY,
                             validSrc.right() + offsetX, validSrc.bottom() + offsetY);
    const Rectangle clippedDst = IntersectClip(dstTarget);
    if (clippedDst.is_empty())
    {
        return;
    }
    if (this == &src)
    {
        return;
    }
    const std::int32_t copySrcX = clippedDst.left() - offsetX;
    const std::int32_t copySrcY = clippedDst.top() - offsetY;
    for (std::int32_t row = 0; row < static_cast<std::int32_t>(clippedDst.height); ++row)
    {
        const auto srcRow = src.RowPixels(static_cast<std::uint16_t>(copySrcY + row));
        auto dstRow = MutableRowPixels(static_cast<std::uint16_t>(clippedDst.top() + row));
        for (std::int32_t col = 0; col < static_cast<std::int32_t>(clippedDst.width); ++col)
        {
            const auto dstCol =
                static_cast<std::size_t>(clippedDst.left()) + static_cast<std::size_t>(col);
            const auto srcCol = static_cast<std::size_t>(copySrcX) + static_cast<std::size_t>(col);
            dstRow[dstCol] = srcRow[srcCol];
        }
    }
    MarkDirty(clippedDst);
}

std::uint32_t Rgb565Canvas::ComputeRegionCrc32(const Rectangle& rect) const noexcept
{
    if (!m_valid)
    {
        return 0U;
    }
    const Rectangle clipped = Bounds().intersection(rect);
    if (clipped.is_empty())
    {
        return foundation::Crc32::Finalize(foundation::Crc32::kInitialSeed);
    }
    std::uint32_t state = foundation::Crc32::kInitialSeed;
    for (std::int32_t y = clipped.top(); y < clipped.bottom(); ++y)
    {
        const auto row = RowPixels(static_cast<std::uint16_t>(y));
        const auto slice = row.subspan(static_cast<std::size_t>(clipped.left()),
                                       static_cast<std::size_t>(clipped.width));
        state = UpdateCrcRowLe(state, slice);
    }
    return foundation::Crc32::Finalize(state);
}

std::span<const std::uint16_t> Rgb565Canvas::RowPixels(std::uint16_t y) const noexcept
{
    if (!m_valid || y >= m_height)
    {
        return {};
    }
    const std::size_t start = static_cast<std::size_t>(y) * static_cast<std::size_t>(m_stride);
    return m_pixels.subspan(start, m_width);
}

std::span<std::uint16_t> Rgb565Canvas::MutableRowPixels(std::uint16_t y) noexcept
{
    if (!m_valid || y >= m_height)
    {
        return {};
    }
    const std::size_t start = static_cast<std::size_t>(y) * static_cast<std::size_t>(m_stride);
    return m_pixels.subspan(start, m_width);
}

void Rgb565Canvas::FillRowSpanUnchecked(std::int32_t xStart, std::int32_t xEnd, std::int32_t y,
                                        std::uint16_t rawColor) noexcept
{
    if (xStart >= xEnd)
    {
        return;
    }
    auto row = MutableRowPixels(static_cast<std::uint16_t>(y));
    std::size_t x = static_cast<std::size_t>(xStart);
    const std::size_t end = static_cast<std::size_t>(xEnd);
    for (; (end - x) >= 4U; x += 4U)
    {
        row[x] = rawColor;
        row[x + 1U] = rawColor;
        row[x + 2U] = rawColor;
        row[x + 3U] = rawColor;
    }
    for (; x < end; ++x)
    {
        row[x] = rawColor;
    }
}

} // namespace gbx::api::graphics
