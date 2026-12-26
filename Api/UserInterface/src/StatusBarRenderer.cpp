/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   StatusBarRenderer.cpp
 *
 * Status bar rendering routines for signal, battery, icons, and clock display.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include "gbx/Api/UserInterface/StatusBarRenderer.hpp"

#include "gbx/Api/Graphics/GlyphAtlas.hpp"

namespace gbx::api::user_interface
{

namespace
{

void ClearSlotBackground(graphics::Rgb565Canvas& canvas, const graphics::Rectangle& slot,
                         const ThemePalette& theme) noexcept
{
    canvas.FillRect(slot, theme.m_chromeBackground);
    canvas.DrawHLine(slot.left(), slot.bottom() - 1, slot.width, theme.m_chromeEdge);
}

void FormatTwoDigits(foundation::StaticString<11U>& out, std::uint8_t value) noexcept
{
    const std::uint8_t tens = static_cast<std::uint8_t>(value / 10U);
    const std::uint8_t ones = static_cast<std::uint8_t>(value % 10U);
    (void)out.append_char(static_cast<char>('0' + tens));
    (void)out.append_char(static_cast<char>('0' + ones));
}

} // namespace

bool StatusBarState::operator==(const StatusBarState& other) const noexcept
{
    return m_radioMode == other.m_radioMode && m_rssiBars == other.m_rssiBars &&
           m_signalStale == other.m_signalStale && m_wifiMode == other.m_wifiMode &&
           m_unreadCount == other.m_unreadCount && m_outboxCount == other.m_outboxCount &&
           m_preferOutbox == other.m_preferOutbox && m_hour == other.m_hour &&
           m_minute == other.m_minute && m_batteryPercent == other.m_batteryPercent &&
           m_charging == other.m_charging && m_lowWarning == other.m_lowWarning &&
           m_localeBadge.view() == other.m_localeBadge.view() &&
           m_profileLabel.view() == other.m_profileLabel.view();
}

void StatusBarRenderer::Render(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                               const ThemePalette& theme) noexcept
{
    ClearSlotBackground(canvas, kBarBounds, theme);
    DrawRadioSlot(canvas, state, theme);
    DrawWifiSlot(canvas, state, theme);
    DrawProfileSlot(canvas, state, theme);
    DrawLocaleSlot(canvas, state, theme);
    DrawClockSlot(canvas, state, theme);
    DrawBatterySlot(canvas, state, theme);
}

void StatusBarRenderer::RenderChangedSlots(graphics::Rgb565Canvas& canvas,
                                           const StatusBarState& prev, const StatusBarState& next,
                                           const ThemePalette& theme) noexcept
{
    if (prev.m_radioMode != next.m_radioMode || prev.m_rssiBars != next.m_rssiBars ||
        prev.m_signalStale != next.m_signalStale)
    {
        ClearSlotBackground(canvas, kSlotRadio, theme);
        DrawRadioSlot(canvas, next, theme);
    }
    if (prev.m_wifiMode != next.m_wifiMode)
    {
        ClearSlotBackground(canvas, kSlotWifi, theme);
        DrawWifiSlot(canvas, next, theme);
    }
    if (prev.m_unreadCount != next.m_unreadCount ||
        prev.m_profileLabel.view() != next.m_profileLabel.view())
    {
        ClearSlotBackground(canvas, kSlotProfile, theme);
        DrawProfileSlot(canvas, next, theme);
    }
    if (prev.m_localeBadge.view() != next.m_localeBadge.view())
    {
        ClearSlotBackground(canvas, kSlotLocale, theme);
        DrawLocaleSlot(canvas, next, theme);
    }
    if (prev.m_hour != next.m_hour || prev.m_minute != next.m_minute ||
        prev.m_outboxCount != next.m_outboxCount || prev.m_preferOutbox != next.m_preferOutbox)
    {
        ClearSlotBackground(canvas, kSlotClock, theme);
        DrawClockSlot(canvas, next, theme);
    }
    if (prev.m_batteryPercent != next.m_batteryPercent || prev.m_charging != next.m_charging ||
        prev.m_lowWarning != next.m_lowWarning)
    {
        ClearSlotBackground(canvas, kSlotBattery, theme);
        DrawBatterySlot(canvas, next, theme);
    }
}

graphics::Rectangle StatusBarRenderer::ComputeChangedRect(const StatusBarState& prev,
                                                          const StatusBarState& next) noexcept
{
    graphics::Rectangle dirty{};
    if (prev.m_radioMode != next.m_radioMode || prev.m_rssiBars != next.m_rssiBars ||
        prev.m_signalStale != next.m_signalStale)
    {
        dirty = dirty.bounding_union(kSlotRadio);
    }
    if (prev.m_wifiMode != next.m_wifiMode)
    {
        dirty = dirty.bounding_union(kSlotWifi);
    }
    if (prev.m_unreadCount != next.m_unreadCount ||
        prev.m_profileLabel.view() != next.m_profileLabel.view())
    {
        dirty = dirty.bounding_union(kSlotProfile);
    }
    if (prev.m_localeBadge.view() != next.m_localeBadge.view())
    {
        dirty = dirty.bounding_union(kSlotLocale);
    }
    if (prev.m_hour != next.m_hour || prev.m_minute != next.m_minute ||
        prev.m_outboxCount != next.m_outboxCount || prev.m_preferOutbox != next.m_preferOutbox)
    {
        dirty = dirty.bounding_union(kSlotClock);
    }
    if (prev.m_batteryPercent != next.m_batteryPercent || prev.m_charging != next.m_charging ||
        prev.m_lowWarning != next.m_lowWarning)
    {
        dirty = dirty.bounding_union(kSlotBattery);
    }
    return dirty;
}

void StatusBarRenderer::DrawRadioSlot(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                                      const ThemePalette& theme) noexcept
{
    if (state.m_radioMode == StatusRadioMode::Off)
    {
        (void)graphics::GlyphAtlas::DrawTextAligned(canvas, kSlotRadio.inset(3, 0), "LoRa-",
                                                    theme.m_textMuted, 1U,
                                                    graphics::GlyphAlign::Left);
        return;
    }
    const bool isMeshCore = (state.m_radioMode == StatusRadioMode::MeshCore);
    const graphics::Rectangle pill{2, 2, 20U, 13U};
    const graphics::ColorRgb565 pillFill =
        isMeshCore ? graphics::ColorRgb565::from_raw(0x132CU) : theme.m_readyOk;
    const graphics::ColorRgb565 pillText = isMeshCore ? theme.m_accentLink : ThemePalette::kShadow;
    canvas.FillRoundedRect(pill, pillFill);
    (void)graphics::GlyphAtlas::DrawTextAligned(canvas, pill, isMeshCore ? "MC" : "MT", pillText,
                                                1U, graphics::GlyphAlign::Center);
    if (state.m_signalStale)
    {
        const graphics::Rectangle staleBox{25, 0, 18U, ThemePalette::kStatusBarHeight - 1U};
        (void)graphics::GlyphAtlas::DrawTextAligned(canvas, staleBox, "?", theme.m_pendingAmber, 1U,
                                                    graphics::GlyphAlign::Left);
        return;
    }
    for (std::uint8_t idx = 0U; idx < 4U; ++idx)
    {
        const std::uint16_t barH = static_cast<std::uint16_t>(3U + idx * 3U);
        const std::int16_t barX = static_cast<std::int16_t>(26 + idx * 5);
        const std::int16_t barY = static_cast<std::int16_t>(15 - barH);
        const graphics::ColorRgb565 barColor =
            (idx < state.m_rssiBars) ? theme.m_readyOk : theme.m_chromeEdge;
        canvas.FillRect(graphics::Rectangle{barX, barY, 3U, barH}, barColor);
    }
}

void StatusBarRenderer::DrawWifiSlot(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                                     const ThemePalette& theme) noexcept
{
    std::string_view label = "W-";
    graphics::ColorRgb565 color = theme.m_textMuted;
    if (state.m_wifiMode == StatusWifiMode::Connected)
    {
        label = "W+";
        color = theme.m_readyOk;
    }
    else if (state.m_wifiMode == StatusWifiMode::Error)
    {
        label = "Wx";
        color = theme.m_unreadFill;
    }
    (void)graphics::GlyphAtlas::DrawTextAligned(canvas, kSlotWifi, label, color, 1U,
                                                graphics::GlyphAlign::Center);
}

void StatusBarRenderer::DrawProfileSlot(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                                        const ThemePalette& theme) noexcept
{
    graphics::Rectangle textBox = kSlotProfile.inset(2, 0);
    if (state.m_unreadCount > 0U)
    {
        foundation::StaticString<7U> badge{};
        if (state.m_unreadCount > 99U)
        {
            (void)badge.assign("99+");
        }
        else
        {
            (void)badge.append_unsigned(state.m_unreadCount);
        }
        const std::uint16_t pillW =
            (state.m_unreadCount > 99U) ? 23U : ((state.m_unreadCount > 9U) ? 17U : 12U);
        const graphics::Rectangle pill = textBox.take_right(pillW).inset(0, 2);
        canvas.FillRoundedRect(pill, theme.m_unreadFill);
        (void)graphics::GlyphAtlas::DrawTextAligned(canvas, pill, badge.view(), theme.m_unreadText,
                                                    1U, graphics::GlyphAlign::Center);
    }
    (void)graphics::GlyphAtlas::DrawTextAligned(canvas, textBox, state.m_profileLabel.view(),
                                                theme.m_chromeText, 1U, graphics::GlyphAlign::Left);
}

void StatusBarRenderer::DrawLocaleSlot(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                                       const ThemePalette& theme) noexcept
{
    const graphics::Rectangle badgeBox = kSlotLocale.inset(4, 2);
    canvas.StrokeRoundedRect(badgeBox, theme.m_chromeEdge);
    (void)graphics::GlyphAtlas::DrawTextAligned(canvas, badgeBox, state.m_localeBadge.view(),
                                                theme.m_accentLink, 1U,
                                                graphics::GlyphAlign::Center);
}

void StatusBarRenderer::DrawClockSlot(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                                      const ThemePalette& theme) noexcept
{
    foundation::StaticString<11U> text{};
    graphics::ColorRgb565 color = theme.m_chromeText;
    if (state.m_preferOutbox && state.m_outboxCount > 0U)
    {
        (void)text.assign("↑");
        (void)text.append_unsigned(state.m_outboxCount);
        color = theme.m_pendingAmber;
    }
    else
    {
        FormatTwoDigits(text, static_cast<std::uint8_t>(state.m_hour % 24U));
        (void)text.append_char(':');
        FormatTwoDigits(text, static_cast<std::uint8_t>(state.m_minute % 60U));
    }
    (void)graphics::GlyphAtlas::DrawTextAligned(canvas, kSlotClock, text.view(), color, 1U,
                                                graphics::GlyphAlign::Center);
}

void StatusBarRenderer::DrawBatterySlot(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                                        const ThemePalette& theme) noexcept
{
    const std::uint8_t pct = (state.m_batteryPercent <= 100U) ? state.m_batteryPercent : 100U;
    foundation::StaticString<11U> label{};
    if (state.m_charging)
    {
        (void)label.append_char('+');
    }
    else if (state.m_lowWarning || pct <= 15U)
    {
        (void)label.append_char('!');
    }
    (void)label.append_unsigned(pct);
    (void)label.append_char('%');

    const bool isLow = state.m_lowWarning || (!state.m_charging && pct <= 15U);
    const graphics::ColorRgb565 color =
        isLow ? theme.m_unreadFill : (state.m_charging ? theme.m_readyOk : theme.m_chromeText);

    const graphics::Rectangle iconBox{static_cast<std::int16_t>(kSlotBattery.right() - 18), 4, 14U,
                                      9U};
    canvas.StrokeRect(iconBox, color);
    canvas.FillRect(graphics::Rectangle{static_cast<std::int16_t>(iconBox.right()), 6, 2U, 5U},
                    color);
    const std::uint16_t fillW = static_cast<std::uint16_t>((10U * pct) / 100U);
    if (fillW > 0U)
    {
        canvas.FillRect(
            graphics::Rectangle{static_cast<std::int16_t>(iconBox.left() + 2), 6, fillW, 5U},
            color);
    }

    const graphics::Rectangle pctBox{kSlotBattery.x, kSlotBattery.y,
                                     static_cast<std::uint16_t>(kSlotBattery.width - 21U),
                                     ThemePalette::kStatusBarHeight - 1U};
    (void)graphics::GlyphAtlas::DrawTextAligned(canvas, pctBox, label.view(), color, 1U,
                                                graphics::GlyphAlign::Right);
}

} // namespace gbx::api::user_interface
