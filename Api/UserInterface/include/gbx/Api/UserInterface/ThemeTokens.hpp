/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   ThemeTokens.hpp
 *
 * Spacing, typography, border, and colour design tokens for UI components.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstdint>

#include "gbx/Api/Graphics/BitmapFont.hpp"
#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"

namespace gbx::api::user_interface {

enum class ThemeVariant : std::uint8_t {
  NightObsidianAmber = 0U,
  DayPaperHighContrast = 1U,
  OutdoorSunlight = 2U,
};

// Pixel-exact 320x240 communicator chrome and grid constants matching DESIGN_SYSTEM.md §2 & §6.
struct ChromeGeometryTokens {
  static constexpr std::uint16_t kDisplayWidthPx = 320U;
  static constexpr std::uint16_t kDisplayHeightPx = 240U;
  static constexpr std::uint8_t kBaseStepPx = 2U;
  static constexpr std::uint8_t kGridSpacingPx = 4U;

  // Canonical communicator bar heights matching DESIGN_SYSTEM.md §2 (`18 + 26 + 174 + 22 = 240`).
  std::uint16_t status_bar_height_px{18U};
  std::uint16_t title_header_height_px{26U};
  std::uint16_t soft_key_bar_height_px{22U};
  std::uint16_t tab_strip_height_px{24U};
  std::uint16_t toast_banner_height_px{20U};
  std::uint8_t title_horizontal_padding_px{7U};

  // Soft-key 3-zone horizontal partitions on 320 px (`[0, 99)`, `[99, 221)`, `[221, 320)`).
  std::uint16_t soft_key_left_end_x{99U};
  std::uint16_t soft_key_right_start_x{221U};

  // List, SplitPane, Home Grid, Icon, and Modal Dialog metrics.
  std::uint8_t list_horizontal_padding_px{8U};
  std::uint8_t list_icon_text_offset_x_px{40U};
  std::uint16_t list_trailing_meta_right_x_px{313U};
  std::uint8_t list_compact_row_height_px{20U};
  std::uint8_t list_two_line_row_height_px{34U};
  std::uint8_t list_section_header_height_px{20U};
  std::uint8_t scrollbar_width_px{3U};
  std::uint8_t scrollbar_min_thumb_height_px{8U};

  std::uint16_t split_pane_master_width_px{112U};
  std::uint16_t modal_dialog_width_px{250U};
  std::uint8_t modal_row_height_px{26U};
  std::uint8_t icon_canvas_width_px{28U};
  std::uint8_t icon_canvas_height_px{26U};
  std::uint8_t caret_width_px{2U};

  // Canonical DESIGN_SYSTEM.md §2 geometry preset (`18px` status, `26px` title, `22px` commands).
  [[nodiscard]] static constexpr ChromeGeometryTokens deck_ui_standard() noexcept {
    return ChromeGeometryTokens{};
  }

  // High-density compact chrome preset (`18px` status, `20px` title, `18px` commands).
  [[nodiscard]] static constexpr ChromeGeometryTokens compact_dense() noexcept {
    ChromeGeometryTokens g{};
    g.title_header_height_px = 20U;
    g.soft_key_bar_height_px = 18U;
    g.toast_banner_height_px = 18U;
    return g;
  }

  [[nodiscard]] constexpr graphics::Rectangle screen_bounds() const noexcept {
    return graphics::Rectangle{0, 0, kDisplayWidthPx, kDisplayHeightPx};
  }

  [[nodiscard]] constexpr graphics::Rectangle status_bar_bounds() const noexcept {
    return graphics::Rectangle{0, 0, kDisplayWidthPx, status_bar_height_px};
  }

  [[nodiscard]] constexpr graphics::Rectangle title_bar_bounds() const noexcept {
    return graphics::Rectangle{0, static_cast<std::int16_t>(status_bar_height_px), kDisplayWidthPx,
                               title_header_height_px};
  }

  [[nodiscard]] constexpr graphics::Rectangle soft_key_bar_bounds() const noexcept {
    const auto y = static_cast<std::int16_t>(kDisplayHeightPx - soft_key_bar_height_px);
    return graphics::Rectangle{0, y, kDisplayWidthPx, soft_key_bar_height_px};
  }

  [[nodiscard]] constexpr graphics::Rectangle workspace_bounds(
      bool include_status_bar = true, bool include_soft_key_bar = true) const noexcept {
    const std::uint16_t top_h = include_status_bar ? status_bar_height_px : 0U;
    const std::uint16_t bot_h = include_soft_key_bar ? soft_key_bar_height_px : 0U;
    const std::uint16_t rem_h =
        (kDisplayHeightPx > (top_h + bot_h))
            ? static_cast<std::uint16_t>(kDisplayHeightPx - top_h - bot_h)
            : 0U;
    return graphics::Rectangle{0, static_cast<std::int16_t>(top_h), kDisplayWidthPx, rem_h};
  }

  [[nodiscard]] constexpr std::uint16_t list_trailing_right_padding_px() const noexcept {
    return (kDisplayWidthPx > list_trailing_meta_right_x_px)
               ? static_cast<std::uint16_t>(kDisplayWidthPx - list_trailing_meta_right_x_px)
               : 7U;
  }
};

// Complete semantic RGB565 color tokens aligned with Codex's DESIGN_SYSTEM.md §3 hex/RGB565 words.
struct ThemeColorTokens {
  graphics::ColorRgb565 surface{};
  graphics::ColorRgb565 surface_elevated{};
  graphics::ColorRgb565 chrome_background{};
  graphics::ColorRgb565 chrome_text{};
  graphics::ColorRgb565 chrome_border{};
  graphics::ColorRgb565 border{};

  // Blue focus cursor ramp + top inner highlight glint (`DESIGN_SYSTEM.md` §3 & §5).
  graphics::ColorRgb565 focus_border{};
  graphics::ColorRgb565 focus_fill_top{};
  graphics::ColorRgb565 focus_fill_bottom{};
  graphics::ColorRgb565 focus_glint{};
  graphics::ColorRgb565 focus_text{};

  graphics::ColorRgb565 text_primary{};
  graphics::ColorRgb565 text_muted{};
  graphics::ColorRgb565 text_disabled{};
  graphics::ColorRgb565 accent_link{};

  // Status, unread, and dual-LoRa (`MeshCore` vs `Meshtastic`) protocol pills.
  graphics::ColorRgb565 status_accent{};
  graphics::ColorRgb565 status_ready{};
  graphics::ColorRgb565 unread_badge_fill{};
  graphics::ColorRgb565 unread_badge_text{};
  graphics::ColorRgb565 meshcore_badge_fill{};
  graphics::ColorRgb565 meshcore_badge_text{};
  graphics::ColorRgb565 meshtastic_badge_fill{};
  graphics::ColorRgb565 meshtastic_badge_text{};
  graphics::ColorRgb565 error_accent{};
};

struct ThemeTypographyTokens {
  graphics::BitmapFont regular{
      graphics::BitmapFont::builtin_fallback_mono(graphics::SystemFontRole::Regular12)};
  graphics::BitmapFont bold{
      graphics::BitmapFont::builtin_fallback_mono(graphics::SystemFontRole::Bold12)};
  graphics::BitmapFont mono{
      graphics::BitmapFont::builtin_fallback_mono(graphics::SystemFontRole::Mono11)};
  graphics::BitmapFont large_digits{
      graphics::BitmapFont::builtin_fallback_mono(graphics::SystemFontRole::BoldDigits32)};
};

struct ThemeTokens {
  ThemeVariant variant{ThemeVariant::NightObsidianAmber};
  ThemeColorTokens colors{};
  ChromeGeometryTokens geometry{};
  ThemeTypographyTokens typography{};

  // Night (Obsidian / Amber) theme — exact RGB565 words from DESIGN_SYSTEM.md §3.
  [[nodiscard]] static constexpr ThemeTokens night_obsidian_amber() noexcept {
    ThemeTokens t{};
    t.variant = ThemeVariant::NightObsidianAmber;
    t.colors = ThemeColorTokens{
        graphics::colors::kNightBackground,    // surface (#101522 / 0x10A4)
        graphics::colors::kNightTabWell,       // surface_elevated (#212C42 / 0x2168)
        graphics::ColorRgb565::from_raw(0x0862U),  // dark persistent system chrome bar
        graphics::colors::kNightTextPrimary,   // chrome_text (0xEF7D)
        graphics::colors::kNightDivider,       // chrome_border (0x320B)
        graphics::colors::kNightDivider,       // border (#314158 / 0x320B)
        graphics::colors::kShadow,             // focus_border (0x0843)
        graphics::colors::kNightFocusTop,      // focus_fill_top (#3876CC / 0x3BB9)
        graphics::colors::kNightFocusBottom,   // focus_fill_bottom (#103786 / 0x11B0)
        graphics::colors::kHighlightGlint,     // focus_glint (0x867F)
        graphics::colors::kWhite,              // focus_text (0xFFFF)
        graphics::colors::kNightTextPrimary,   // text_primary (#EFEFEF / 0xEF7D)
        graphics::colors::kNightTextMuted,     // text_muted (#ADC3DE / 0xAE1B)
        graphics::ColorRgb565::from_raw(0x6B6DU),  // text_disabled
        graphics::colors::kNightLinkValue,     // accent_link (#84CFFF / 0x867F)
        graphics::colors::kNightPendingAmber,  // status_accent (#FFBE63 / 0xFDEC)
        graphics::colors::kNightReadyRx,       // status_ready (#63DF9C / 0x66F3)
        graphics::colors::kUnreadBadgeRed,     // unread_badge_fill (0xE149)
        graphics::colors::kWhite,              // unread_badge_text (0xFFFF)
        graphics::ColorRgb565::from_raw(0x132CU),  // meshcore_badge_fill (deep teal-cyan)
        graphics::colors::kNightLinkValue,     // meshcore_badge_text
        graphics::ColorRgb565::from_raw(0x0B27U),  // meshtastic_badge_fill (emerald)
        graphics::colors::kWhite,              // meshtastic_badge_text
        graphics::colors::kUnreadBadgeRed,     // error_accent (0xE149)
    };
    return t;
  }

  // Day (Paper / High-Contrast) theme — exact RGB565 words from DESIGN_SYSTEM.md §3.
  // Preserves dark system chrome bars per §3: "Обе темы сохраняют тёмные системные полосы".
  [[nodiscard]] static constexpr ThemeTokens day_paper_high_contrast() noexcept {
    ThemeTokens t{};
    t.variant = ThemeVariant::DayPaperHighContrast;
    t.colors = ThemeColorTokens{
        graphics::colors::kDayBackground,      // surface (#F7F7EF / 0xF7BD)
        graphics::colors::kDayTabWell,         // surface_elevated (#DEE7EF / 0xDF3D)
        graphics::ColorRgb565::from_raw(0x10A4U),  // dark persistent system chrome bar
        graphics::colors::kWhite,              // chrome_text (0xFFFF)
        graphics::colors::kNightDivider,       // chrome_border (0x320B)
        graphics::colors::kDayDivider,         // border (#B5C3CE / 0xB619)
        graphics::colors::kShadow,             // focus_border (0x0843)
        graphics::colors::kDayFocusTop,        // focus_fill_top (#2163B5 / 0x2316)
        graphics::colors::kDayFocusBottom,     // focus_fill_bottom (#103786 / 0x11B0)
        graphics::colors::kHighlightGlint,     // focus_glint (0x867F)
        graphics::colors::kWhite,              // focus_text (0xFFFF)
        graphics::colors::kDayTextPrimary,     // text_primary (#101829 / 0x10C5)
        graphics::colors::kDayTextMuted,       // text_muted (#42516B / 0x428D)
        graphics::ColorRgb565::from_raw(0x8430U),  // text_disabled
        graphics::colors::kDayLinkValue,       // accent_link (#08498C / 0x0A51)
        graphics::colors::kDayPendingAmber,    // status_accent (#943000 / 0x9180)
        graphics::colors::kDayReadyRx,         // status_ready (#086539 / 0x0B27)
        graphics::colors::kUnreadBadgeRed,     // unread_badge_fill (0xE149)
        graphics::colors::kWhite,              // unread_badge_text (0xFFFF)
        graphics::colors::kDayLinkValue,       // meshcore_badge_fill (0x0A51)
        graphics::colors::kWhite,              // meshcore_badge_text (0xFFFF)
        graphics::colors::kDayReadyRx,         // meshtastic_badge_fill (0x0B27)
        graphics::colors::kWhite,              // meshtastic_badge_text (0xFFFF)
        graphics::colors::kUnreadBadgeRed,     // error_accent (0xE149)
    };
    return t;
  }

  // Outdoor (`Улица`) ultra-high-contrast sunlight theme for direct daylight readability.
  [[nodiscard]] static constexpr ThemeTokens outdoor_sunlight() noexcept {
    ThemeTokens t = day_paper_high_contrast();
    t.variant = ThemeVariant::OutdoorSunlight;
    t.colors.surface = graphics::colors::kWhite;
    t.colors.surface_elevated = graphics::ColorRgb565::from_raw(0xE71CU);
    t.colors.text_primary = graphics::colors::kBlack;
    t.colors.text_muted = graphics::ColorRgb565::from_raw(0x2124U);
    t.colors.border = graphics::ColorRgb565::from_raw(0x4228U);
    t.colors.focus_fill_top = graphics::ColorRgb565::from_raw(0x02B5U);
    t.colors.focus_fill_bottom = graphics::ColorRgb565::from_raw(0x0190U);
    return t;
  }

  [[nodiscard]] static constexpr ThemeTokens for_variant(ThemeVariant selected) noexcept {
    switch (selected) {
      case ThemeVariant::NightObsidianAmber:
        return night_obsidian_amber();
      case ThemeVariant::DayPaperHighContrast:
        return day_paper_high_contrast();
      case ThemeVariant::OutdoorSunlight:
        return outdoor_sunlight();
    }
    return night_obsidian_amber();
  }
};

static_assert(ThemeTokens::night_obsidian_amber().colors.text_primary.has_readable_contrast_against(
    ThemeTokens::night_obsidian_amber().colors.surface));
static_assert(ThemeTokens::day_paper_high_contrast().colors.text_primary.has_readable_contrast_against(
    ThemeTokens::day_paper_high_contrast().colors.surface));
static_assert(ChromeGeometryTokens::deck_ui_standard().workspace_bounds().height -
                  ChromeGeometryTokens::deck_ui_standard().title_header_height_px ==
              174U);
static_assert(ChromeGeometryTokens::deck_ui_standard().soft_key_bar_bounds() ==
              graphics::Rectangle{0, 218, 320U, 22U});

}  // namespace gbx::api::user_interface
