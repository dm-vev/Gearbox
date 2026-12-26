/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   GlyphAtlas.hpp
 *
 * In-memory glyph lookup and rasterisation atlas for embedded UI fonts.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"

namespace gbx::api::graphics
{

/// @brief Horizontal alignment mode for `GlyphAtlas::DrawTextAligned`.
enum class GlyphAlign : std::uint8_t
{
    Left = 0U,
    Center = 1U,
    Right = 2U,
};

/// @brief 5x7 monochrome bitmap glyph (bit 4 is leftmost pixel, bit 0 is rightmost).
struct GlyphBitmap
{
    std::array<std::uint8_t, 7U> rows{};
};

/// @brief Compact crisp 5x7 bitmap glyph rasteriser supporting ASCII, Russian Cyrillic,
///        common symbols, and replacement box fallback via `gbx::foundation::utf8`.
class GlyphAtlas
{
public:
    static constexpr std::uint8_t kGlyphWidth = 5U;
    static constexpr std::uint8_t kGlyphHeight = 7U;
    static constexpr std::uint8_t kAdvanceX = 6U;
    static constexpr std::uint8_t kLineHeight = 10U;

    GlyphAtlas() = delete;

    [[nodiscard]] static const GlyphBitmap& Lookup(char32_t codepoint) noexcept;
    [[nodiscard]] static bool HasGlyph(char32_t codepoint) noexcept;

    [[nodiscard]] static std::uint16_t MeasureTextWidth(std::string_view textUtf8,
                                                        std::uint8_t scale = 1U) noexcept;

    static std::uint16_t DrawGlyph(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                   char32_t codepoint, ColorRgb565 color,
                                   std::uint8_t scale = 1U) noexcept;

    static std::uint16_t DrawText(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                  std::string_view textUtf8, ColorRgb565 color,
                                  std::uint8_t scale = 1U) noexcept;

    static std::uint16_t DrawTextAligned(Rgb565Canvas& canvas, const Rectangle& box,
                                         std::string_view textUtf8, ColorRgb565 color,
                                         std::uint8_t scale = 1U,
                                         GlyphAlign align = GlyphAlign::Left) noexcept;
};

} // namespace gbx::api::graphics
