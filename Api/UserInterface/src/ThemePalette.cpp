/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   ThemePalette.cpp
 *
 * Predefined RGB565 theme palette tables and lookup helpers.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include "gbx/Api/UserInterface/ThemePalette.hpp"

namespace gbx::api::user_interface
{

ThemePalette ThemePalette::ObsidianNight() noexcept
{
    ThemePalette palette{};
    palette.m_mode = UiThemeMode::ObsidianNight;
    palette.m_background = graphics::ColorRgb565::from_raw(0x10A4U);       // #101522
    palette.m_chromeBackground = graphics::ColorRgb565::from_raw(0x0862U); // Dark persistent bar
    palette.m_chromeText = graphics::ColorRgb565::from_raw(0xEF7DU);       // #EFEFEF
    palette.m_chromeEdge = graphics::ColorRgb565::from_raw(0x320BU);       // #314158
    palette.m_textPrimary = graphics::ColorRgb565::from_raw(0xEF7DU);      // #EFEFEF
    palette.m_textMuted = graphics::ColorRgb565::from_raw(0xAE1BU);        // #ADC3DE
    palette.m_divider = graphics::ColorRgb565::from_raw(0x320BU);          // #314158
    palette.m_tabSurface = graphics::ColorRgb565::from_raw(0x2168U);       // #212C42
    palette.m_accentLink = graphics::ColorRgb565::from_raw(0x867FU);       // #84CFFF
    palette.m_readyOk = graphics::ColorRgb565::from_raw(0x66F3U);          // #63DF9C
    palette.m_pendingAmber = graphics::ColorRgb565::from_raw(0xFDECU);     // #FFBE63
    palette.m_focusTop = graphics::ColorRgb565::from_raw(0x3BB9U);         // #3876CC
    palette.m_focusBottom = graphics::ColorRgb565::from_raw(0x11B0U);      // #103786
    palette.m_focusText = kWhite;
    palette.m_focusBorder = kShadow;
    palette.m_focusGlint = kGlint;
    palette.m_unreadFill = kUnreadRed;
    palette.m_unreadText = kWhite;
    return palette;
}

ThemePalette ThemePalette::DaylightHighContrast() noexcept
{
    ThemePalette palette{};
    palette.m_mode = UiThemeMode::DaylightHighContrast;
    palette.m_background = graphics::ColorRgb565::from_raw(0xF7BDU);       // #F7F7EF
    palette.m_chromeBackground = graphics::ColorRgb565::from_raw(0x10A4U); // Dark persistent bar
    palette.m_chromeText = kWhite;
    palette.m_chromeEdge = graphics::ColorRgb565::from_raw(0x320BU);   // #314158
    palette.m_textPrimary = graphics::ColorRgb565::from_raw(0x10C5U);  // #101829
    palette.m_textMuted = graphics::ColorRgb565::from_raw(0x428DU);    // #42516B
    palette.m_divider = graphics::ColorRgb565::from_raw(0xB619U);      // #B5C3CE
    palette.m_tabSurface = graphics::ColorRgb565::from_raw(0xDF3DU);   // #DEE7EF
    palette.m_accentLink = graphics::ColorRgb565::from_raw(0x0A51U);   // #08498C
    palette.m_readyOk = graphics::ColorRgb565::from_raw(0x0B27U);      // #086539
    palette.m_pendingAmber = graphics::ColorRgb565::from_raw(0x9180U); // #943000
    palette.m_focusTop = graphics::ColorRgb565::from_raw(0x2316U);     // #2163B5
    palette.m_focusBottom = graphics::ColorRgb565::from_raw(0x11B0U);  // #103786
    palette.m_focusText = kWhite;
    palette.m_focusBorder = kShadow;
    palette.m_focusGlint = kGlint;
    palette.m_unreadFill = kUnreadRed;
    palette.m_unreadText = kWhite;
    return palette;
}

ThemePalette ThemePalette::ForMode(UiThemeMode mode) noexcept
{
    return (mode == UiThemeMode::DaylightHighContrast) ? DaylightHighContrast() : ObsidianNight();
}

bool ThemePalette::HasReadableTextContrast() const noexcept
{
    return m_textPrimary.has_readable_contrast_against(m_background) &&
           m_focusText.has_readable_contrast_against(m_focusBottom) &&
           m_chromeText.has_readable_contrast_against(m_chromeBackground);
}

} // namespace gbx::api::user_interface
