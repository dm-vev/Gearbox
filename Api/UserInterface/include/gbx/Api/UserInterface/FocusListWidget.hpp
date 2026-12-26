/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   FocusListWidget.hpp
 *
 * Focus-driven scrollable list widget for compact embedded displays.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/UserInterface/ThemePalette.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::api::user_interface
{

/// @brief Fixed-capacity display row entry stored inside `FocusListWidget`.
struct FocusListItem
{
    foundation::StaticString<47U> m_title{};
    foundation::StaticString<47U> m_subtitle{};
    foundation::StaticString<15U> m_meta{};
    std::uint16_t m_unreadCount{0U};
};

/// @brief Fixed-capacity scrollable list widget with focus gradient cursor, unread pill,
///        and 3 px scrollbar per DESIGN_SYSTEM.md §2 & §3.
class FocusListWidget
{
public:
    static constexpr std::size_t kMaxItems = 32U;
    static constexpr graphics::Rectangle kDefaultBounds{0, 44, ThemePalette::kDisplayWidth,
                                                        ThemePalette::kWorkspaceHeight};

    constexpr FocusListWidget() noexcept = default;
    explicit FocusListWidget(const graphics::Rectangle& bounds) noexcept;

    void SetBounds(const graphics::Rectangle& bounds) noexcept;
    void Clear() noexcept;
    [[nodiscard]] bool AddItem(std::string_view titleUtf8, std::string_view subtitleUtf8,
                               std::string_view metaUtf8, std::uint16_t unreadCount = 0U) noexcept;

    [[nodiscard]] std::size_t ItemCount() const noexcept { return m_itemCount; }
    [[nodiscard]] std::size_t SelectedIndex() const noexcept { return m_selectedIndex; }
    [[nodiscard]] std::size_t TopIndex() const noexcept { return m_topIndex; }
    [[nodiscard]] std::size_t VisibleRowCount() const noexcept;
    [[nodiscard]] const graphics::Rectangle& Bounds() const noexcept { return m_bounds; }

    // Moves focus by delta rows, scrolls viewport at edges, and returns the damaged rectangle.
    [[nodiscard]] graphics::Rectangle MoveFocus(std::int32_t delta) noexcept;
    [[nodiscard]] graphics::Rectangle SelectIndex(std::size_t index) noexcept;

    void Render(graphics::Rgb565Canvas& canvas, const ThemePalette& theme) const noexcept;
    void RenderRow(graphics::Rgb565Canvas& canvas, std::size_t index,
                   const ThemePalette& theme) const noexcept;

private:
    [[nodiscard]] graphics::Rectangle RowRect(std::size_t visibleSlot) const noexcept;
    void EnsureVisible() noexcept;
    void DrawUnreadPill(graphics::Rgb565Canvas& canvas, const graphics::Rectangle& subBox,
                        std::uint16_t unreadCount, const ThemePalette& theme) const noexcept;
    void DrawScrollbar(graphics::Rgb565Canvas& canvas, const ThemePalette& theme) const noexcept;

    graphics::Rectangle m_bounds{kDefaultBounds};
    std::array<FocusListItem, kMaxItems> m_items{};
    std::size_t m_itemCount{0U};
    std::size_t m_selectedIndex{0U};
    std::size_t m_topIndex{0U};
};

} // namespace gbx::api::user_interface
