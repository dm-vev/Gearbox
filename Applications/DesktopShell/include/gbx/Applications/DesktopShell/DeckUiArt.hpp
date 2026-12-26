#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/UserInterface/StatusBarRenderer.hpp"
#include "gbx/Api/UserInterface/ThemePalette.hpp"

namespace gbx::apps::desktop_shell::art
{

using api::graphics::ColorRgb565;
using api::graphics::Rgb565Canvas;

enum class DeckIconId : std::uint8_t
{
    Mesh = 2U,
    Telegram = 3U,
    Mail = 4U,
    Maps = 5U,
    Terminal = 6U,
    Files = 7U,
    Notes = 8U,
    Reader = 9U,
    AiChat = 10U,
    Security = 11U,
    Games = 12U,
};

[[nodiscard]] constexpr ColorRgb565 Rgb(std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept
{
    return ColorRgb565::from_rgb888(r, g, b);
}

[[nodiscard]] constexpr ColorRgb565 Hex(std::uint32_t rgb) noexcept
{
    return Rgb(static_cast<std::uint8_t>((rgb >> 16U) & 0xFFU),
               static_cast<std::uint8_t>((rgb >> 8U) & 0xFFU),
               static_cast<std::uint8_t>(rgb & 0xFFU));
}

[[nodiscard]] ColorRgb565 BlendRgb565(ColorRgb565 dst, ColorRgb565 src,
                                      std::uint8_t alpha) noexcept;

void FillRectAlpha(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                   std::int32_t h, ColorRgb565 color, std::uint8_t alpha) noexcept;

void FillRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h,
              ColorRgb565 color) noexcept;

void FillGradV(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h,
               ColorRgb565 top, ColorRgb565 bottom) noexcept;

void DrawBevelBox(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                  std::int32_t h, ColorRgb565 color) noexcept;

void DrawBevelBoxAlpha(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                       std::int32_t h, ColorRgb565 color, std::uint8_t alpha) noexcept;

void DrawDisk(Rgb565Canvas& canvas, std::int32_t cx, std::int32_t cy, std::int32_t r,
              ColorRgb565 color) noexcept;

void DrawDiskAlpha(Rgb565Canvas& canvas, std::int32_t cx, std::int32_t cy, std::int32_t r,
                   ColorRgb565 color, std::uint8_t alpha) noexcept;

void DrawThickLine(Rgb565Canvas& canvas, std::int32_t x0, std::int32_t y0, std::int32_t x1,
                   std::int32_t y1, ColorRgb565 color, std::int32_t thickness = 1) noexcept;

void DrawFocusBevel(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                    std::int32_t h, bool night) noexcept;

void DrawAlpinePanorama(Rgb565Canvas& canvas, bool day) noexcept;

void DrawDeckIcon(Rgb565Canvas& canvas, DeckIconId id, std::int32_t centerX,
                  std::int32_t topY) noexcept;

void DrawDeckStatusBar(Rgb565Canvas& canvas, const api::user_interface::StatusBarState& state,
                       bool onHome, bool isRuLayout, std::string_view profileLabel,
                       bool flightMode) noexcept;

void DrawDeckCommandBar(Rgb565Canvas& canvas, std::string_view leftText,
                        std::string_view centerText, std::string_view rightText) noexcept;

void DrawDeckTitleBar(Rgb565Canvas& canvas, std::string_view title, std::string_view rightInfo,
                      const api::user_interface::ThemePalette& theme) noexcept;

void DrawDeckSectionStrip(Rgb565Canvas& canvas, std::int32_t y, std::string_view leftText,
                          std::string_view rightText,
                          const api::user_interface::ThemePalette& theme) noexcept;

void DrawDeckModalOverlay(Rgb565Canvas& canvas, std::string_view title,
                          std::span<const std::string_view> items, std::size_t cursor,
                          const api::user_interface::ThemePalette& theme) noexcept;

} // namespace gbx::apps::desktop_shell::art
