/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   StatusBarRenderer.hpp
 *
 * Renderer for the persistent top status bar across themed UI views.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/UserInterface/ThemePalette.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::api::user_interface
{

/// @brief Active radio protocol badge shown in the top-left status bar slot.
enum class StatusRadioMode : std::uint8_t
{
    Off = 0U,
    MeshCore = 1U,
    Meshtastic = 2U,
};

/// @brief Wi-Fi link indicator state shown in the status bar.
enum class StatusWifiMode : std::uint8_t
{
    Sleeping = 0U,
    Connected = 1U,
    Error = 2U,
};

/// @brief Snapshot of all status-bar indicators compared across frames for partial redraws.
struct StatusBarState
{
    StatusRadioMode m_radioMode{StatusRadioMode::MeshCore};
    std::uint8_t m_rssiBars{3U};
    bool m_signalStale{false};
    StatusWifiMode m_wifiMode{StatusWifiMode::Sleeping};
    std::uint16_t m_unreadCount{0U};
    std::uint16_t m_outboxCount{0U};
    bool m_preferOutbox{false};
    std::uint8_t m_hour{12U};
    std::uint8_t m_minute{0U};
    std::uint8_t m_batteryPercent{100U};
    bool m_charging{false};
    bool m_lowWarning{false};
    foundation::StaticString<7U> m_localeBadge{"EN"};
    foundation::StaticString<15U> m_profileLabel{"Normal"};

    [[nodiscard]] bool operator==(const StatusBarState& other) const noexcept;
};

// Renders the stationary 320x18 top status bar per DESIGN_SYSTEM.md §2 & §6:
// time, radio pill, Wi-Fi state, profile + unread pill, locale badge, and battery.
class StatusBarRenderer
{
public:
    static constexpr graphics::Rectangle kBarBounds{0, 0, ThemePalette::kDisplayWidth,
                                                    ThemePalette::kStatusBarHeight};
    static constexpr graphics::Rectangle kSlotRadio{0, 0, 60U, ThemePalette::kStatusBarHeight};
    static constexpr graphics::Rectangle kSlotWifi{60, 0, 24U, ThemePalette::kStatusBarHeight};
    static constexpr graphics::Rectangle kSlotProfile{84, 0, 86U, ThemePalette::kStatusBarHeight};
    static constexpr graphics::Rectangle kSlotLocale{170, 0, 36U, ThemePalette::kStatusBarHeight};
    static constexpr graphics::Rectangle kSlotClock{206, 0, 41U, ThemePalette::kStatusBarHeight};
    static constexpr graphics::Rectangle kSlotBattery{247, 0, 73U, ThemePalette::kStatusBarHeight};

    StatusBarRenderer() = delete;

    static void Render(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                       const ThemePalette& theme) noexcept;

    static void RenderChangedSlots(graphics::Rgb565Canvas& canvas, const StatusBarState& prev,
                                   const StatusBarState& next, const ThemePalette& theme) noexcept;

    [[nodiscard]] static graphics::Rectangle
    ComputeChangedRect(const StatusBarState& prev, const StatusBarState& next) noexcept;

private:
    static void DrawRadioSlot(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                              const ThemePalette& theme) noexcept;
    static void DrawWifiSlot(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                             const ThemePalette& theme) noexcept;
    static void DrawProfileSlot(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                                const ThemePalette& theme) noexcept;
    static void DrawLocaleSlot(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                               const ThemePalette& theme) noexcept;
    static void DrawClockSlot(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                              const ThemePalette& theme) noexcept;
    static void DrawBatterySlot(graphics::Rgb565Canvas& canvas, const StatusBarState& state,
                                const ThemePalette& theme) noexcept;
};

} // namespace gbx::api::user_interface
