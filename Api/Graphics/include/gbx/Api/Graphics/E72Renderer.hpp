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

    static void DrawIcon(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot, std::int32_t x,
                         std::int32_t y, std::uint8_t alpha = 255U) noexcept;
    static void DrawIconScaled(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot,
                               std::int32_t cx, std::int32_t cy, std::uint16_t scaleQ8,
                               std::uint8_t alpha = 255U) noexcept;
    static void DrawIconRotated(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot,
                                std::int32_t cx, std::int32_t cy, std::uint16_t angleDeg,
                                std::uint8_t alpha = 255U) noexcept;

    [[nodiscard]] static std::int32_t CapHeight(E72FontFace face) noexcept;
    [[nodiscard]] static std::int32_t LineHeight(E72FontFace face) noexcept;
    [[nodiscard]] static std::int32_t MeasureText(std::string_view utf8, E72FontFace face) noexcept;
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
};

} // namespace gbx::api::graphics::e72
