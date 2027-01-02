/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiUserInterface
 * File:   UiWidgetsApps.cpp
 * Mail rows, chat bubbles, input widgets, progress bars, and setting rows.
 */
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

#include "UiWidgetsCalendar.hpp"
#include "UiWidgetsMail.hpp"
#include <algorithm>

namespace gbx::api::user_interface::tree::detail
{
namespace
{

using graphics::ColorRgb565;
using graphics::Rgb565Canvas;
using F = graphics::e72::E72FontFace;
using R = graphics::e72::E72Renderer;
using A = graphics::e72::E72TextAlign;
using graphics::e72::E72IconId;
using graphics::e72::E72IconSize;

void DrawSendPlane(Rgb565Canvas& canvas, std::int32_t cx, std::int32_t cy) noexcept
{
    for (std::int32_t d = 0; d < 16; ++d)
    {
        const std::int32_t y0 = cy - 1 - (d * 7) / 16, y1 = cy + 2 + (d * 6) / 16;
        R::FillRect(canvas, cx - 9 + d, y0, 1, y1 - y0,
                    (d < 8) ? R::C565(0x5CF9U) : R::C565(0x22B1U));
    }
    R::DrawLine(canvas, cx - 4, cy + 1, cx + 6, cy - 5, R::C565(0xCEFDU), 2);
}

void DrawSmallAvatar(Rgb565Canvas& canvas, std::int32_t cx, std::int32_t cy,
                     std::int32_t idx) noexcept
{
    static constexpr std::uint16_t kTop[4]{0x765EU, 0x8657U, 0xE518U, 0x6EBFU};
    static constexpr std::uint16_t kBot[4]{0x12F5U, 0x134AU, 0x99ACU, 0x0397U};
    static constexpr std::string_view kTxt[4]{"A", "RC", "N", "T"};
    const auto i = static_cast<std::size_t>(std::clamp<std::int32_t>(idx, 0, 3));
    DrawBevelBox(canvas, cx - 10, cy - 10, 20, 20, 10, R::C565(kTop[i]), R::C565(kBot[i]),
                 R::C565(kBot[i]));
    R::FillRoundRect(canvas, cx - 6, cy - 8, 12, 5, 2, R::C565(0xFFFFU), 72U);
    R::DrawTextVertCentered(canvas, cx, cy - 8, 16, kTxt[i], R::C565(0xFFFFU), F::Small13, 18,
                            A::Center);
}

void PaintSettingRow(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const bool sel = (node.flags & kFlagSelected) != 0U;
    sel ? DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th)
        : DrawDottedLine(canvas, node.x + 4, node.x + node.w - 4, node.y + node.h - 1,
                         R::C565(th.dots));
    const ColorRgb565 col =
        (sel || (node.flags & kFlagDarkBg) != 0U) ? R::C565(0x0000U) : R::C565(th.ink);
    const int pillW = std::min<int>(142, node.w / 2 - 8);
    const int pillX = node.x + node.w - pillW - 10;
    const int pillY = node.y + (node.h - 22) / 2;
    R::DrawTextVertCentered(canvas, node.x + 12, node.y, node.h, tree.TextOf(node.text0), col,
                            F::Title16, pillX - node.x - 18);
    R::FillRoundRect(canvas, pillX, pillY, pillW, 22, 2,
                     sel ? ColorRgb565::from_hex(0x716970) : R::C565(th.value));
    const auto value = tree.TextOf(node.text1);
    const auto face =
        node.h <= 42 && R::MeasureText(value, F::Title16) > pillW - 10 ? F::Grid14 : F::Title16;
    R::DrawTextVertCentered(canvas, pillX + pillW / 2, pillY, 22, value,
                            R::C565(sel ? 0xFFFF : th.ink), face, pillW - 10, A::Center);
}

void PaintChatBubble(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const bool out = (node.flags & kFlagAccent) != 0U;
    const std::string_view msg = tree.TextOf(node.text2);
    const std::int32_t bw = std::clamp<std::int32_t>(
        R::MeasureText(msg, F::Title16) + (out ? 74 : 56), 106, node.w - 28);
    const std::int32_t bh = node.h - 6, by = node.y + 2;
    const std::int32_t bx = out ? (node.x + node.w - bw - 13) : (node.x + 13);
    const ColorRgb565 top = out ? R::C565(0xEFFFU) : R::C565(0xFFFFU);
    const ColorRgb565 bot = out ? R::C565(0xB69DU) : R::C565(0xEF3EU);
    const ColorRgb565 rim = out ? R::C565(0x21EBU) : R::C565(0x2945U);
    R::FillRoundRect(canvas, bx, by + 2, bw, bh, 5, R::C565(0x0000U), 64U);
    DrawBevelBox(canvas, bx, by, bw, bh, 5, top, bot, rim);
    R::FillRectAlpha(canvas, bx + 4, by + 1, bw - 8, 1, R::C565(0xFFFFU), 192U);
    for (std::int32_t i = 0; i < 6; ++i)
    {
        const std::int32_t tx = out ? (bx + bw - 2 + i) : (bx + 1 - i), ty = by + bh - 8 + i;
        R::FillRect(canvas, tx, ty, 1, std::max<std::int32_t>(6 - i, 1), bot);
        R::FillRect(canvas, tx, ty - 1, 1, 1, rim);
    }
    R::FillRect(canvas, out ? (bx + bw - 2) : (bx - 5), by + bh - 2, 7, 1, rim);
    R::DrawTextVertCentered(canvas, bx + 9, by + 1, bh - 2, msg, R::C565(0x10A3U), F::Title16,
                            bw - (out ? 66 : 48));
    R::DrawTextVertCentered(canvas, bx + bw - (out ? 25 : 8), by + bh - 17, 14,
                            tree.TextOf(node.text1), R::C565(0x4AACU), F::Small13, 36, A::End);
    if (out && !node.i0)
    {
        const ColorRgb565 chk = R::C565(0x1375U);
        const std::int32_t cx = bx + bw - 21, cy = by + bh - 11;
        R::DrawLine(canvas, cx, cy, cx + 3, cy + 3, chk, 1);
        R::DrawLine(canvas, cx + 3, cy + 3, cx + 8, cy - 3, chk, 1);
        R::DrawLine(canvas, cx + 5, cy + 1, cx + 7, cy + 3, chk, 1);
        R::DrawLine(canvas, cx + 7, cy + 3, cx + 12, cy - 3, chk, 1);
    }
}

void PaintChatRow(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    if (node.kind == UiNodeKind::ChatHeader)
    {
        if ((node.flags & kFlagDarkBg) != 0U)
        {
            DrawBevelBox(canvas, node.x, node.y, node.w, node.h, 0, R::C565(0x632CU),
                         R::C565(0x31A7U), R::C565(0x2105U));
            const std::int32_t my = node.y + node.h / 2;
            R::DrawLine(canvas, node.x + 11, my - 5, node.x + 6, my, R::C565(0xEF7EU), 2);
            R::DrawLine(canvas, node.x + 6, my, node.x + 11, my + 5, R::C565(0xEF7EU), 2);
            if (node.i0 >= 0)
                DrawSmallAvatar(canvas, node.x + 27, my, node.i0);
            R::DrawTextVertCentered(canvas, node.x + 44, node.y, node.h, tree.TextOf(node.text0),
                                    R::C565(0xFFFFU), F::Title16, node.w - 108);
            return;
        }
        DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th);
        R::DrawIcon(canvas, node.icon, E72IconSize::S24, node.x + 6, node.y + (node.h - 24) / 2);
        R::DrawTextVertCentered(canvas, node.x + 36, node.y, node.h, tree.TextOf(node.text0),
                                R::C565(0x0000U), F::Bold14, node.w - 178);
        R::DrawTextVertCentered(canvas, node.x + node.w - 10, node.y, node.h,
                                tree.TextOf(node.text1), R::C565(0x2D48U), F::Small13, 146, A::End);
        return;
    }
    if ((node.flags & kFlagExpanded) != 0U)
    {
        return PaintChatBubble(tree, node, canvas);
    }
    if ((node.flags & kFlagActive) != 0U)
    {
        return PaintChatCard(tree, node, canvas);
    }
    const bool selected = (node.flags & kFlagSelected) != 0;
    if (selected)
        DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th);
    const auto ink = R::C565(selected ? th.selected : th.ink);
    R::DrawTextVertCentered(canvas, node.x + 8, node.y + 2, 16, tree.TextOf(node.text0), ink,
                            F::Bold14, node.w - 92);
    R::DrawTextVertCentered(canvas, node.x + node.w - 8, node.y + 2, 16, tree.TextOf(node.text1),
                            R::C565(selected ? th.selected : th.dots), F::Small13, 78, A::End);
    R::DrawTextVertCentered(canvas, node.x + 8, node.y + 18, 18, tree.TextOf(node.text2), ink,
                            F::Title16, node.w - 16);
    DrawDottedLine(canvas, node.x + 6, node.x + node.w - 6, node.y + node.h - 1, R::C565(th.dots));
}

void PaintInputWidget(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const std::string_view val = tree.TextOf(node.text0), hint = tree.TextOf(node.text1);
    const std::string_view suffix = tree.TextOf(node.text2);
    const bool focused = (node.flags & kFlagSelected) != 0U;
    if (node.kind == UiNodeKind::SearchBar)
    {
        R::FillRect(canvas, node.x, node.y, node.w, node.h, R::C565(0xFFFFU));
        R::DrawIcon(canvas, E72IconId::SearchGlass, E72IconSize::S24, node.x + 5,
                    node.y + (node.h - 24) / 2);
        R::StrokeRoundRect(canvas, node.x + 31, node.y + 2, node.w - 74, node.h - 4, 2,
                           focused ? R::C565(th.accent) : R::C565(th.rim));
        const bool showHint = val.empty() && !hint.empty();
        R::DrawTextVertCentered(canvas, node.x + 38, node.y, node.h, showHint ? hint : val,
                                showHint ? R::C565(0x8C71U) : R::C565(0x1082U), F::Title16,
                                node.w - 86);
        R::DrawTextVertCentered(canvas, node.x + node.w - 6, node.y, node.h, "Abc",
                                R::C565(0x1082U), F::Small13, 32, A::End);
        return;
    }
    if ((node.flags & kFlagExpanded) != 0U)
    {
        DrawBevelBox(canvas, node.x + 9, node.y + 1, node.w - 10, node.h - 2, 3, R::C565(0xFFFFU),
                     R::C565(0xE71DU), R::C565(0xAD36U));
        DrawPaperclipGlyph(canvas, node.x + 15, node.y + 4);
        R::DrawTextVertCentered(canvas, node.x + 33, node.y + 1, node.h - 2, val, R::C565(0x1083U),
                                F::Small13, node.w - 46);
        return;
    }
    const bool sendPlane = (node.flags & kFlagAccent) != 0U;
    if (sendPlane)
    {
        DrawBevelBox(canvas, node.x, node.y, node.w, node.h, 0, R::C565(0xFFDFU), R::C565(0xD69BU),
                     R::C565(0x31A7U));
    }
    const std::int32_t boxW = node.w - (sendPlane ? 34 : (suffix.empty() ? 8 : 54)) - 5;
    R::FillRoundRect(canvas, node.x + 5, node.y + 3, boxW, node.h - 6, 2, R::C565(0xFFFFU));
    R::StrokeRoundRect(canvas, node.x + 5, node.y + 3, boxW, node.h - 6, 2,
                       focused ? R::C565(th.accent) : R::C565(0x8410U));
    const bool showHint = val.empty() && !hint.empty();
    R::DrawTextVertCentered(canvas, node.x + 11, node.y + 3, node.h - 6, showHint ? hint : val,
                            showHint ? R::C565(0x8C71U) : R::C565(0x1082U), F::Small13, boxW - 14);
    if (sendPlane)
    {
        DrawSendPlane(canvas, node.x + node.w - 19, node.y + node.h / 2);
    }
    else if (!suffix.empty())
    {
        DrawBevelBox(canvas, node.x + node.w - 48, node.y + 2, 44, node.h - 4, 3, R::C565(0xFFFFU),
                     R::C565(0xD6BAU), R::C565(0x630CU));
        R::DrawTextVertCentered(canvas, node.x + node.w - 26, node.y + 2, node.h - 4, suffix,
                                R::C565(0x1082U), F::Small13, 40, A::Center);
    }
}

void PaintProgressBar(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    std::int32_t bx = node.x + 8, bw = node.w - 16, bh = std::min<int>(node.h, 12),
                 by = node.y + (node.h - bh) / 2;
    if ((node.flags & kFlagExpanded) != 0U && node.h >= 34)
    {
        const bool selected = (node.flags & kFlagSelected) != 0U;
        if (selected)
            DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th);
        else
            DrawBevelBox(canvas, node.x + 4, node.y + 1, node.w - 8, node.h - 2, 4,
                         R::C565(th.metal), R::C565(th.base), R::C565(th.rim));
        const auto ink = R::C565(selected ? th.selected : th.ink);
        const auto title = tree.TextOf(node.text0);
        const int titleW = std::min<int>(R::MeasureText(title, F::Bold14), node.w / 2 - 8);
        R::DrawTextVertCentered(canvas, node.x + 12, node.y + 2, 17, title, ink, F::Bold14, titleW);
        R::DrawTextVertCentered(canvas, node.x + node.w - 12, node.y + 2, 17,
                                tree.TextOf(node.text1), ink, F::Small13, node.w - titleW - 32,
                                A::End);
        bx = node.x + 12, bw = node.w - 24, by = std::max(node.y + 21, node.y + node.h - 18);
        bh = std::min<std::int32_t>(11, node.y + node.h - by - 4);
    }
    DrawBevelBox(canvas, bx, by, bw, bh, 3, R::C565(0x3186U), R::C565(0x4A49U), R::C565(0x18E3U));
    const std::int32_t fillW = std::clamp<std::int32_t>(
        (node.i0 * (bw - 2)) / std::max<std::int32_t>(node.i1, 1), 0, bw - 2);
    if (fillW > 0)
    {
        const bool amber = (node.flags & kFlagAccent) != 0U;
        R::FillRoundGradV(canvas, bx + 1, by + 1, fillW, bh - 2, 2,
                          amber ? R::C565(0xFE4CU) : R::C565(th.sheen),
                          amber ? R::C565(0xC342U) : R::C565(th.accent));
    }
    if ((node.flags & kFlagActive) != 0U)
    {
        for (std::int32_t tx = bx + 14; tx < bx + bw - 4; tx += 14)
        {
            R::FillRect(canvas, tx, by + 1, 1, bh - 2, R::C565(0x18E3U));
        }
    }
}

} // namespace

void PaintAppNode(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    switch (node.kind)
    {
    case UiNodeKind::CalendarGrid:
        if ((node.flags & kFlagAbsolute) && node.userData)
        {
            return organizer::Calendar(node, canvas);
        }
        return PaintViewportNode(tree, node, canvas);
    case UiNodeKind::Label:
    {
        if ((node.flags & kFlagAccent) && node.font == F::Row17)
        {
            return organizer::Contact(tree, node, canvas);
        }
        const ColorRgb565 col =
            (node.customColor != 0U)
                ? R::C565(node.customColor)
                : ((node.flags & kFlagDarkBg) != 0U ? R::C565(0x0000U) : R::C565(th.ink));
        const int inset = (node.flags & kFlagActive) ? 10 : 0;
        if (inset)
        {
            R::FillRoundRect(canvas, node.x, node.y + node.h / 2 - 4, 8, 8, 4, R::C565(0x76E6U));
            R::StrokeRoundRect(canvas, node.x, node.y + node.h / 2 - 4, 8, 8, 4, R::C565(0x1941U));
        }
        const int width = node.w - inset;
        if (width <= 0)
            return;
        const int offset = node.align == A::Center ? width / 2 : (node.align == A::End ? width : 0);
        R::DrawTextVertCentered(canvas, node.x + inset + offset, node.y, node.h,
                                tree.TextOf(node.text0), col, node.font, width, node.align,
                                node.alpha);
        return;
    }
    case UiNodeKind::Icon:
        if (node.icon == E72IconId::Contacts && (node.flags & kFlagExpanded))
        {
            return organizer::Avatar(node, canvas);
        }
        if ((node.flags & kFlagAccent) != 0)
        {
            return PaintChromeNode(tree, node, canvas);
        }
        return R::DrawIcon(canvas, node.icon, node.iconSize, node.x, node.y, node.alpha);
    case UiNodeKind::SettingRow:
        if (node.h >= 54 || (node.h >= 47 && (node.flags & kFlagAccent) != 0U))
        {
            return PaintChromeNode(tree, node, canvas);
        }
        return PaintSettingRow(tree, node, canvas);
    case UiNodeKind::MailFilterBar:
        return mail::Filter(tree, node, canvas);
    case UiNodeKind::MailGroupHeader:
    case UiNodeKind::MailItemRow:
        return mail::Row(tree, node, canvas);
    case UiNodeKind::ChatHeader:
    case UiNodeKind::ChatMessage:
        return PaintChatRow(tree, node, canvas);
    case UiNodeKind::SearchBar:
        if (node.flags & kFlagAccent)
        {
            return organizer::Search(tree, node, canvas);
        }
        return PaintInputWidget(tree, node, canvas);
    case UiNodeKind::TextInput:
        if ((node.flags & (kFlagAbsolute | kFlagActive)) == (kFlagAbsolute | kFlagActive))
        {
            return node.icon == E72IconId::Messaging ? mail::Sms(tree, node, canvas)
                                                     : mail::Editor(tree, node, canvas);
        }
        return PaintInputWidget(tree, node, canvas);
    case UiNodeKind::ProgressBar:
        return PaintProgressBar(tree, node, canvas);
    case UiNodeKind::MusicDeckCard:
        return PaintE72MusicDeck(tree, node, canvas);
    default:
        return PaintViewportNode(tree, node, canvas);
    }
}

} // namespace gbx::api::user_interface::tree::detail
