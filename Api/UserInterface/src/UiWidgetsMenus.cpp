/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiUserInterface
 * File:   UiWidgetsMenus.cpp
 * Standby rows, grid menu items, list rows, avatars, RSS badges, and popups.
 */
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

#include <algorithm>
#include <array>

#include "gbx/Foundation/Format.hpp"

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

struct AvatarTheme
{
    std::string_view initials;
    std::uint16_t top565;
    std::uint16_t bot565;
    bool onlineDot;
};

constexpr std::array<AvatarTheme, 4U> kTgAvatars{{
    {"A", 0x765EU, 0x12F5U, true},
    {"RC", 0x8657U, 0x134AU, false},
    {"N", 0xE518U, 0x99ACU, false},
    {"", 0x6EBFU, 0x0397U, false},
}};

void DrawTgAvatarCircle(Rgb565Canvas& canvas, std::int32_t cx, std::int32_t cy,
                        std::size_t idx) noexcept
{
    const auto& av = kTgAvatars[idx % kTgAvatars.size()];
    constexpr std::int32_t kR = 14;
    R::FillRoundRect(canvas, cx - kR, cy - kR + 1, kR * 2, kR * 2, kR, R::C565(0x0000U), 64U);
    DrawBevelBox(canvas, cx - kR, cy - kR, kR * 2, kR * 2, kR, R::C565(av.top565),
                 R::C565(av.bot565), R::C565(av.bot565));
    R::FillRoundRect(canvas, cx - 9, cy - kR + 2, 18, 8, 4, R::C565(0xFFFFU), 76U);
    if (!av.initials.empty())
    {
        const F face = (av.initials.size() > 1U) ? F::Bold14 : F::Row17;
        R::DrawTextVertCentered(canvas, cx, cy - 9, 20, av.initials, R::C565(0x0000U), face, 22,
                                A::Center, 100U);
        R::DrawTextVertCentered(canvas, cx, cy - 10, 20, av.initials, R::C565(0xFFFFU), face, 22,
                                A::Center);
    }
    else
    {
        for (std::int32_t d = 0; d < 11; ++d)
        {
            const std::int32_t y0 = cy - 1 - (d * 6) / 11, y1 = cy + 2 + (d * 4) / 11;
            R::FillRect(canvas, cx - 6 + d, y0, 1, y1 - y0, R::C565(0xFFFFU));
        }
        R::DrawLine(canvas, cx - 3, cy + 1, cx + 4, cy - 4, R::C565(0xAEDFU), 2);
    }
    if (av.onlineDot)
    {
        R::FillRoundRect(canvas, cx + 5, cy + 4, 10, 10, 5, R::C565(0xFFFFU));
        R::FillRoundGradV(canvas, cx + 6, cy + 5, 8, 8, 4, R::C565(0xBFEFU), R::C565(0x3480U));
    }
}

void PaintMenuGridItem(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const bool selected = (node.flags & kFlagSelected) != 0;
    const int cx = node.x + 40, cy = node.y + 31, row = node.i2;
    const auto scale = [&](int v) { return (v * node.scaleQ8 + 128) >> 8; };
    R::DrawIconScaled(canvas, node.icon, E72IconSize::S44, cx + scale(node.i0),
                      cy + scale(-8 + row * 2 + node.i1), node.scaleQ8, node.alpha);
    if ((node.flags & kFlagActive) != 0)
    {
        R::DrawIconRotated(canvas, E72IconId::SwirlBadge, E72IconSize::S16, cx + scale(25),
                           cy + scale(-24 + 3 * row), node.angleDeg, node.alpha, node.scaleQ8);
    }
    const int baseline = 28 + (row == 2 ? 5 : row * 2);
    const int limit = row == 2 ? 32 : 29;
    R::DrawGridLabel(canvas, cx, cy + scale(selected ? std::min(baseline, limit) : baseline),
                     tree.TextOf(node.text0), R::C565(selected ? th.selected : th.ink),
                     selected ? F::Bold14 : F::Grid14, node.scaleQ8, node.alpha);
}

void PaintPopupMenu(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const auto* items = static_cast<const std::string_view*>(node.userData);
    if (items == nullptr || node.i0 <= 0 || node.alpha == 0)
    {
        return;
    }
    const int count = node.i0, cursor = std::clamp<int>(node.i1, 0, count - 1);
    const bool options = node.h == 155;
    const int pitch = options || count <= 5 ? 23 : 21;
    const int visible = std::clamp((node.h - 10) / pitch, 1, std::min(count, 6));
    const int first = std::max(0, cursor - visible + 1);
    const int x = node.x, y = node.y;
    const auto old = canvas.ClipRect();
    canvas.SetClipRect(old.intersection({0, 0, 320, 216}));
    R::FillRoundRect(canvas, x, y, node.w, node.h, 2, R::C565(0xFFFF), node.alpha);
    R::FillRectAlpha(canvas, x + 2, y + 2, node.w - 4, node.h - 4, R::C565(th.popup), node.alpha);
    const bool scroll = options || visible < count;
    const int width = node.w - (scroll ? 19 : 8);
    for (int i = 0; i < visible; ++i)
    {
        const int ry = y + (options ? 6 : 5) + pitch * i;
        if (first + i == cursor)
        {
            DrawSelectionCard(canvas, x + 4, ry, width, pitch, th, node.alpha);
        }
        R::DrawText(canvas, x + 11, ry + 18, items[first + i], R::C565(th.selected), F::Title16,
                    width - 10, node.alpha);
    }
    if (scroll)
    {
        const int h = node.h - 18;
        const int len =
            options && visible == count ? 123 : std::max(1, (h * visible + count / 2) / count);
        const int travel = std::max(1, count - visible);
        const int offset = ((h - len) * first + travel / 2) / travel;
        R::FillRoundRect(canvas, x + node.w - 12, y + 5, 6, h, 3, ColorRgb565::from_hex(0x99939A),
                         node.alpha);
        R::FillRoundRect(canvas, x + node.w - 12, y + 5 + offset, 6, len, 3, R::C565(0xFFFF),
                         node.alpha);
    }
    canvas.SetClipRect(old);
}

void PaintTaskCarousel(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    struct TaskEntry
    {
        E72IconId icon;
        std::string_view label;
    };
    const auto* tasks = static_cast<const TaskEntry*>(node.userData);
    const auto count = static_cast<std::size_t>(std::clamp<std::int32_t>(node.i0, 0, 4));
    const auto cursor = static_cast<std::size_t>(std::max<std::int32_t>(node.i1, 0));
    R::FillRectAlpha(canvas, 0, 0, 320, 216, R::C565(0x0000U), 108U);
    R::FillRoundRect(canvas, node.x, node.y, node.w, node.h, 3, R::C565(0xFFFFU));
    R::FillRect(canvas, node.x + 1, node.y + 1, node.w - 2, node.h - 2, R::C565(th.popup));
    R::FillRect(canvas, node.x + 1, node.y + 1, node.w - 2, 24, R::C565(th.base));
    R::DrawTextVertCentered(canvas, node.x + 10, node.y + 1, 24,
                            (node.flags & kFlagUseLightText) != 0U ? "Открытые приложения"
                                                                   : "Open applications",
                            R::C565(0xFFFFU), F::Title16, node.w - 16);
    if (tasks == nullptr)
    {
        return;
    }
    const std::int32_t slotW = (node.w - 12) / 4;
    for (std::size_t i = 0U; i < count; ++i)
    {
        const std::int32_t cx = node.x + 6 + static_cast<std::int32_t>(i) * slotW;
        const std::int32_t cy = node.y + 29;
        if (i == cursor)
        {
            DrawSelectionCard(canvas, cx, cy, slotW - 2, 82, th);
        }
        R::DrawIconScaled(canvas, tasks[i].icon, E72IconSize::S44, cx + (slotW - 2) / 2, cy + 30,
                          233U);
        R::DrawTextVertCentered(canvas, cx + (slotW - 2) / 2, cy + 58, 18, tasks[i].label,
                                R::C565(0x0000U), (i == cursor) ? F::Bold14 : F::Grid14, slotW - 6,
                                A::Center);
    }
}

void PaintListRowTrailing(const UiNode& node, Rgb565Canvas& canvas, std::string_view badge,
                          ColorRgb565 fg, ColorRgb565 subFg, bool tgAvatar, bool hasPill) noexcept
{
    if ((node.flags & kFlagExpanded) != 0U)
    {
        const std::int32_t cx = node.x + node.w - 20, cy = node.y + node.h / 2;
        R::DrawLine(canvas, cx, cy, cx + 4, cy + 4, R::C565(0x4C64U), 2);
        R::DrawLine(canvas, cx + 4, cy + 4, cx + 10, cy - 4, R::C565(0x4C64U), 2);
        return;
    }
    if (tgAvatar)
    {
        if (!badge.empty())
        {
            R::DrawTextVertCentered(canvas, node.x + node.w - 10, node.y + 3, 16, badge, subFg,
                                    F::Small13, 46, A::End);
        }
        if (node.icon == E72IconId::Rss && node.customColor != 0U &&
            (node.flags & kFlagAccent) != 0U && node.i2 == 0)
        {
            R::FillRoundRect(canvas, node.x + node.w - 14, node.y + 7, 7, 7, 3, R::C565(0x4BF6U));
            R::StrokeRoundRect(canvas, node.x + node.w - 14, node.y + 7, 7, 7, 3, R::C565(0x19ECU));
        }
        if (hasPill)
        {
            std::array<char, 8U> pBuf{};
            const std::string_view pTxt = foundation::BufferWriter{pBuf}
                                              .write_u64(static_cast<std::uint64_t>(node.i2))
                                              .view();
            const std::int32_t pw = (pTxt.size() > 1U) ? 20 : 15;
            const std::int32_t px = node.x + node.w - pw - 10, py = node.y + node.h - 19;
            DrawBevelBox(canvas, px, py, pw, 14, 7, R::C565(0x5CB6U), R::C565(0x2B34U),
                         R::C565(0x19F0U));
            R::DrawTextVertCentered(canvas, px + pw / 2, py, 14, pTxt, R::C565(0xFFFFU), F::Small13,
                                    pw - 2, A::Center);
        }
        return;
    }
    if (node.icon == E72IconId::Rss && node.customColor != 0U && (node.flags & kFlagAccent) != 0U &&
        node.i2 == 0)
    {
        R::FillRoundRect(canvas, node.x + node.w - 14, node.y + 7, 7, 7, 3, R::C565(0x4BF6U));
        R::StrokeRoundRect(canvas, node.x + node.w - 14, node.y + 7, 7, 7, 3, R::C565(0x19ECU));
    }
    if (hasPill)
    {
        const std::int32_t px = node.x + node.w - 28, py = node.y + (node.h - 14) / 2;
        DrawBevelBox(canvas, px, py, 20, 14, 7, R::C565(0x5CB6U), R::C565(0x2B34U),
                     R::C565(0x19F0U));
        R::DrawTextVertCentered(canvas, px + 10, py, 14, badge, R::C565(0xFFFFU), F::Small13, 18,
                                A::Center);
    }
    else if (!badge.empty())
    {
        R::DrawTextVertCentered(canvas, node.x + node.w - 10, node.y, node.h, badge, fg, F::Small13,
                                80, A::End);
    }
}

void PaintListRow(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const bool sel = (node.flags & kFlagSelected) != 0U;
    if (sel)
    {
        DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th);
    }
    else if (node.i0 != 0)
    {
        DrawDottedLine(canvas, node.x + 4, node.x + node.w - 4, node.y + node.h - 1,
                       R::C565(th.dots));
    }
    if (node.i1 == 3)
    {
        R::DrawIcon(canvas, node.icon, E72IconSize::S32, node.x + 36, node.y + 2);
        if ((node.flags & kFlagActive) != 0)
        {
            R::DrawIconRotated(canvas, E72IconId::SwirlBadge, E72IconSize::S16, node.x + 78,
                               node.y + 6, node.angleDeg, 255, 208);
        }
        R::DrawText(canvas, node.x + 101, node.y + 25, tree.TextOf(node.text0),
                    R::C565(sel ? th.selected : th.ink), F::Row17, 201);
        return;
    }
    std::int32_t tx = node.x + 10;
    const bool tgAvatar = (node.i1 == 2);
    if (tgAvatar)
    {
        DrawTgAvatarCircle(canvas, node.x + 22, node.y + node.h / 2, node.customColor);
        tx = node.x + 44;
    }
    else if (node.i1 != 0)
    {
        const std::int32_t sz = (node.iconSize == E72IconSize::S16)
                                    ? 16
                                    : ((node.iconSize == E72IconSize::S24) ? 24 : 32);
        if (node.icon == E72IconId::Rss && node.customColor >= 1U && node.customColor <= 5U)
        {
            DrawRssBadgeGlyph(canvas, node.x + 8, node.y + (node.h - 24) / 2, node.customColor);
        }
        else
        {
            R::DrawIcon(canvas, node.icon, node.iconSize, node.x + 8, node.y + (node.h - sz) / 2);
        }
        if ((node.flags & kFlagActive) != 0U)
        {
            R::DrawIconRotated(canvas, E72IconId::SwirlBadge, E72IconSize::S16,
                               node.x + node.w - 18, node.y + node.h / 2, node.angleDeg);
        }
        tx = node.x + sz + 16;
    }
    const bool dark = (node.flags & kFlagDarkBg) != 0U;
    const ColorRgb565 fg = sel ? R::C565(0x0000U) : (dark ? R::C565(0x10A3U) : R::C565(th.ink));
    const ColorRgb565 subFg = sel ? R::C565(0x4A49U) : (dark ? R::C565(0x526BU) : R::C565(th.dots));
    const std::string_view badge = tree.TextOf(node.text1), subtitle = tree.TextOf(node.text2);
    const bool hasPill = (node.flags & kFlagAccent) != 0U && node.i2 > 0;
    const std::int32_t bw =
        tgAvatar ? 48
                 : (hasPill ? 24 : (badge.empty() ? 0 : R::MeasureText(badge, F::Small13) + 12));
    if (!subtitle.empty() && node.h >= 30)
    {
        R::DrawTextVertCentered(canvas, tx, node.y + 3, node.h / 2 - 1, tree.TextOf(node.text0), fg,
                                node.font, node.x + node.w - tx - bw - 8);
        R::DrawTextVertCentered(canvas, tx, node.y + node.h / 2, node.h / 2 - 2, subtitle, subFg,
                                F::Small13, node.x + node.w - tx - (hasPill ? 34 : 12));
    }
    else
    {
        R::DrawTextVertCentered(canvas, tx, node.y, node.h, tree.TextOf(node.text0), fg, node.font,
                                node.x + node.w - tx - bw - 8);
    }
    PaintListRowTrailing(node, canvas, badge, fg, subFg, tgAvatar, hasPill);
}
} // namespace

void PaintMenuNode(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    switch (node.kind)
    {
    case UiNodeKind::VoicemailPill:
        R::FillRoundRect(canvas, node.x, node.y, node.w, node.h, 6, R::C565(th.value));
        R::StrokeRoundRect(canvas, node.x, node.y, node.w, node.h, 6, R::C565(th.ink));
        R::DrawIcon(canvas, E72IconId::VoicemailPill, E72IconSize::S22, node.x + 27, node.y + 1);
        return;
    case UiNodeKind::MenuGridItem:
        return PaintMenuGridItem(tree, node, canvas);
    case UiNodeKind::ListRow:
        return PaintListRow(tree, node, canvas);
    case UiNodeKind::PopupMenu:
        return PaintPopupMenu(node, canvas);
    case UiNodeKind::TaskCarousel:
        return PaintTaskCarousel(node, canvas);
    default:
        return;
    }
}

} // namespace gbx::api::user_interface::tree::detail
