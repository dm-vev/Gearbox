#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

#include <algorithm>

namespace gbx::api::user_interface::tree::detail
{
namespace
{

using graphics::ColorRgb565;
using graphics::Rgb565Canvas;
using graphics::e72::E72FontFace;
using graphics::e72::E72IconId;
using graphics::e72::E72IconSize;
using graphics::e72::E72Renderer;
using graphics::e72::E72TextAlign;

void PaintMenuGridItem(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const bool cardShown = (node.flags & kFlagSelected) != 0U;
    if (cardShown && (node.flags & kFlagAccent) == 0U)
    {
        DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th, node.alpha);
    }
    const std::int32_t iconCx = node.x + node.w / 2 + node.i0;
    const std::int32_t iconCy = node.y + 23 + node.i1;
    E72Renderer::DrawIconScaled(canvas, node.icon, E72IconSize::S44, iconCx, iconCy, node.scaleQ8,
                                node.alpha);
    if ((node.flags & kFlagActive) != 0U && node.alpha >= 170U)
    {
        E72Renderer::DrawIconRotated(canvas, E72IconId::SwirlBadge, E72IconSize::S16, iconCx + 21,
                                     iconCy - 14, node.angleDeg, node.alpha);
    }
    const ColorRgb565 fg = cardShown ? E72Renderer::C565(0x0000U) : E72Renderer::C565(th.ink);
    E72Renderer::DrawTextVertCentered(canvas, iconCx, iconCy + 21, 16, tree.TextOf(node.text0), fg,
                                      cardShown ? E72FontFace::Bold14 : E72FontFace::Grid14, 76,
                                      E72TextAlign::Center, node.alpha);
}

void PaintPopupMenu(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const auto* items = static_cast<const std::string_view*>(node.userData);
    const auto count = static_cast<std::size_t>(std::max<std::int32_t>(node.i0, 0));
    const auto cursor = static_cast<std::size_t>(std::max<std::int32_t>(node.i1, 0));
    E72Renderer::FillRectAlpha(canvas, 0, 0, 320, 216, E72Renderer::C565(0x0000U),
                               static_cast<std::uint8_t>((node.alpha * 78U) / 255U));
    E72Renderer::FillRoundRect(canvas, node.x, node.y, node.w, node.h, 3,
                               E72Renderer::C565(0xFFFFU), node.alpha);
    E72Renderer::FillRectAlpha(canvas, node.x + 2, node.y + 2, node.w - 4, node.h - 4,
                               E72Renderer::C565(th.popup), node.alpha);
    if (items == nullptr)
    {
        return;
    }
    const std::size_t vis = std::min<std::size_t>(count, 7U);
    const std::size_t first = (cursor >= vis) ? (cursor - vis + 1U) : 0U;
    E72Renderer::FillRoundRect(canvas, node.x + 2, node.y + 2, node.w, node.h, 4,
                               E72Renderer::C565(0x0000U),
                               static_cast<std::uint8_t>((node.alpha * 100U) / 255U));
    E72Renderer::FillRoundRect(canvas, node.x, node.y, node.w, node.h, 4,
                               E72Renderer::C565(th.popup), node.alpha);
    E72Renderer::StrokeRoundRect(canvas, node.x, node.y, node.w, node.h, 4,
                                 E72Renderer::C565(th.rim), node.alpha);
    E72Renderer::FillRoundGradV(canvas, node.x + 2, node.y + 2, node.w - 4, node.h - 4, 3,
                                E72Renderer::C565(0xFFDFU), E72Renderer::C565(th.bottom),
                                node.alpha);
    if (items == nullptr)
    {
        return;
    }
    const std::int32_t rowH = (count > 5U) ? 21 : 23;
    for (std::size_t r = 0U; r < vis; ++r)
    {
        const std::size_t idx = first + r;
        const std::int32_t ry = node.y + 5 + static_cast<std::int32_t>(r) * rowH;
        if (idx == cursor)
        {
            DrawSelectionCard(canvas, node.x + 4, ry, node.w - 8, rowH, th, node.alpha);
        }
        else if (r + 1U < vis && idx + 1U != cursor)
        {
            DrawDottedLine(canvas, node.x + 8, node.x + node.w - 8, ry + rowH - 1,
                           E72Renderer::C565(0xC618U));
        }
        E72Renderer::DrawTextVertCentered(
            canvas, node.x + 12, ry, rowH, items[idx], E72Renderer::C565(0x0000U),
            (idx == cursor) ? E72FontFace::Bold14 : E72FontFace::Small13, node.w - 22,
            E72TextAlign::Start, node.alpha);
    }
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
    E72Renderer::FillRectAlpha(canvas, 0, 0, 320, 216, E72Renderer::C565(0x0000U), 108U);
    E72Renderer::FillRoundRect(canvas, node.x, node.y, node.w, node.h, 3,
                               E72Renderer::C565(0xFFFFU));
    E72Renderer::FillRect(canvas, node.x + 1, node.y + 1, node.w - 2, node.h - 2,
                          E72Renderer::C565(th.popup));
    E72Renderer::FillRect(canvas, node.x + 1, node.y + 1, node.w - 2, 24,
                          E72Renderer::C565(th.base));
    E72Renderer::DrawTextVertCentered(
        canvas, node.x + 10, node.y + 1, 24,
        (node.flags & kFlagUseLightText) != 0U ? "Открытые приложения" : "Open applications",
        E72Renderer::C565(0xFFFFU), E72FontFace::Title16, node.w - 16);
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
        // Full crisp 40x40 icons scaled from 44x44 master (Q8: 233 = 40/44 * 256).
        E72Renderer::DrawIconScaled(canvas, tasks[i].icon, E72IconSize::S44, cx + (slotW - 2) / 2,
                                    cy + 30, 233U);
        E72Renderer::DrawTextVertCentered(canvas, cx + (slotW - 2) / 2, cy + 58, 18, tasks[i].label,
                                          E72Renderer::C565(0x0000U),
                                          (i == cursor) ? E72FontFace::Bold14 : E72FontFace::Grid14,
                                          slotW - 6, E72TextAlign::Center);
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
                       E72Renderer::C565(th.dots));
    }
    std::int32_t tx = node.x + 10;
    if (node.i1 != 0)
    {
        const std::int32_t sz = (node.iconSize == E72IconSize::S16)
                                    ? 16
                                    : ((node.iconSize == E72IconSize::S24) ? 24 : 32);
        E72Renderer::DrawIcon(canvas, node.icon, node.iconSize, node.x + 8,
                              node.y + (node.h - sz) / 2);
        if ((node.flags & kFlagActive) != 0U)
        {
            E72Renderer::DrawIconRotated(canvas, E72IconId::SwirlBadge, E72IconSize::S16,
                                         node.x + node.w - 18, node.y + node.h / 2, node.angleDeg);
        }
        tx = node.x + sz + 16;
    }
    const ColorRgb565 fg = sel ? E72Renderer::C565(0x0000U)
                               : ((node.flags & kFlagDarkBg) != 0U ? E72Renderer::C565(0x0000U)
                                                                   : E72Renderer::C565(th.ink));
    const ColorRgb565 subFg = sel ? E72Renderer::C565(0x4A49U)
                                  : ((node.flags & kFlagDarkBg) != 0U ? E72Renderer::C565(0x52AAU)
                                                                      : E72Renderer::C565(th.dots));
    const std::string_view badge = tree.TextOf(node.text1);
    const std::string_view subtitle = tree.TextOf(node.text2);
    const bool hasPill = (node.flags & kFlagAccent) != 0U && node.i2 > 0;
    const std::int32_t bw =
        hasPill
            ? 24
            : (badge.empty() ? 0 : (E72Renderer::MeasureText(badge, E72FontFace::Small13) + 12));
    if (!subtitle.empty() && node.h >= 30)
    {
        E72Renderer::DrawTextVertCentered(canvas, tx, node.y + 3, node.h / 2 - 1,
                                          tree.TextOf(node.text0), fg, node.font,
                                          node.x + node.w - tx - bw - 8);
        E72Renderer::DrawTextVertCentered(canvas, tx, node.y + node.h / 2, node.h / 2 - 2, subtitle,
                                          subFg, E72FontFace::Small13,
                                          node.x + node.w - tx - bw - 8);
    }
    else
    {
        E72Renderer::DrawTextVertCentered(canvas, tx, node.y, node.h, tree.TextOf(node.text0), fg,
                                          node.font, node.x + node.w - tx - bw - 8);
    }
    if ((node.flags & kFlagExpanded) != 0U)
    {
        const std::int32_t cx = node.x + node.w - 20;
        const std::int32_t cy = node.y + node.h / 2;
        E72Renderer::DrawLine(canvas, cx, cy, cx + 4, cy + 4, E72Renderer::C565(0x4C64U), 2);
        E72Renderer::DrawLine(canvas, cx + 4, cy + 4, cx + 10, cy - 4, E72Renderer::C565(0x4C64U),
                              2);
    }
    else if (hasPill)
    {
        const std::int32_t px = node.x + node.w - 28;
        const std::int32_t py = node.y + (node.h - 14) / 2;
        DrawBevelBox(canvas, px, py, 20, 14, 7, E72Renderer::C565(0x5CB6U),
                     E72Renderer::C565(0x2B34U), E72Renderer::C565(0x19F0U));
        E72Renderer::DrawTextVertCentered(canvas, px + 10, py, 14, badge,
                                          E72Renderer::C565(0xFFFFU), E72FontFace::Small13, 18,
                                          E72TextAlign::Center);
    }
    else if (!badge.empty())
    {
        E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 10, node.y, node.h, badge, fg,
                                          E72FontFace::Small13, 80, E72TextAlign::End);
    }
}

} // namespace

void PaintMenuNode(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    switch (node.kind)
    {
    case UiNodeKind::StandbyShortcut:
        if ((node.flags & kFlagSelected) != 0U)
        {
            DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th);
        }
        else
        {
            E72Renderer::FillRoundRect(canvas, node.x + 1, node.y + 1, node.w - 2, node.h - 2, 2,
                                       E72Renderer::C565(th.slot), 215U);
        }
        E72Renderer::DrawIcon(canvas, node.icon, E72IconSize::S32, node.x + (node.w - 32) / 2,
                              node.y + (node.h - 32) / 2);
        break;
    case UiNodeKind::StandbyRow:
        DrawDottedLine(canvas, node.x, node.x + node.w, node.y - 1, E72Renderer::C565(th.dots));
        if ((node.flags & kFlagSelected) != 0U)
        {
            DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th);
        }
        E72Renderer::DrawIcon(canvas, node.icon, E72IconSize::S16, node.x + 4,
                              node.y + (node.h - 16) / 2);
        E72Renderer::DrawTextVertCentered(
            canvas, node.x + 26, node.y, node.h, tree.TextOf(node.text0),
            (node.flags & kFlagSelected) != 0U ? E72Renderer::C565(0x0000U)
                                               : E72Renderer::C565(th.ink),
            E72FontFace::Title16, node.w - 32);
        break;
    case UiNodeKind::VoicemailPill:
        E72Renderer::FillRoundRect(canvas, node.x, node.y, node.w, node.h, 6,
                                   E72Renderer::C565(th.value));
        E72Renderer::StrokeRoundRect(canvas, node.x, node.y, node.w, node.h, 6,
                                     E72Renderer::C565(th.ink));
        E72Renderer::DrawIconScaled(canvas, E72IconId::VoicemailPill, E72IconSize::S32,
                                    node.x + node.w / 2, node.y + node.h / 2, 176U);
        break;
    case UiNodeKind::MenuGridItem:
        PaintMenuGridItem(tree, node, canvas);
        break;
    case UiNodeKind::ListRow:
        PaintListRow(tree, node, canvas);
        break;
    case UiNodeKind::PopupMenu:
        PaintPopupMenu(node, canvas);
        break;
    case UiNodeKind::TaskCarousel:
        PaintTaskCarousel(node, canvas);
        break;
    default:
        break;
    }
}

} // namespace gbx::api::user_interface::tree::detail
