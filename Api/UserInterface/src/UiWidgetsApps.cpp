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

void PaintSettingRow(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const bool sel = (node.flags & kFlagSelected) != 0U;
    if (sel)
    {
        DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th);
    }
    else
    {
        DrawDottedLine(canvas, node.x + 4, node.x + node.w - 4, node.y + node.h - 1,
                       E72Renderer::C565(th.dots));
    }
    const ColorRgb565 titleCol = (sel || (node.flags & kFlagDarkBg) != 0U)
                                     ? E72Renderer::C565(0x0000U)
                                     : E72Renderer::C565(th.ink);
    if (node.h <= 40)
    {
        const std::int32_t pillW = std::min<std::int32_t>(118, node.w / 2 - 8);
        const std::int32_t pillX = node.x + node.w - pillW - 10;
        const std::int32_t pillY = node.y + (node.h - 22) / 2;
        E72Renderer::DrawTextVertCentered(canvas, node.x + 12, node.y, node.h,
                                          tree.TextOf(node.text0), titleCol, E72FontFace::Title16,
                                          pillX - node.x - 18);
        E72Renderer::FillRoundRect(canvas, pillX, pillY, pillW, 22, 3,
                                   sel ? E72Renderer::C565(0x734EU) : E72Renderer::C565(th.slot));
        E72Renderer::DrawTextVertCentered(canvas, pillX + pillW / 2, pillY, 22,
                                          tree.TextOf(node.text1), E72Renderer::C565(0xFFFFU),
                                          E72FontFace::Grid14, pillW - 8, E72TextAlign::Center);
        return;
    }
    E72Renderer::DrawTextVertCentered(canvas, node.x + 14, node.y + 4, 22, tree.TextOf(node.text0),
                                      titleCol, E72FontFace::Title16, node.w - 28);
    // Authentic Nokia E72 recessed grey value pill on right.
    const std::int32_t pillW = std::min<std::int32_t>(168, node.w - 110);
    const std::int32_t pillX = node.x + node.w - pillW - 12;
    const std::int32_t pillY = node.y + node.h - 27;
    E72Renderer::FillRoundRect(canvas, pillX, pillY, pillW, 21, 3,
                               sel ? E72Renderer::C565(0x734EU) : E72Renderer::C565(th.slot));
    E72Renderer::DrawTextVertCentered(canvas, pillX + pillW / 2, pillY, 21, tree.TextOf(node.text1),
                                      E72Renderer::C565(0xFFFFU), E72FontFace::Grid14, pillW - 10,
                                      E72TextAlign::Center);
}

void PaintMailItemRow(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const bool sel = (node.flags & kFlagSelected) != 0U;
    if (sel)
    {
        DrawSelectionCard(canvas, node.x + 1, node.y, node.w - 2, node.h, th);
    }
    else
    {
        E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h, E72Renderer::C565(th.paper));
        E72Renderer::FillRect(canvas, node.x, node.y + node.h - 1, node.w, 1,
                              E72Renderer::C565(0xCE79U));
    }
    E72Renderer::DrawIcon(canvas, E72IconId::Messaging, E72IconSize::S16, node.x + 5, node.y + 5);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 25, node.y + 3, 18, tree.TextOf(node.text0),
                                      E72Renderer::C565(0x0000U), E72FontFace::Bold14, node.w - 92);
    E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 8, node.y + 3, 18,
                                      tree.TextOf(node.text1), E72Renderer::C565(0x4208U),
                                      E72FontFace::Small13, 64, E72TextAlign::End);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 25, node.y + 21, 18, tree.TextOf(node.text2),
                                      E72Renderer::C565(0x3186U), E72FontFace::Grid14, node.w - 32);
}

void PaintMailFilterBar(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h, E72Renderer::C565(0xCE79U));
    E72Renderer::DrawIcon(canvas, E72IconId::Messaging, E72IconSize::S16, node.x + 5,
                          node.y + (node.h - 16) / 2);
    E72Renderer::FillRoundRect(canvas, node.x + 26, node.y + 3, 128, node.h - 6, 2,
                               E72Renderer::C565(0xFFFFU));
    E72Renderer::DrawTextVertCentered(canvas, node.x + 32, node.y + 3, node.h - 6,
                                      tree.TextOf(node.text0), E72Renderer::C565(0x0000U),
                                      E72FontFace::Grid14, 102);
    E72Renderer::FillRect(canvas, node.x + 142, node.y + 11, 7, 1, E72Renderer::C565(0x4208U));
    E72Renderer::FillRect(canvas, node.x + 143, node.y + 12, 5, 1, E72Renderer::C565(0x4208U));
    E72Renderer::FillRect(canvas, node.x + 144, node.y + 13, 3, 1, E72Renderer::C565(0x4208U));
    E72Renderer::FillRect(canvas, node.x + 145, node.y + 14, 1, 1, E72Renderer::C565(0x4208U));
    E72Renderer::FillRoundRect(canvas, node.x + 162, node.y + 3, 124, node.h - 6, 2,
                               E72Renderer::C565(0xFFFFU));
    E72Renderer::DrawTextVertCentered(canvas, node.x + 168, node.y + 3, node.h - 6,
                                      tree.TextOf(node.text1), E72Renderer::C565(0x0000U),
                                      E72FontFace::Grid14, 98);
    E72Renderer::FillRect(canvas, node.x + 274, node.y + 11, 7, 1, E72Renderer::C565(0x4208U));
    E72Renderer::FillRect(canvas, node.x + 275, node.y + 12, 5, 1, E72Renderer::C565(0x4208U));
    E72Renderer::FillRect(canvas, node.x + 276, node.y + 13, 3, 1, E72Renderer::C565(0x4208U));
    E72Renderer::FillRect(canvas, node.x + 277, node.y + 14, 1, 1, E72Renderer::C565(0x4208U));
    E72Renderer::DrawIcon(canvas, E72IconId::SwirlBadge, E72IconSize::S16, node.x + 296,
                          node.y + (node.h - 16) / 2);
}

void PaintChatRow(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    if (node.kind == UiNodeKind::ChatHeader)
    {
        DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th);
        E72Renderer::DrawIcon(canvas, node.icon, E72IconSize::S24, node.x + 6,
                              node.y + (node.h - 24) / 2);
        E72Renderer::DrawTextVertCentered(canvas, node.x + 36, node.y, node.h,
                                          tree.TextOf(node.text0), E72Renderer::C565(0x0000U),
                                          E72FontFace::Bold14, node.w - 178);
        E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 10, node.y, node.h,
                                          tree.TextOf(node.text1), E72Renderer::C565(0x2D48U),
                                          E72FontFace::Small13, 146, E72TextAlign::End);
        return;
    }
    if ((node.flags & kFlagExpanded) != 0U)
    {
        // Authentic Telegram speech bubbles (kFlagAccent = outgoing right-aligned blue-grey).
        const bool out = (node.flags & kFlagAccent) != 0U;
        const std::int32_t bw = std::min<std::int32_t>(node.w - 42, 236);
        const std::int32_t bx = out ? (node.x + node.w - bw - 8) : (node.x + 8);
        DrawBevelBox(canvas, bx, node.y + 3, bw, node.h - 6, 4,
                     out ? E72Renderer::C565(0xDFF7U) : E72Renderer::C565(0xFFFFU),
                     out ? E72Renderer::C565(0xBEDCU) : E72Renderer::C565(0xEF5DU),
                     E72Renderer::C565(0x52AAU));
        E72Renderer::DrawTextVertCentered(canvas, bx + 8, node.y + 4, node.h - 8,
                                          tree.TextOf(node.text2), E72Renderer::C565(0x1082U),
                                          E72FontFace::Title16, bw - 56);
        E72Renderer::DrawTextVertCentered(canvas, bx + bw - (out ? 18 : 6), node.y + node.h - 19,
                                          14, tree.TextOf(node.text1), E72Renderer::C565(0x52AAU),
                                          E72FontFace::Small13, 44, E72TextAlign::End);
        if (out)
        {
            E72Renderer::DrawLine(canvas, bx + bw - 15, node.y + node.h - 11, bx + bw - 12,
                                  node.y + node.h - 8, E72Renderer::C565(0x2B97U), 1);
            E72Renderer::DrawLine(canvas, bx + bw - 12, node.y + node.h - 8, bx + bw - 7,
                                  node.y + node.h - 14, E72Renderer::C565(0x2B97U), 1);
        }
        return;
    }
    if ((node.flags & kFlagActive) != 0U)
    {
        // Framed AI conversation card (kFlagSelected = bright Assistant card).
        const bool isAi = (node.flags & kFlagSelected) != 0U;
        if (isAi)
        {
            DrawSelectionCard(canvas, node.x + 6, node.y + 2, node.w - 12, node.h - 4, th);
        }
        else
        {
            DrawBevelBox(canvas, node.x + 6, node.y + 2, node.w - 12, node.h - 4, 4,
                         E72Renderer::C565(0x52AAU), E72Renderer::C565(0x4208U),
                         E72Renderer::C565(0x2945U));
        }
        const ColorRgb565 fg = isAi ? E72Renderer::C565(0x1082U) : E72Renderer::C565(0xFFFFU);
        const ColorRgb565 meta = isAi ? E72Renderer::C565(0x52AAU) : E72Renderer::C565(0xDEDBU);
        E72Renderer::DrawTextVertCentered(canvas, node.x + 14, node.y + 5, 14,
                                          tree.TextOf(node.text0), fg, E72FontFace::Bold14, 150);
        E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 14, node.y + 5, 14,
                                          tree.TextOf(node.text1), meta, E72FontFace::Small13, 80,
                                          E72TextAlign::End);
        E72Renderer::DrawTextVertCentered(canvas, node.x + 14, node.y + 21, node.h - 25,
                                          tree.TextOf(node.text2), fg, E72FontFace::Title16,
                                          node.w - 28);
        return;
    }
    E72Renderer::DrawTextVertCentered(canvas, node.x + 8, node.y + 2, 16, tree.TextOf(node.text0),
                                      E72Renderer::C565(0xFFFFU), E72FontFace::Bold14, node.w - 92);
    E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 8, node.y + 2, 16,
                                      tree.TextOf(node.text1), E72Renderer::C565(th.dots),
                                      E72FontFace::Small13, 78, E72TextAlign::End);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 8, node.y + 18, 18, tree.TextOf(node.text2),
                                      E72Renderer::C565(th.ink), E72FontFace::Title16, node.w - 16);
    DrawDottedLine(canvas, node.x + 6, node.x + node.w - 6, node.y + node.h - 1,
                   E72Renderer::C565(th.dots));
}

void PaintInputWidget(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const std::string_view val = tree.TextOf(node.text0);
    const std::string_view hint = tree.TextOf(node.text1);
    const std::string_view suffix = tree.TextOf(node.text2);
    const bool focused = (node.flags & (kFlagSelected | kFlagActive)) != 0U;
    if (node.kind == UiNodeKind::SearchBar)
    {
        E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h, E72Renderer::C565(0xFFFFU));
        E72Renderer::DrawIcon(canvas, E72IconId::SearchGlass, E72IconSize::S24, node.x + 5,
                              node.y + (node.h - 24) / 2);
        E72Renderer::StrokeRoundRect(canvas, node.x + 31, node.y + 2, node.w - 74, node.h - 4, 2,
                                     focused ? E72Renderer::C565(th.accent)
                                             : E72Renderer::C565(th.rim));
        const bool showHint = val.empty() && !hint.empty();
        E72Renderer::DrawTextVertCentered(
            canvas, node.x + 38, node.y, node.h, showHint ? hint : val,
            showHint ? E72Renderer::C565(0x8C71U) : E72Renderer::C565(0x1082U),
            E72FontFace::Title16, node.w - 86);
        E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 6, node.y, node.h, "Abc",
                                          E72Renderer::C565(0x1082U), E72FontFace::Small13, 32,
                                          E72TextAlign::End);
        return;
    }
    const std::int32_t rightGap = suffix.empty() ? 8 : 54;
    const std::int32_t boxW = node.w - rightGap - 4;
    E72Renderer::FillRoundRect(canvas, node.x + 4, node.y + 2, boxW, node.h - 4, 2,
                               E72Renderer::C565(0xFFFFU));
    E72Renderer::StrokeRoundRect(canvas, node.x + 4, node.y + 2, boxW, node.h - 4, 2,
                                 focused ? E72Renderer::C565(th.accent)
                                         : E72Renderer::C565(0x8410U));
    const bool showHint = val.empty() && !hint.empty();
    E72Renderer::DrawTextVertCentered(
        canvas, node.x + 11, node.y + 2, node.h - 4, showHint ? hint : val,
        showHint ? E72Renderer::C565(0x8C71U) : E72Renderer::C565(0x1082U), E72FontFace::Small13,
        boxW - 14);
    if (!suffix.empty())
    {
        DrawBevelBox(canvas, node.x + node.w - 48, node.y + 2, 44, node.h - 4, 3,
                     E72Renderer::C565(0xFFFFU), E72Renderer::C565(0xD6BAU),
                     E72Renderer::C565(0x630CU));
        E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 26, node.y + 2, node.h - 4,
                                          suffix, E72Renderer::C565(0x1082U), E72FontFace::Small13,
                                          40, E72TextAlign::Center);
    }
}

void PaintProgressBar(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    std::int32_t bx = node.x + 8, bw = node.w - 16, by = node.y + (node.h - 12) / 2, bh = 12;
    if ((node.flags & kFlagExpanded) != 0U && node.h >= 34)
    {
        DrawBevelBox(canvas, node.x + 4, node.y + 2, node.w - 8, node.h - 4, 4,
                     E72Renderer::C565(0xF79EU), E72Renderer::C565(0xC618U),
                     E72Renderer::C565(th.rim));
        E72Renderer::DrawTextVertCentered(canvas, node.x + 12, node.y + 5, 14,
                                          tree.TextOf(node.text0), E72Renderer::C565(0x1082U),
                                          E72FontFace::Bold14, 150);
        E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 12, node.y + 5, 14,
                                          tree.TextOf(node.text1), E72Renderer::C565(0x3186U),
                                          E72FontFace::Small13, 140, E72TextAlign::End);
        bx = node.x + 12, bw = node.w - 24, by = node.y + node.h - 18, bh = 11;
    }
    DrawBevelBox(canvas, bx, by, bw, bh, 3, E72Renderer::C565(0x3186U), E72Renderer::C565(0x4A49U),
                 E72Renderer::C565(0x18E3U));
    const std::int32_t maxV = std::max<std::int32_t>(node.i1, 1);
    const std::int32_t fillW = std::clamp<std::int32_t>((node.i0 * (bw - 2)) / maxV, 0, bw - 2);
    if (fillW > 0)
    {
        const bool amber = (node.flags & kFlagAccent) != 0U;
        E72Renderer::FillRoundGradV(canvas, bx + 1, by + 1, fillW, bh - 2, 2,
                                    amber ? E72Renderer::C565(0xFE4CU) : E72Renderer::C565(0x7D9DU),
                                    amber ? E72Renderer::C565(0xC342U)
                                          : E72Renderer::C565(th.accent));
    }
    if ((node.flags & kFlagActive) != 0U)
    {
        for (std::int32_t tx = bx + 14; tx < bx + bw - 4; tx += 14)
        {
            E72Renderer::FillRect(canvas, tx, by + 1, 1, bh - 2, E72Renderer::C565(0x18E3U));
        }
    }
}

} // namespace

void PaintAppNode(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    switch (node.kind)
    {
    case UiNodeKind::Label:
    {
        const ColorRgb565 col = (node.customColor != 0U) ? E72Renderer::C565(node.customColor)
                                                         : ((node.flags & kFlagDarkBg) != 0U
                                                                ? E72Renderer::C565(0x0000U)
                                                                : E72Renderer::C565(th.ink));
        const std::int32_t ax =
            (node.align == E72TextAlign::Center)
                ? (node.x + node.w / 2)
                : ((node.align == E72TextAlign::End) ? (node.x + node.w) : node.x);
        E72Renderer::DrawTextVertCentered(canvas, ax, node.y, node.h, tree.TextOf(node.text0), col,
                                          node.font, node.w, node.align, node.alpha);
        break;
    }
    case UiNodeKind::Icon:
        E72Renderer::DrawIcon(canvas, node.icon, node.iconSize, node.x, node.y, node.alpha);
        break;
    case UiNodeKind::SettingRow:
        PaintSettingRow(tree, node, canvas);
        break;
    case UiNodeKind::MailFilterBar:
        PaintMailFilterBar(tree, node, canvas);
        break;
    case UiNodeKind::MailGroupHeader:
        E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h, E72Renderer::C565(0xE71CU));
        E72Renderer::StrokeRoundRect(canvas, node.x + 6, node.y + 6, 10, 10, 0,
                                     E72Renderer::C565(0x3186U));
        E72Renderer::FillRect(canvas, node.x + 8, node.y + 10, 6, 2, E72Renderer::C565(0x3186U));
        E72Renderer::DrawTextVertCentered(canvas, node.x + 22, node.y, node.h,
                                          tree.TextOf(node.text0), E72Renderer::C565(0x0000U),
                                          E72FontFace::Bold14, node.w - 30);
        break;
    case UiNodeKind::MailItemRow:
        PaintMailItemRow(tree, node, canvas);
        break;
    case UiNodeKind::ChatHeader:
    case UiNodeKind::ChatMessage:
        PaintChatRow(tree, node, canvas);
        break;
    case UiNodeKind::SearchBar:
    case UiNodeKind::TextInput:
        PaintInputWidget(tree, node, canvas);
        break;
    case UiNodeKind::ProgressBar:
        PaintProgressBar(tree, node, canvas);
        break;
    case UiNodeKind::MusicDeckCard:
        PaintE72MusicDeck(tree, node, canvas);
        break;
    default:
        PaintViewportNode(tree, node, canvas);
        break;
    }
}

} // namespace gbx::api::user_interface::tree::detail
