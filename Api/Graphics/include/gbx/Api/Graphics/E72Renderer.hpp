/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   E72Renderer.hpp
 *
 * Immediate-mode themed 2D UI renderer operating over an RGB565 canvas.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/E72FontsData.hpp"
#include "gbx/Api/Graphics/E72IconsData.hpp"
#include "gbx/Api/Graphics/E72ThemesData.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"

namespace gbx::api::graphics::e72
{

/// @brief Pre-baked icon resolution slot stored in read-only flash tables.
enum class E72IconSize : std::uint8_t
{
    S44 = 0U,
    S32 = 1U,
    S16 = 2U,
    S24 = 3U,
    S22 = 4U,
};

/// @brief Horizontal text anchor alignment relative to the supplied x coordinate.
enum class E72TextAlign : std::uint8_t
{
    Start = 0U,
    Center = 1U,
    End = 2U,
};

/// @brief Zero-heap themed 2D rasteriser backed by flash-resident glyph and icon assets.
///        All coordinates are pixel-exact on a 320x240 RGB565 canvas.
class E72Renderer final
{
public:
    E72Renderer() = delete;

    [[nodiscard]] static constexpr ColorRgb565 C565(std::uint16_t raw) noexcept
    {
        return ColorRgb565::from_raw(raw);
    }

    [[nodiscard]] static ColorRgb565 Blend(ColorRgb565 dst, ColorRgb565 src,
                                           std::uint8_t alpha) noexcept;
    static void FillRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                         std::int32_t h, ColorRgb565 color) noexcept;
    static void FillRectAlpha(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                              std::int32_t h, ColorRgb565 color, std::uint8_t alpha) noexcept;
    static void FillRoundRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                              std::int32_t h, std::int32_t radius, ColorRgb565 color,
                              std::uint8_t alpha = 255U) noexcept;
    static void StrokeRoundRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                std::int32_t w, std::int32_t h, std::int32_t radius,
                                ColorRgb565 color, std::uint8_t alpha = 255U) noexcept;
    static void FillRoundGradV(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                               std::int32_t h, std::int32_t radius, ColorRgb565 top,
                               ColorRgb565 bottom, std::uint8_t alpha = 255U) noexcept;
    static void DrawLine(Rgb565Canvas& canvas, std::int32_t x0, std::int32_t y0, std::int32_t x1,
                         std::int32_t y1, ColorRgb565 color, std::int32_t thickness = 1) noexcept;

    using Stops = std::array<std::uint32_t, 5U>;
    static void FillSheen(Rgb565Canvas& canvas, int x, int y, int w, int h, int radius,
                          const Stops& stops, std::uint8_t alpha = 255U) noexcept;
    static void DrawLineAA(Rgb565Canvas& canvas, int x0, int y0, int x1, int y1, ColorRgb565 color,
                           int widthQ8 = 256) noexcept;
    static void DrawIcon(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot, std::int32_t x,
                         std::int32_t y, std::uint8_t alpha = 255U) noexcept;
    static void DrawIconScaled(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot,
                               std::int32_t cx, std::int32_t cy, std::uint16_t scaleQ8,
                               std::uint8_t alpha = 255U) noexcept;
    static void DrawIconRotated(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot,
                                std::int32_t cx, std::int32_t cy, std::uint16_t angleDeg,
                                std::uint8_t alpha = 255U, std::uint16_t scaleQ8 = 256U) noexcept;

    [[nodiscard]] static std::int32_t CapHeight(E72FontFace face) noexcept;
    [[nodiscard]] static std::int32_t LineHeight(E72FontFace face) noexcept;
    [[nodiscard]] static std::int32_t MeasureText(std::string_view utf8, E72FontFace face) noexcept;
    static void DrawGridLabel(Rgb565Canvas& canvas, int cx, int baseline, std::string_view text,
                              ColorRgb565 color, E72FontFace face, int scaleQ8,
                              std::uint8_t alpha) noexcept;
    static std::int32_t DrawText(Rgb565Canvas& canvas, std::int32_t x, std::int32_t baselineY,
                                 std::string_view utf8, ColorRgb565 color, E72FontFace face,
                                 std::int32_t maxWidth = 320, std::uint8_t alpha = 255U) noexcept;
    static void DrawTextCentered(Rgb565Canvas& canvas, std::int32_t centerX, std::int32_t baselineY,
                                 std::string_view utf8, ColorRgb565 color, E72FontFace face,
                                 std::int32_t maxWidth = 320, std::uint8_t alpha = 255U) noexcept;
    static void DrawTextRight(Rgb565Canvas& canvas, std::int32_t rightX, std::int32_t baselineY,
                              std::string_view utf8, ColorRgb565 color, E72FontFace face,
                              std::int32_t maxWidth = 320, std::uint8_t alpha = 255U) noexcept;
    static void DrawTextVertCentered(Rgb565Canvas& canvas, std::int32_t anchorX, std::int32_t boxY,
                                     std::int32_t boxH, std::string_view utf8, ColorRgb565 color,
                                     E72FontFace face, std::int32_t maxWidth = 320,
                                     E72TextAlign align = E72TextAlign::Start,
                                     std::uint8_t alpha = 255U) noexcept;

private:
    // Restoring square root, with a power-of-four trial bit.
    static constexpr int Isqrt(std::uint32_t n) noexcept
    {
        std::uint32_t root = 0;
        for (std::uint32_t bit = 1U << 30; bit; bit >>= 2)
        {
            const auto trial = root + bit;
            root >>= 1;
            if (n >= trial)
            {
                n -= trial;
                root += bit;
            }
        }
        return static_cast<int>(root);
    }
    // Q8 distance of a scanline sample from the nearest horizontal edge.
    static constexpr int CornerInset(int d, int radius) noexcept
    {
        const int r = radius * 256;
        if (d >= r)
        {
            return 0;
        }
        return r - Isqrt(static_cast<std::uint32_t>(d) * (2U * r - d));
    }
    static void RoundRow(Rgb565Canvas& canvas, int x, int y, int w, int edge, int radius,
                         ColorRgb565 color, std::uint8_t alpha, bool stroke) noexcept
    {
        const int reach = edge >= radius ? 0 : radius;
        const int margin = std::min(w / 2, std::max(reach, stroke ? 1 : 0));
        if (!stroke || edge == 0)
        {
            FillRectAlpha(canvas, x + margin, y, w - 2 * margin, 1, color, alpha);
        }
        if (!margin)
        {
            return;
        }
        // Integrate four subscanlines and subtract the inset shape for a connected 1px outline.
        std::array<int, 4> outer{}, inner{};
        for (int j = 0; j < 4; ++j)
        {
            const int d = edge * 256 + 32 + 64 * j;
            outer[j] = CornerInset(d, radius);
            inner[j] = stroke && edge > 0 ? 256 + CornerInset(d - 256, std::max(radius - 1, 0))
                                          : margin * 256;
        }
        for (int i = 0; i < margin; ++i)
        {
            int coverage = 0;
            for (int j = 0; j < 4; ++j)
            {
                coverage +=
                    std::clamp(inner[j] - i * 256, 0, 256) - std::clamp(outer[j] - i * 256, 0, 256);
            }
            const auto a = static_cast<std::uint8_t>((alpha * coverage + 512) / 1024);
            if (a != 0U)
            {
                FillRectAlpha(canvas, x + i, y, 1, 1, color, a);
                FillRectAlpha(canvas, x + w - 1 - i, y, 1, 1, color, a);
            }
        }
    }
    template <class ColorAt>
    static void Rounded(Rgb565Canvas& canvas, int x, int y, int w, int h, int radius,
                        std::uint8_t alpha, bool stroke, ColorAt colorAt) noexcept
    {
        if (w <= 0 || h <= 0 || !alpha)
        {
            return;
        }
        const auto clip = canvas.ClipRect();
        const int r = std::clamp(radius, 0, std::min({w / 2, h / 2, 255}));
        for (int row = std::max(0, clip.y - y); row < std::min(h, clip.y + clip.height - y); ++row)
        {
            RoundRow(canvas, x, y + row, w, std::min(row, h - 1 - row), r, colorAt(row), alpha,
                     stroke && w > 1);
        }
    }
};

} // namespace gbx::api::graphics::e72
