/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   Rgb565Canvas.hpp
 *
 * Clipped software RGB565 drawing canvas supporting shapes, blends, and blits.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstdint>
#include <span>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"

namespace gbx::api::graphics
{

/// @brief Non-owning clipped 16-bit RGB565 framebuffer canvas with dirty-rect union
///        tracking and IEEE CRC-32 hashing via `gbx::foundation::Crc32`.
class Rgb565Canvas
{
public:
    static constexpr std::uint16_t kDefaultWidth = 320U;
    static constexpr std::uint16_t kDefaultHeight = 240U;

    constexpr Rgb565Canvas() noexcept = default;
    Rgb565Canvas(std::span<std::uint16_t> pixels, std::uint16_t width, std::uint16_t height,
                 std::uint16_t stride = 0U) noexcept;

    [[nodiscard]] bool IsValid() const noexcept { return m_valid; }
    [[nodiscard]] std::uint16_t Width() const noexcept { return m_width; }
    [[nodiscard]] std::uint16_t Height() const noexcept { return m_height; }
    [[nodiscard]] std::uint16_t Stride() const noexcept { return m_stride; }
    [[nodiscard]] Rectangle Bounds() const noexcept { return Rectangle{0, 0, m_width, m_height}; }
    [[nodiscard]] Rectangle ClipRect() const noexcept { return m_clip; }
    [[nodiscard]] Rectangle DirtyRect() const noexcept { return m_dirty; }
    [[nodiscard]] bool HasDirty() const noexcept { return !m_dirty.is_empty(); }

    void SetClipRect(const Rectangle& clip) noexcept;
    void ResetClip() noexcept { m_clip = m_valid ? Bounds() : Rectangle{}; }
    void ClearDirty() noexcept { m_dirty = Rectangle{}; }
    void MarkDirty(const Rectangle& rect) noexcept;

    void Clear(ColorRgb565 color) noexcept { FillRect(Bounds(), color); }
    void SetPixel(std::int32_t x, std::int32_t y, ColorRgb565 color) noexcept;
    [[nodiscard]] ColorRgb565 GetPixel(std::int32_t x, std::int32_t y) const noexcept;

    void DrawHLine(std::int32_t x, std::int32_t y, std::int32_t length, ColorRgb565 color) noexcept;
    void DrawVLine(std::int32_t x, std::int32_t y, std::int32_t length, ColorRgb565 color) noexcept;
    void FillRect(const Rectangle& rect, ColorRgb565 color) noexcept;
    void FillGradientV(const Rectangle& rect, ColorRgb565 topColor,
                       ColorRgb565 bottomColor) noexcept;
    void StrokeRect(const Rectangle& rect, ColorRgb565 color) noexcept;
    void FillRoundedRect(const Rectangle& rect, ColorRgb565 color) noexcept;
    void StrokeRoundedRect(const Rectangle& rect, ColorRgb565 color) noexcept;

    void BlitRegion(const Rgb565Canvas& src, const Rectangle& srcRect, std::int32_t dstX,
                    std::int32_t dstY) noexcept;

    [[nodiscard]] std::uint32_t ComputeCrc32() const noexcept
    {
        return ComputeRegionCrc32(Bounds());
    }
    [[nodiscard]] std::uint32_t ComputeRegionCrc32(const Rectangle& rect) const noexcept;

    [[nodiscard]] std::span<const std::uint16_t> RowPixels(std::uint16_t y) const noexcept;
    [[nodiscard]] std::span<std::uint16_t> MutableRowPixels(std::uint16_t y) noexcept;

private:
    void PutClippedPixel(std::int32_t x, std::int32_t y, std::uint16_t rawColor) noexcept
    {
        m_pixels[static_cast<std::size_t>(y) * m_stride + static_cast<std::size_t>(x)] = rawColor;
    }
    void FillRowSpanUnchecked(std::int32_t xStart, std::int32_t xEnd, std::int32_t y,
                              std::uint16_t rawColor) noexcept;
    [[nodiscard]] Rectangle IntersectClip(const Rectangle& rect) const noexcept
    {
        return (!m_valid || rect.is_empty()) ? Rectangle{} : m_clip.intersection(rect);
    }

    std::span<std::uint16_t> m_pixels{};
    std::uint16_t m_width{0U};
    std::uint16_t m_height{0U};
    std::uint16_t m_stride{0U};
    Rectangle m_clip{};
    Rectangle m_dirty{};
    bool m_valid{false};
};

} // namespace gbx::api::graphics
