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
        E72Renderer::DrawIcon(canvas, node.icon, E72IconSize::S16, node.x + 8,
                              node.y + (node.h - 16) / 2);
        E72Renderer::DrawTextVertCentered(canvas, node.x + 30, node.y, node.h,
                                          tree.TextOf(node.text0), E72Renderer::C565(0x0000U),
                                          E72FontFace::Bold14, node.w - 178);
        E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 10, node.y, node.h,
                                          tree.TextOf(node.text1), E72Renderer::C565(0x2D48U),
                                          E72FontFace::Small13, 146, E72TextAlign::End);
        return;
    }
    E72Renderer::DrawTextVertCentered(canvas, node.x + 8, node.y + 2, 16, tree.TextOf(node.text0),
                                      E72Renderer::C565(0xB6DAU), E72FontFace::Bold14, node.w - 92);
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
    if (node.kind == UiNodeKind::SearchBar)
    {
        E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h, E72Renderer::C565(0xFFFFU));
        E72Renderer::DrawIcon(canvas, E72IconId::SearchGlass, E72IconSize::S16, node.x + 6,
                              node.y + (node.h - 16) / 2);
        E72Renderer::StrokeRoundRect(canvas, node.x + 26, node.y + 2, node.w - 82, node.h - 4, 2,
                                     E72Renderer::C565(th.rim));
        E72Renderer::DrawTextVertCentered(canvas, node.x + 33, node.y, node.h,
                                          tree.TextOf(node.text0), E72Renderer::C565(0x0000U),
                                          E72FontFace::Title16, node.w - 96);
        E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 8, node.y, node.h, "Abc",
                                          E72Renderer::C565(0x0000U), E72FontFace::Small13, 40,
                                          E72TextAlign::End);
        return;
    }
    E72Renderer::FillRoundRect(canvas, node.x, node.y, node.w, node.h, 2,
                               E72Renderer::C565(0xFFFFU));
    E72Renderer::StrokeRoundRect(canvas, node.x, node.y, node.w, node.h, 2,
                                 E72Renderer::C565(th.rim));
    E72Renderer::DrawTextVertCentered(canvas, node.x + 8, node.y, node.h, tree.TextOf(node.text0),
                                      E72Renderer::C565(0x0000U), E72FontFace::Mono14, node.w - 16);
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
    {
        E72Renderer::FillRoundRect(canvas, node.x, node.y, node.w, node.h, 2,
                                   E72Renderer::C565(th.slot));
        const std::int32_t maxV = std::max<std::int32_t>(node.i1, 1);
        const std::int32_t fillW = std::clamp<std::int32_t>((node.i0 * node.w) / maxV, 0, node.w);
        E72Renderer::FillRoundRect(canvas, node.x, node.y, fillW, node.h, 2,
                                   E72Renderer::C565(th.accent));
        break;
    }
    case UiNodeKind::MusicDeckCard:
        DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th);
        E72Renderer::DrawIcon(canvas, E72IconId::Music, E72IconSize::S32, node.x + 8,
                              node.y + (node.h - 32) / 2);
        E72Renderer::DrawTextVertCentered(canvas, node.x + 48, node.y + 6, 20,
                                          tree.TextOf(node.text0), E72Renderer::C565(0x0000U),
                                          E72FontFace::Bold14, node.w - 58);
        E72Renderer::DrawTextVertCentered(canvas, node.x + 48, node.y + 26, 16,
                                          tree.TextOf(node.text1), E72Renderer::C565(0x4208U),
                                          E72FontFace::Grid14, node.w - 58);
        break;
    default:
        PaintViewportNode(tree, node, canvas);
        break;
    }
}

} // namespace gbx::api::user_interface::tree::detail
