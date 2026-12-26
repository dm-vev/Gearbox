#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Graphics/E72Renderer.hpp"

namespace gbx::apps::desktop_shell::e72_ui
{

using api::graphics::ColorRgb565;
using api::graphics::Rgb565Canvas;
using api::graphics::e72::E72FontFace;
using api::graphics::e72::E72IconId;
using api::graphics::e72::E72IconSize;
using api::graphics::e72::E72Renderer;
using api::graphics::e72::E72ThemeId;
using api::graphics::e72::E72ThemePalette;

[[nodiscard]] const E72ThemePalette& ThemeForId(E72ThemeId id) noexcept;

void DrawE72Wallpaper(Rgb565Canvas& canvas, E72ThemeId themeId) noexcept;
void DrawE72SelectionCard(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                          std::int32_t h, const E72ThemePalette& theme,
                          std::uint8_t alpha = 255U) noexcept;
void DrawE72DottedHLine(Rgb565Canvas& canvas, std::int32_t x0, std::int32_t x1, std::int32_t y,
                        ColorRgb565 color) noexcept;
void DrawE72StatusPane(Rgb565Canvas& canvas, const E72ThemePalette& theme, std::string_view title,
                       std::string_view rightDate, std::string_view radioLabel, bool offline,
                       std::uint8_t signalBars, std::uint8_t batteryBars) noexcept;
void DrawE72SoftkeyBar(Rgb565Canvas& canvas, const E72ThemePalette& theme, std::string_view left,
                       std::string_view clockText, std::string_view right, bool showUsb,
                       bool darkBar = false) noexcept;
void DrawE72Scrollbar(Rgb565Canvas& canvas, const E72ThemePalette& theme, std::int32_t x,
                      std::int32_t y, std::int32_t h, std::size_t visible, std::size_t total,
                      std::size_t first) noexcept;
void DrawE72AnalogClock(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::uint8_t hour,
                        std::uint8_t minute, std::uint8_t second) noexcept;
void DrawE72OptionsPopup(Rgb565Canvas& canvas, const E72ThemePalette& theme,
                         std::span<const std::string_view> items, std::size_t cursor,
                         std::int32_t offsetY, std::uint8_t alpha, std::string_view leftSoft,
                         std::string_view rightSoft) noexcept;

void FormatE72Clock12Or24(std::uint8_t hour, std::uint8_t minute, bool ru24h,
                          std::span<char, 16U> out) noexcept;

} // namespace gbx::apps::desktop_shell::e72_ui
