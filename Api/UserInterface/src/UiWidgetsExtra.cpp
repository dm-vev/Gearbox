#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

#include <algorithm>

namespace gbx::api::user_interface::tree::detail
{
namespace
{

using graphics::ColorRgb565;
using graphics::Rgb565Canvas;
using graphics::e72::E72FontFace;
using graphics::e72::E72Renderer;
using graphics::e72::E72TextAlign;

void PaintTabStrip(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const auto* data = static_cast<const TabStripData*>(node.userData);
    E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h,
                          th.isLight ? E72Renderer::C565(0xDEDBU) : E72Renderer::C565(0x2104U));
    E72Renderer::FillRect(canvas, node.x, node.y + node.h - 1, node.w, 1,
                          th.isLight ? E72Renderer::C565(0x8410U) : E72Renderer::C565(0x0000U));
    if (data == nullptr || data->count == 0U)
    {
        return;
    }
    const std::size_t n = std::min<std::size_t>(data->count, data->labels.size());
    const std::int32_t tabW = node.w / static_cast<std::int32_t>(n);
    for (std::size_t i = 0U; i < n; ++i)
    {
        const std::int32_t tx = node.x + static_cast<std::int32_t>(i) * tabW;
        const std::int32_t tw = (i + 1U == n) ? (node.x + node.w - tx) : tabW;
        const bool active = (i == data->active);
        if (active)
        {
            DrawSelectionCard(canvas, tx + 1, node.y + 1, tw - 2, node.h - 2, th);
        }
        else if (i > 0U)
        {
            E72Renderer::FillRect(canvas, tx, node.y + 4, 1, node.h - 8,
                                  E72Renderer::C565(0x630CU));
        }
        const ColorRgb565 fg = active ? E72Renderer::C565(0x0000U) : E72Renderer::C565(th.ink);
        E72Renderer::DrawTextVertCentered(canvas, tx + tw / 2, node.y, node.h, data->labels[i], fg,
                                          active ? E72FontFace::Bold14 : E72FontFace::Grid14,
                                          tw - 6, E72TextAlign::Center);
    }
}

void PaintActionStrip(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const auto* data = static_cast<const ActionStripData*>(node.userData);
    E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h,
                          th.isLight ? E72Renderer::C565(0xE71CU) : E72Renderer::C565(0x18E3U));
    E72Renderer::FillRect(canvas, node.x, node.y, node.w, 1, E72Renderer::C565(0x4208U));
    if (data == nullptr || data->count == 0U)
    {
        return;
    }
    const std::size_t n = std::min<std::size_t>(data->count, data->chips.size());
    const std::int32_t chipW = (node.w - 8) / static_cast<std::int32_t>(n);
    for (std::size_t i = 0U; i < n; ++i)
    {
        const std::int32_t cx = node.x + 4 + static_cast<std::int32_t>(i) * chipW;
        const bool sel = (static_cast<std::int32_t>(i) == data->active);
        if (sel)
        {
            DrawSelectionCard(canvas, cx + 1, node.y + 2, chipW - 2, node.h - 4, th);
        }
        else
        {
            E72Renderer::FillRoundRect(canvas, cx + 1, node.y + 2, chipW - 2, node.h - 4, 2,
                                       th.isLight ? E72Renderer::C565(0xCE79U)
                                                  : E72Renderer::C565(0x3186U));
        }
        const ColorRgb565 fg =
            sel ? E72Renderer::C565(0x0000U)
                : (th.isLight ? E72Renderer::C565(0x0000U) : E72Renderer::C565(0xFFFFU));
        E72Renderer::DrawTextVertCentered(canvas, cx + chipW / 2, node.y + 1, node.h - 2,
                                          data->chips[i], fg, E72FontFace::Small13, chipW - 6,
                                          E72TextAlign::Center);
    }
}

void PaintInfoRow(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const bool sel = (node.flags & kFlagSelected) != 0U;
    const bool darkText = sel || (node.flags & kFlagDarkBg) != 0U;
    if (sel)
    {
        DrawSelectionCard(canvas, node.x + 1, node.y, node.w - 2, node.h, th);
    }
    else
    {
        DrawDottedLine(canvas, node.x + 6, node.x + node.w - 6, node.y + node.h - 1,
                       E72Renderer::C565(th.dots));
    }
    const ColorRgb565 keyCol = darkText ? E72Renderer::C565(0x4208U) : E72Renderer::C565(th.dots);
    const ColorRgb565 valCol = (node.customColor != 0U) ? E72Renderer::C565(node.customColor)
                                                        : (darkText ? E72Renderer::C565(0x0000U)
                                                                    : E72Renderer::C565(th.ink));
    const std::int32_t split = node.w / 2 - 8;
    E72Renderer::DrawTextVertCentered(canvas, node.x + 10, node.y, node.h, tree.TextOf(node.text0),
                                      keyCol, E72FontFace::Grid14, split);
    E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 10, node.y, node.h,
                                      tree.TextOf(node.text1), valCol, E72FontFace::Bold14,
                                      node.w - split - 24, E72TextAlign::End);
}

void PaintEqMeter(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const auto* data = static_cast<const EqMeterData*>(node.userData);
    E72Renderer::FillRoundRect(canvas, node.x + 4, node.y + 2, node.w - 8, node.h - 4, 4,
                               E72Renderer::C565(0x1082U));
    E72Renderer::StrokeRoundRect(canvas, node.x + 4, node.y + 2, node.w - 8, node.h - 4, 4,
                                 E72Renderer::C565(0x4208U));
    if (data == nullptr)
    {
        return;
    }
    E72Renderer::DrawTextVertCentered(canvas, node.x + 12, node.y + 4, 16, data->preset,
                                      E72Renderer::C565(0xFFFFU), E72FontFace::Bold14, node.w - 24);
    const std::int32_t colW = (node.w - 32) / 5;
    const std::int32_t bottomY = node.y + node.h - 22;
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        const std::int32_t bx = node.x + 16 + static_cast<std::int32_t>(i) * colW + colW / 2 - 14;
        const std::int32_t level = std::clamp<std::int32_t>(data->bands[i], 0, 8);
        for (std::int32_t s = 0; s < 8; ++s)
        {
            const std::int32_t sy = bottomY - (s + 1) * 9;
            const ColorRgb565 col = (s >= level)
                                        ? E72Renderer::C565(0x2104U)
                                        : ((s >= 6) ? E72Renderer::C565(0xF5C6U)
                                                    : ((s >= 4) ? E72Renderer::C565(0x570DU)
                                                                : E72Renderer::C565(th.accent)));
            E72Renderer::FillRoundRect(canvas, bx, sy, 28, 6, 1, col);
        }
        E72Renderer::DrawTextVertCentered(canvas, bx + 14, bottomY + 2, 14, data->labels[i],
                                          E72Renderer::C565(0xCE79U), E72FontFace::Small13, colW,
                                          E72TextAlign::Center);
    }
}

void PaintKeypadGrid(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const auto* data = static_cast<const KeypadData*>(node.userData);
    if (data == nullptr)
    {
        return;
    }
    const std::int32_t padX = 6;
    const std::int32_t padY = 4;
    const std::int32_t gap = 4;
    const std::int32_t cellW = (node.w - 2 * padX - 3 * gap) / 4;
    const std::int32_t cellH = (node.h - 2 * padY - 3 * gap) / 4;
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        const std::int32_t col = static_cast<std::int32_t>(i % 4U);
        const std::int32_t row = static_cast<std::int32_t>(i / 4U);
        const std::int32_t kx = node.x + padX + col * (cellW + gap);
        const std::int32_t ky = node.y + padY + row * (cellH + gap);
        const bool sel = (i == data->focus);
        if (sel)
        {
            DrawSelectionCard(canvas, kx, ky, cellW, cellH, th);
        }
        else
        {
            E72Renderer::FillRoundGradV(
                canvas, kx, ky, cellW, cellH, 3,
                th.isLight ? E72Renderer::C565(0xFFFFU) : E72Renderer::C565(0x4208U),
                th.isLight ? E72Renderer::C565(0xCE79U) : E72Renderer::C565(0x2104U));
            E72Renderer::StrokeRoundRect(canvas, kx, ky, cellW, cellH, 3,
                                         E72Renderer::C565(0x630CU));
        }
        const ColorRgb565 fg =
            sel ? E72Renderer::C565(0x0000U)
                : (th.isLight ? E72Renderer::C565(0x0000U) : E72Renderer::C565(0xFFFFU));
        E72Renderer::DrawTextVertCentered(canvas, kx + cellW / 2, ky, cellH, data->keys[i], fg,
                                          E72FontFace::Bold14, cellW - 4, E72TextAlign::Center);
    }
}

} // namespace

void PaintExtraNode(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    switch (node.kind)
    {
    case UiNodeKind::TabStrip:
        PaintTabStrip(node, canvas);
        break;
    case UiNodeKind::ActionStrip:
        PaintActionStrip(node, canvas);
        break;
    case UiNodeKind::InfoRow:
        PaintInfoRow(tree, node, canvas);
        break;
    case UiNodeKind::EqMeter:
        PaintEqMeter(node, canvas);
        break;
    case UiNodeKind::KeypadGrid:
        PaintKeypadGrid(node, canvas);
        break;
    default:
        break;
    }
}

} // namespace gbx::api::user_interface::tree::detail
