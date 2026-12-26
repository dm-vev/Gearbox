/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiUserInterface
 * File:   UiFastRender.cpp
 *
 * Implementation of shift-based RGB565 blitting, external-buffer memcpy
 * wallpaper cache with Q16 LUT fallback, and dirty-rect region merging.
 */

#include "gbx/Api/UserInterface/UiFastRender.hpp"

#include <algorithm>
#include <cstring>

#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

namespace gbx::api::user_interface::tree
{
namespace
{

constexpr std::uint16_t PackRgb565(std::int32_t r, std::int32_t g, std::int32_t b) noexcept
{
    const auto cr = static_cast<std::uint16_t>(std::clamp<std::int32_t>(r, 0, 255));
    const auto cg = static_cast<std::uint16_t>(std::clamp<std::int32_t>(g, 0, 255));
    const auto cb = static_cast<std::uint16_t>(std::clamp<std::int32_t>(b, 0, 255));
    return static_cast<std::uint16_t>(((cr >> 3U) << 11U) | ((cg >> 2U) << 5U) | (cb >> 3U));
}

constexpr std::int32_t CornerInsetPx(std::int32_t row, std::int32_t h, std::int32_t radius) noexcept
{
    const std::int32_t dist =
        (radius <= 0) ? -1 : ((row < radius) ? (radius - 1 - row) : (row - (h - radius)));
    if (dist < 0)
    {
        return 0;
    }
    return (radius == 1) ? 1 : ((dist >= radius - 1) ? 2 : ((dist >= radius - 2) ? 1 : 0));
}

constexpr std::int64_t kDx = 222 - 64;
constexpr std::int64_t kDy = -43 - 274;
constexpr std::int64_t kLenSq = kDx * kDx + kDy * kDy;
constexpr std::int32_t kStepXQ16 = static_cast<std::int32_t>((kDx << 24) / kLenSq);
constexpr std::int32_t kStepYQ16 = static_cast<std::int32_t>((kDy * (1LL << 24)) / kLenSq);
constexpr std::int32_t kOriginTQ16 =
    static_cast<std::int32_t>((((-64 * kDx) + (-274 * kDy)) << 24) / kLenSq);

} // namespace

void FastFillRectAlpha(graphics::Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                       std::int32_t w, std::int32_t h, graphics::ColorRgb565 color,
                       std::uint8_t alpha) noexcept
{
    if (w <= 0 || h <= 0 || alpha == 0U)
    {
        return;
    }
    if (alpha >= 252U)
    {
        canvas.FillRect({static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                         static_cast<std::uint16_t>(w), static_cast<std::uint16_t>(h)},
                        color);
        return;
    }
    const auto clip = canvas.ClipRect();
    const std::int32_t x0 = std::max<std::int32_t>(x, clip.x);
    const std::int32_t y0 = std::max<std::int32_t>(y, clip.y);
    const std::int32_t x1 = std::min<std::int32_t>(x + w, clip.x + clip.width);
    const std::int32_t y1 = std::min<std::int32_t>(y + h, clip.y + clip.height);
    const std::uint16_t srcRaw = color.raw();
    for (std::int32_t py = y0; py < y1; ++py)
    {
        auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(py));
        for (std::int32_t px = x0; px < x1; ++px)
        {
            const auto idx = static_cast<std::size_t>(px);
            row[idx] = FastBlend565Raw(row[idx], srcRaw, alpha);
        }
    }
}

void FastFillRoundGradV(graphics::Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                        std::int32_t w, std::int32_t h, std::int32_t radius,
                        graphics::ColorRgb565 top, graphics::ColorRgb565 bottom,
                        std::uint8_t alpha) noexcept
{
    if (w <= 0 || h <= 0 || alpha == 0U)
    {
        return;
    }
    const std::int32_t denom = std::max<std::int32_t>(h - 1, 1);
    const std::uint32_t stepQ8 = (255U << 8U) / static_cast<std::uint32_t>(denom);
    std::uint32_t tQ8 = 0U;
    for (std::int32_t row = 0; row < h; ++row)
    {
        const auto t = static_cast<std::uint8_t>(std::min<std::uint32_t>(tQ8 >> 8U, 255U));
        const std::int32_t ins = CornerInsetPx(row, h, radius);
        FastFillRectAlpha(canvas, x + ins, y + row, w - 2 * ins, 1, FastBlend565(top, bottom, t),
                          alpha);
        tQ8 += stepQ8;
    }
}

WallpaperCache& WallpaperCache::Instance() noexcept
{
    static WallpaperCache instance{};
    return instance;
}

void WallpaperCache::AttachExternalBuffer(std::span<std::uint16_t> buffer320x240) noexcept
{
    m_externalBuffer = (buffer320x240.size() >= kPixelCount)
                           ? buffer320x240.subspan(0U, kPixelCount)
                           : std::span<std::uint16_t>{};
    m_bufferValid = false;
}

void WallpaperCache::DetachExternalBuffer() noexcept
{
    m_externalBuffer = {};
    m_bufferValid = false;
}

void WallpaperCache::Invalidate() noexcept
{
    m_lutValid = false;
    m_bufferValid = false;
}

void WallpaperCache::RebuildGradientLut(graphics::e72::E72ThemeId themeId) noexcept
{
    const auto& th = detail::PaletteFor(themeId);
    for (std::size_t t = 0U; t <= 256U; ++t)
    {
        const auto ti = static_cast<std::int32_t>(t);
        const std::int32_t k = (ti <= 184) ? ((ti * 256) / 184) : (((ti - 184) * 256) / 72);
        const std::uint8_t* a = (ti <= 184) ? th.baseRgb : th.metalRgb;
        const std::uint8_t* b = (ti <= 184) ? th.metalRgb : th.sheenRgb;
        m_gradientLut[t] =
            PackRgb565(a[0] + (((b[0] - a[0]) * k) >> 8), a[1] + (((b[1] - a[1]) * k) >> 8),
                       a[2] + (((b[2] - a[2]) * k) >> 8));
    }
    m_cachedTheme = themeId;
    m_lutValid = true;
}

void WallpaperCache::RenderRowFromLut(std::uint16_t* dstRow, std::int32_t y, std::int32_t x0,
                                      std::int32_t x1) const noexcept
{
    std::int32_t tQ16 = kOriginTQ16 + y * kStepYQ16 + x0 * kStepXQ16;
    for (std::int32_t x = x0; x < x1; ++x)
    {
        const std::int32_t idx =
            std::clamp<std::int32_t>((tQ16 >> 16) + (((x ^ y) & 3) - 1), 0, 256);
        dstRow[static_cast<std::size_t>(x)] = m_gradientLut[static_cast<std::size_t>(idx)];
        tQ16 += kStepXQ16;
    }
}

void WallpaperCache::EnsureThemeReady(graphics::e72::E72ThemeId themeId) noexcept
{
    if (!m_lutValid || m_cachedTheme != themeId)
    {
        RebuildGradientLut(themeId);
        m_bufferValid = false;
    }
    if (HasExternalBuffer() && !m_bufferValid)
    {
        for (std::int32_t y = 0; y < static_cast<std::int32_t>(kHeight); ++y)
        {
            RenderRowFromLut(m_externalBuffer.data() + static_cast<std::size_t>(y) * kWidth, y, 0,
                             static_cast<std::int32_t>(kWidth));
        }
        m_bufferValid = true;
        ++m_cacheRebuilds;
    }
}

void WallpaperCache::Blit(graphics::Rgb565Canvas& canvas, graphics::e72::E72ThemeId themeId,
                          const graphics::Rectangle& dirtyRect) noexcept
{
    EnsureThemeReady(themeId);
    const auto clip = canvas.ClipRect();
    const std::int32_t x0 = std::max<std::int32_t>({dirtyRect.x, clip.x, 0});
    const std::int32_t y0 = std::max<std::int32_t>({dirtyRect.y, clip.y, 0});
    const std::int32_t x1 = std::min<std::int32_t>(
        {dirtyRect.x + dirtyRect.width, clip.x + clip.width, canvas.Width()});
    const std::int32_t y1 = std::min<std::int32_t>(
        {dirtyRect.y + dirtyRect.height, clip.y + clip.height, canvas.Height()});
    if (x0 >= x1 || y0 >= y1)
    {
        return;
    }

    if (HasExternalBuffer() && m_bufferValid)
    {
        const std::size_t spanBytes = static_cast<std::size_t>(x1 - x0) * sizeof(std::uint16_t);
        for (std::int32_t y = y0; y < y1; ++y)
        {
            auto dst = canvas.MutableRowPixels(static_cast<std::uint16_t>(y));
            const std::uint16_t* src = m_externalBuffer.data() +
                                       static_cast<std::size_t>(y) * kWidth +
                                       static_cast<std::size_t>(x0);
            std::memcpy(dst.data() + static_cast<std::size_t>(x0), src, spanBytes);
        }
        ++m_cacheHits;
        return;
    }

    for (std::int32_t y = y0; y < y1; ++y)
    {
        auto dst = canvas.MutableRowPixels(static_cast<std::uint16_t>(y));
        RenderRowFromLut(dst.data(), y, x0, x1);
    }
}

void UiDirtyTracker::MarkFullScreen(std::uint16_t w, std::uint16_t h) noexcept
{
    m_rects[0U] = graphics::Rectangle{0, 0, w, h};
    m_count = 1U;
}

bool UiDirtyTracker::IntersectsOrTouches(const graphics::Rectangle& a,
                                         const graphics::Rectangle& b) noexcept
{
    const std::int32_t aRight = static_cast<std::int32_t>(a.x) + a.width;
    const std::int32_t aBottom = static_cast<std::int32_t>(a.y) + a.height;
    const std::int32_t bRight = static_cast<std::int32_t>(b.x) + b.width;
    const std::int32_t bBottom = static_cast<std::int32_t>(b.y) + b.height;
    return !(aRight < b.x || bRight < a.x || aBottom < b.y || bBottom < a.y);
}

graphics::Rectangle UiDirtyTracker::UnionRect(const graphics::Rectangle& a,
                                              const graphics::Rectangle& b) noexcept
{
    const std::int32_t x0 = std::min<std::int32_t>(a.x, b.x);
    const std::int32_t y0 = std::min<std::int32_t>(a.y, b.y);
    const std::int32_t x1 = std::max<std::int32_t>(static_cast<std::int32_t>(a.x) + a.width,
                                                   static_cast<std::int32_t>(b.x) + b.width);
    const std::int32_t y1 = std::max<std::int32_t>(static_cast<std::int32_t>(a.y) + a.height,
                                                   static_cast<std::int32_t>(b.y) + b.height);
    return graphics::Rectangle{static_cast<std::int16_t>(x0), static_cast<std::int16_t>(y0),
                               static_cast<std::uint16_t>(std::max<std::int32_t>(x1 - x0, 0)),
                               static_cast<std::uint16_t>(std::max<std::int32_t>(y1 - y0, 0))};
}

void UiDirtyTracker::MarkDirty(const graphics::Rectangle& rect) noexcept
{
    if (rect.width == 0U || rect.height == 0U)
    {
        return;
    }
    graphics::Rectangle merged = rect;
    std::size_t writeIdx = 0U;
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        if (IntersectsOrTouches(m_rects[i], merged))
        {
            merged = UnionRect(m_rects[i], merged);
        }
        else
        {
            m_rects[writeIdx++] = m_rects[i];
        }
    }
    m_count = writeIdx;
    if (m_count < kMaxRects)
    {
        m_rects[m_count++] = merged;
        return;
    }
    m_rects[0U] = UnionRect(BoundingRect(), merged);
    m_count = 1U;
}

graphics::Rectangle UiDirtyTracker::BoundingRect() const noexcept
{
    if (m_count == 0U)
    {
        return {};
    }
    graphics::Rectangle bounds = m_rects[0U];
    for (std::size_t i = 1U; i < m_count; ++i)
    {
        bounds = UnionRect(bounds, m_rects[i]);
    }
    return bounds;
}

} // namespace gbx::api::user_interface::tree
