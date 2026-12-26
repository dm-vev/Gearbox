/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   ThemePalette.hpp
 *
 * Semantic RGB565 colour palette definitions for system UI themes.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstdint>

#include "gbx/Api/Graphics/ColorRgb565.hpp"

namespace gbx::api::user_interface
{

/// @brief Active system UI polarity mode.
enum class UiThemeMode : std::uint8_t
{
    ObsidianNight = 0U,
    DaylightHighContrast = 1U,
};

/// @brief DESIGN_SYSTEM.md §2 & §3 320x240 RGB565 palette and layout token set.
class ThemePalette
{
public:
    static constexpr std::uint16_t kDisplayWidth = 320U;
    static constexpr std::uint16_t kDisplayHeight = 240U;
    static constexpr std::uint16_t kStatusBarHeight = 18U;
    static constexpr std::uint16_t kTitleHeaderHeight = 26U;
    static constexpr std::uint16_t kWorkspaceHeight = 174U;
    static constexpr std::uint16_t kCommandBarHeight = 22U;
    static constexpr std::uint16_t kListRowHeight = 34U;
    static constexpr std::uint16_t kListPaddingX = 8U;
    static constexpr std::uint16_t kListMetaRightX = 313U;
    static constexpr std::uint16_t kScrollbarWidth = 3U;
    static constexpr std::uint16_t kScrollbarMinThumb = 8U;

    static constexpr graphics::ColorRgb565 kWhite = graphics::ColorRgb565::from_raw(0xFFFFU);
    static constexpr graphics::ColorRgb565 kShadow = graphics::ColorRgb565::from_raw(0x0843U);
    static constexpr graphics::ColorRgb565 kGlint = graphics::ColorRgb565::from_raw(0x867FU);
    static constexpr graphics::ColorRgb565 kUnreadRed = graphics::ColorRgb565::from_raw(0xE149U);

    UiThemeMode m_mode{UiThemeMode::ObsidianNight};
    graphics::ColorRgb565 m_background{};
    graphics::ColorRgb565 m_chromeBackground{};
    graphics::ColorRgb565 m_chromeText{};
    graphics::ColorRgb565 m_chromeEdge{};
    graphics::ColorRgb565 m_textPrimary{};
    graphics::ColorRgb565 m_textMuted{};
    graphics::ColorRgb565 m_divider{};
    graphics::ColorRgb565 m_tabSurface{};
    graphics::ColorRgb565 m_accentLink{};
    graphics::ColorRgb565 m_readyOk{};
    graphics::ColorRgb565 m_pendingAmber{};
    graphics::ColorRgb565 m_focusTop{};
    graphics::ColorRgb565 m_focusBottom{};
    graphics::ColorRgb565 m_focusText{};
    graphics::ColorRgb565 m_focusBorder{};
    graphics::ColorRgb565 m_focusGlint{};
    graphics::ColorRgb565 m_unreadFill{};
    graphics::ColorRgb565 m_unreadText{};

    [[nodiscard]] static ThemePalette ObsidianNight() noexcept;
    [[nodiscard]] static ThemePalette DaylightHighContrast() noexcept;
    [[nodiscard]] static ThemePalette ForMode(UiThemeMode mode) noexcept;

    [[nodiscard]] bool HasReadableTextContrast() const noexcept;
};

} // namespace gbx::api::user_interface
