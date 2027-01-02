/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiUserInterface
 * File:   UiFastRender.cpp
 *
 * Implementation of fixed-point RGB565 blitting, external-buffer memcpy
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

// The 559 possible x-y phases of sin(2.6*(x-y)), computed once in Flash.
constexpr auto kBrush = []
{
    std::array<std::int16_t, 559> lut{};
    double sn = 0, cs = 1;
    for (int i = 0; i < 320; ++i)
    {
        const auto q = static_cast<std::int16_t>(sn * 10000 + (sn < 0 ? -.5 : .5));
        lut[239 + i] = q;
        if (i <= 239)
        {
            lut[239 - i] = static_cast<std::int16_t>(-q);
        }
        const double old = sn;
        sn = cs * 0.5155013718214642 - sn * 0.8568887533689473;
        cs = -cs * 0.8568887533689473 - old * 0.5155013718214642;
    }
    return lut;
}();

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
    graphics::e72::E72Renderer::FillRectAlpha(canvas, x, y, w, h, color, alpha);
}

void FastFillRoundGradV(graphics::Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                        std::int32_t w, std::int32_t h, std::int32_t radius,
                        graphics::ColorRgb565 top, graphics::ColorRgb565 bottom,
                        std::uint8_t alpha) noexcept
{
    graphics::e72::E72Renderer::FillRoundGradV(canvas, x, y, w, h, radius, top, bottom, alpha);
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
    // Keep interpolation weights until after grain is applied in RGB888.
    for (int i = 0; i <= 256; ++i)
    {
        m_gradientLut[i] = static_cast<std::uint16_t>(i <= 184 ? (i * 256 + 92) / 184
                                                               : ((i - 184) * 256 + 36) / 72);
    }
    m_cachedTheme = themeId;
    m_lutValid = true;
}

void WallpaperCache::RenderRowFromLut(std::uint16_t* dstRow, std::int32_t y, std::int32_t x0,
                                      std::int32_t x1) const noexcept
{
    const auto& th = detail::PaletteFor(m_cachedTheme);
    int t = kOriginTQ16 + y * kStepYQ16 + x0 * kStepXQ16 + (kStepXQ16 + kStepYQ16) / 2;
    for (int x = x0; x < x1; ++x, t += kStepXQ16)
    {
        const int index = std::clamp((t + 32768) >> 16, 0, 256);
        const int k = m_gradientLut[index];
        const auto* a = index <= 184 ? th.baseRgb : th.metalRgb;
        const auto* b = index <= 184 ? th.metalRgb : th.sheenRgb;
        const int d = 4200 * ((43 * x + 37 * y + 3 * x * y) % 11 - 5) + kBrush[239 + x - y];
        const int grain = (d + (d < 0 ? -5000 : 5000)) / 10000;
        const auto channel = [&](int c)
        { return ((a[c] * (256 - k) + b[c] * k + 128) >> 8) + grain; };
        dstRow[x] = PackRgb565(channel(0), channel(1), channel(2));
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
        {dirtyRect.x + dirtyRect.width, clip.x + clip.width, canvas.Width(), kWidth});
    const std::int32_t y1 = std::min<std::int32_t>(
        {dirtyRect.y + dirtyRect.height, clip.y + clip.height, canvas.Height(), kHeight});
    if (x0 >= x1 || y0 >= y1)
    {
        return;
    }

    if (HasExternalBuffer() && m_bufferValid)
    {
        const std::size_t spanBytes = static_cast<std::size_t>(x1 - x0) * sizeof(std::uint16_t);
        if (x0 == 0 && x1 == kWidth && canvas.Stride() == kWidth)
        {
            const auto offset = static_cast<std::size_t>(y0) * kWidth;
            auto dst = canvas.MutableRowPixels(static_cast<std::uint16_t>(y0));
            std::memcpy(dst.data(), m_externalBuffer.data() + offset,
                        spanBytes * static_cast<std::size_t>(y1 - y0));
            ++m_cacheHits;
            return;
        }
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
    const auto area = [](graphics::Rectangle r) { return std::uint64_t{r.width} * r.height; };
    auto merged = rect;
    // Revisit earlier entries when an enlarged union reaches a new neighbour.
    // Avoid amplifying an L-shaped update into a large empty bounding box.
    for (std::size_t i = 0; i < m_count;)
    {
        const auto old = m_rects[i];
        if (IntersectsOrTouches(old, merged))
        {
            const auto bounds = UnionRect(old, merged);
            if (area(bounds) <= area(old) + area(merged) + 256U)
            {
                merged = bounds;
                m_rects[i] = m_rects[--m_count];
                i = 0;
                continue;
            }
        }
        ++i;
    }
    if (m_count < kMaxRects)
    {
        m_rects[m_count++] = merged;
        return;
    }
    std::size_t best = 0;
    std::uint64_t cost = UINT64_MAX;
    for (std::size_t i = 0; i < m_count; ++i)
    {
        const auto extra = area(UnionRect(m_rects[i], merged)) - area(m_rects[i]);
        if (extra < cost)
        {
            cost = extra;
            best = i;
        }
    }
    m_rects[best] = UnionRect(m_rects[best], merged);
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
