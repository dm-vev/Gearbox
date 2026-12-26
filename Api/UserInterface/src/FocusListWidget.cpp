/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   FocusListWidget.cpp
 *
 * Implementation of focus-driven scrollable list widget layout and rendering.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include "gbx/Api/UserInterface/FocusListWidget.hpp"

#include "gbx/Api/Graphics/GlyphAtlas.hpp"

namespace gbx::api::user_interface
{

FocusListWidget::FocusListWidget(const graphics::Rectangle& bounds) noexcept
    : m_bounds(bounds)
{
}

void FocusListWidget::SetBounds(const graphics::Rectangle& bounds) noexcept
{
    m_bounds = bounds;
    EnsureVisible();
}

void FocusListWidget::Clear() noexcept
{
    m_itemCount = 0U;
    m_selectedIndex = 0U;
    m_topIndex = 0U;
}

bool FocusListWidget::AddItem(std::string_view titleUtf8, std::string_view subtitleUtf8,
                              std::string_view metaUtf8, std::uint16_t unreadCount) noexcept
{
    if (m_itemCount >= kMaxItems)
    {
        return false;
    }
    FocusListItem& item = m_items[m_itemCount++];
    (void)item.m_title.assign(titleUtf8);
    (void)item.m_subtitle.assign(subtitleUtf8);
    (void)item.m_meta.assign(metaUtf8);
    item.m_unreadCount = unreadCount;
    return true;
}

std::size_t FocusListWidget::VisibleRowCount() const noexcept
{
    const std::size_t rows = m_bounds.height / ThemePalette::kListRowHeight;
    return (rows == 0U) ? 1U : rows;
}

graphics::Rectangle FocusListWidget::MoveFocus(std::int32_t delta) noexcept
{
    if (m_itemCount == 0U || delta == 0)
    {
        return graphics::Rectangle{};
    }
    const std::int32_t maxIdx = static_cast<std::int32_t>(m_itemCount - 1U);
    const std::int32_t next = static_cast<std::int32_t>(m_selectedIndex) + delta;
    const std::size_t clamped = (next < 0) ? 0U
                                           : ((next > maxIdx) ? static_cast<std::size_t>(maxIdx)
                                                              : static_cast<std::size_t>(next));
    return SelectIndex(clamped);
}

graphics::Rectangle FocusListWidget::SelectIndex(std::size_t index) noexcept
{
    if (m_itemCount == 0U)
    {
        return graphics::Rectangle{};
    }
    const std::size_t clamped = (index >= m_itemCount) ? (m_itemCount - 1U) : index;
    if (clamped == m_selectedIndex)
    {
        return graphics::Rectangle{};
    }
    const std::size_t prevSelected = m_selectedIndex;
    const std::size_t prevTop = m_topIndex;
    m_selectedIndex = clamped;
    EnsureVisible();
    if (m_topIndex != prevTop)
    {
        return m_bounds;
    }
    const std::size_t visible = VisibleRowCount();
    graphics::Rectangle dirty{};
    if (prevSelected >= m_topIndex && (prevSelected - m_topIndex) < visible)
    {
        dirty = dirty.bounding_union(RowRect(prevSelected - m_topIndex));
    }
    if (m_selectedIndex >= m_topIndex && (m_selectedIndex - m_topIndex) < visible)
    {
        dirty = dirty.bounding_union(RowRect(m_selectedIndex - m_topIndex));
    }
    return dirty;
}

void FocusListWidget::Render(graphics::Rgb565Canvas& canvas,
                             const ThemePalette& theme) const noexcept
{
    if (m_bounds.is_empty())
    {
        return;
    }
    const graphics::Rectangle prevClip = canvas.ClipRect();
    canvas.SetClipRect(prevClip.intersection(m_bounds));
    canvas.FillRect(m_bounds, theme.m_background);

    const std::size_t visible = VisibleRowCount();
    for (std::size_t slot = 0U; slot < visible; ++slot)
    {
        const std::size_t idx = m_topIndex + slot;
        if (idx >= m_itemCount)
        {
            break;
        }
        RenderRow(canvas, idx, theme);
    }
    DrawScrollbar(canvas, theme);
    canvas.SetClipRect(prevClip);
}

void FocusListWidget::RenderRow(graphics::Rgb565Canvas& canvas, std::size_t index,
                                const ThemePalette& theme) const noexcept
{
    const std::size_t visible = VisibleRowCount();
    if (index >= m_itemCount || index < m_topIndex || (index - m_topIndex) >= visible)
    {
        return;
    }
    const graphics::Rectangle row = RowRect(index - m_topIndex);
    const bool focused = (index == m_selectedIndex);
    const FocusListItem& item = m_items[index];

    if (focused)
    {
        canvas.FillGradientV(row, theme.m_focusTop, theme.m_focusBottom);
        canvas.StrokeRect(row, theme.m_focusBorder);
        canvas.DrawHLine(row.left() + 1, row.top() + 1, row.width - 2U, theme.m_focusGlint);
    }
    else
    {
        canvas.FillRect(row, theme.m_background);
        canvas.DrawHLine(row.left(), row.bottom() - 1, row.width, theme.m_divider);
    }

    const std::uint16_t scrollReserve =
        (m_itemCount > visible) ? static_cast<std::uint16_t>(ThemePalette::kScrollbarWidth + 2U)
                                : 0U;
    const std::int16_t padX = static_cast<std::int16_t>(ThemePalette::kListPaddingX);
    const std::int16_t textRight = static_cast<std::int16_t>(row.right() - 7 - scrollReserve);
    const std::uint16_t innerW = (textRight > row.left() + padX)
                                     ? static_cast<std::uint16_t>(textRight - row.left() - padX)
                                     : 0U;
    const graphics::ColorRgb565 titleColor = focused ? theme.m_focusText : theme.m_textPrimary;
    const graphics::ColorRgb565 subColor = focused ? theme.m_focusText : theme.m_textMuted;

    const graphics::Rectangle titleBox{static_cast<std::int16_t>(row.left() + padX),
                                       static_cast<std::int16_t>(row.top() + 4), innerW, 12U};
    const graphics::Rectangle subBox{static_cast<std::int16_t>(row.left() + padX),
                                     static_cast<std::int16_t>(row.top() + 19), innerW, 12U};

    graphics::Rectangle leftTitleBox = titleBox;
    if (!item.m_meta.empty())
    {
        const std::uint16_t metaW = static_cast<std::uint16_t>(
            graphics::GlyphAtlas::MeasureTextWidth(item.m_meta.view(), 1U) + 4U);
        const std::uint16_t clampedMetaW = (metaW < titleBox.width) ? metaW : titleBox.width;
        leftTitleBox.width = static_cast<std::uint16_t>(titleBox.width - clampedMetaW);
        (void)graphics::GlyphAtlas::DrawTextAligned(canvas, titleBox, item.m_meta.view(), subColor,
                                                    1U, graphics::GlyphAlign::Right);
    }
    (void)graphics::GlyphAtlas::DrawTextAligned(canvas, leftTitleBox, item.m_title.view(),
                                                titleColor, 1U, graphics::GlyphAlign::Left);

    graphics::Rectangle leftSubBox = subBox;
    if (item.m_unreadCount > 0U)
    {
        const std::uint16_t pillW =
            (item.m_unreadCount > 99U) ? 28U : ((item.m_unreadCount > 9U) ? 22U : 16U);
        leftSubBox.width =
            (pillW < subBox.width) ? static_cast<std::uint16_t>(subBox.width - pillW) : 0U;
        DrawUnreadPill(canvas, subBox, item.m_unreadCount, theme);
    }
    (void)graphics::GlyphAtlas::DrawTextAligned(canvas, leftSubBox, item.m_subtitle.view(),
                                                subColor, 1U, graphics::GlyphAlign::Left);
}

graphics::Rectangle FocusListWidget::RowRect(std::size_t visibleSlot) const noexcept
{
    const std::int16_t rowY = static_cast<std::int16_t>(
        m_bounds.top() + static_cast<std::int32_t>(visibleSlot * ThemePalette::kListRowHeight));
    return graphics::Rectangle{m_bounds.x, rowY, m_bounds.width, ThemePalette::kListRowHeight};
}

void FocusListWidget::EnsureVisible() noexcept
{
    const std::size_t visible = VisibleRowCount();
    if (m_selectedIndex < m_topIndex)
    {
        m_topIndex = m_selectedIndex;
    }
    else if (m_selectedIndex >= m_topIndex + visible)
    {
        m_topIndex = m_selectedIndex - visible + 1U;
    }
}

void FocusListWidget::DrawUnreadPill(graphics::Rgb565Canvas& canvas,
                                     const graphics::Rectangle& subBox, std::uint16_t unreadCount,
                                     const ThemePalette& theme) const noexcept
{
    foundation::StaticString<7U> badge{};
    if (unreadCount > 99U)
    {
        (void)badge.assign("99+");
    }
    else
    {
        (void)badge.append_unsigned(unreadCount);
    }
    const std::uint16_t pillW = (unreadCount > 99U) ? 24U : ((unreadCount > 9U) ? 18U : 12U);
    const std::int16_t pillX = static_cast<std::int16_t>(subBox.right() - pillW);
    const graphics::Rectangle pill{pillX, subBox.y, pillW, 11U};
    canvas.FillRoundedRect(pill, theme.m_unreadFill);
    (void)graphics::GlyphAtlas::DrawTextAligned(canvas, pill, badge.view(), theme.m_unreadText, 1U,
                                                graphics::GlyphAlign::Center);
}

void FocusListWidget::DrawScrollbar(graphics::Rgb565Canvas& canvas,
                                    const ThemePalette& theme) const noexcept
{
    const std::size_t visible = VisibleRowCount();
    if (m_itemCount <= visible || m_bounds.height < ThemePalette::kScrollbarMinThumb)
    {
        return;
    }
    const std::int16_t barX =
        static_cast<std::int16_t>(m_bounds.right() - ThemePalette::kScrollbarWidth);
    canvas.FillRect(
        graphics::Rectangle{barX, m_bounds.y, ThemePalette::kScrollbarWidth, m_bounds.height},
        theme.m_tabSurface);

    const std::uint32_t rawThumbH =
        (static_cast<std::uint32_t>(m_bounds.height) * static_cast<std::uint32_t>(visible)) /
        static_cast<std::uint32_t>(m_itemCount);
    const std::uint16_t thumbH = (rawThumbH < ThemePalette::kScrollbarMinThumb)
                                     ? ThemePalette::kScrollbarMinThumb
                                     : static_cast<std::uint16_t>(rawThumbH);
    const std::size_t maxTop = m_itemCount - visible;
    const std::uint16_t travel = static_cast<std::uint16_t>(m_bounds.height - thumbH);
    const std::int16_t thumbY = static_cast<std::int16_t>(
        m_bounds.top() + static_cast<std::int32_t>((travel * m_topIndex) / maxTop));
    canvas.FillRect(graphics::Rectangle{barX, thumbY, ThemePalette::kScrollbarWidth, thumbH},
                    theme.m_accentLink);
}

} // namespace gbx::api::user_interface
