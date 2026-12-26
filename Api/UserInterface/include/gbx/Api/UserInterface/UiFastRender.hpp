/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiUserInterface
 * File:   UiFastRender.hpp
 *
 * Division-free SWAR/shift RGB565 alpha blending, pre-rendered wallpaper cache
 * (memcpy blit when external PSRAM/host buffer is attached, compact Q16 LUT
 * fallback in constrained SRAM), and dirty-rect tracking for 60 FPS UI updates.
 *
 * Invariants:
 *   - Zero dynamic allocation; static internal DRAM footprint <= 600 bytes.
 *   - FastBlend565Raw uses 32-bit 0x07E0F81F channel expansion with 5-bit alpha
 *     (zero /255 divisions, zero channel carry overflow).
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/E72Renderer.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"

namespace gbx::api::user_interface::tree
{

/// @brief Division-free shift-based RGB565 alpha blend (5-bit alpha, zero /255 divisions).
[[nodiscard]] inline constexpr std::uint16_t FastBlend565Raw(std::uint16_t dst, std::uint16_t src,
                                                             std::uint8_t alpha) noexcept
{
    if (alpha == 0U)
    {
        return dst;
    }
    if (alpha >= 252U)
    {
        return src;
    }
    const std::uint32_t a5 = (static_cast<std::uint32_t>(alpha) + 4U) >> 3U;
    const std::uint32_t inv5 = 32U - a5;
    const std::uint32_t s =
        (static_cast<std::uint32_t>(src) | (static_cast<std::uint32_t>(src) << 16U)) & 0x07E0F81FU;
    const std::uint32_t d =
        (static_cast<std::uint32_t>(dst) | (static_cast<std::uint32_t>(dst) << 16U)) & 0x07E0F81FU;
    const std::uint32_t res = ((s * a5 + d * inv5) >> 5U) & 0x07E0F81FU;
    return static_cast<std::uint16_t>(res | (res >> 16U));
}

[[nodiscard]] inline constexpr graphics::ColorRgb565
FastBlend565(graphics::ColorRgb565 dst, graphics::ColorRgb565 src, std::uint8_t alpha) noexcept
{
    return graphics::ColorRgb565::from_raw(FastBlend565Raw(dst.raw(), src.raw(), alpha));
}

void FastFillRectAlpha(graphics::Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                       std::int32_t w, std::int32_t h, graphics::ColorRgb565 color,
                       std::uint8_t alpha) noexcept;

void FastFillRoundGradV(graphics::Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                        std::int32_t w, std::int32_t h, std::int32_t radius,
                        graphics::ColorRgb565 top, graphics::ColorRgb565 bottom,
                        std::uint8_t alpha = 255U) noexcept;

/// @brief Pre-rendered wallpaper cache with optional external PSRAM/host memcpy backing buffer.
class WallpaperCache
{
public:
    static constexpr std::uint16_t kWidth = 320U;
    static constexpr std::uint16_t kHeight = 240U;
    static constexpr std::size_t kPixelCount =
        static_cast<std::size_t>(kWidth) * static_cast<std::size_t>(kHeight);

    static WallpaperCache& Instance() noexcept;

    void AttachExternalBuffer(std::span<std::uint16_t> buffer320x240) noexcept;
    void DetachExternalBuffer() noexcept;
    void Invalidate() noexcept;

    void Blit(graphics::Rgb565Canvas& canvas, graphics::e72::E72ThemeId themeId,
              const graphics::Rectangle& dirtyRect = {0, 0, kWidth, kHeight}) noexcept;

    [[nodiscard]] bool HasExternalBuffer() const noexcept
    {
        return m_externalBuffer.size() >= kPixelCount;
    }
    [[nodiscard]] std::uint32_t CacheHits() const noexcept { return m_cacheHits; }
    [[nodiscard]] std::uint32_t CacheRebuilds() const noexcept { return m_cacheRebuilds; }

private:
    void EnsureThemeReady(graphics::e72::E72ThemeId themeId) noexcept;
    void RebuildGradientLut(graphics::e72::E72ThemeId themeId) noexcept;
    void RenderRowFromLut(std::uint16_t* dstRow, std::int32_t y, std::int32_t x0,
                          std::int32_t x1) const noexcept;

    std::span<std::uint16_t> m_externalBuffer{};
    std::array<std::uint16_t, 257U> m_gradientLut{};
    graphics::e72::E72ThemeId m_cachedTheme{graphics::e72::E72ThemeId::ZodiumGraphite};
    bool m_lutValid{false};
    bool m_bufferValid{false};
    std::uint32_t m_cacheHits{0U};
    std::uint32_t m_cacheRebuilds{0U};
};

/// @brief Fixed-capacity dirty-rect tracker merging overlapping regions for 60 FPS partial updates.
class UiDirtyTracker
{
public:
    static constexpr std::size_t kMaxRects = 8U;

    void Reset() noexcept { m_count = 0U; }
    void MarkFullScreen(std::uint16_t w = 320U, std::uint16_t h = 240U) noexcept;
    void MarkDirty(const graphics::Rectangle& rect) noexcept;

    [[nodiscard]] bool Empty() const noexcept { return m_count == 0U; }
    [[nodiscard]] std::size_t RectCount() const noexcept { return m_count; }
    [[nodiscard]] std::span<const graphics::Rectangle> Rects() const noexcept
    {
        return {m_rects.data(), m_count};
    }
    [[nodiscard]] graphics::Rectangle BoundingRect() const noexcept;

private:
    [[nodiscard]] static bool IntersectsOrTouches(const graphics::Rectangle& a,
                                                  const graphics::Rectangle& b) noexcept;
    [[nodiscard]] static graphics::Rectangle UnionRect(const graphics::Rectangle& a,
                                                       const graphics::Rectangle& b) noexcept;

    std::array<graphics::Rectangle, kMaxRects> m_rects{};
    std::size_t m_count{0U};
};

} // namespace gbx::api::user_interface::tree
