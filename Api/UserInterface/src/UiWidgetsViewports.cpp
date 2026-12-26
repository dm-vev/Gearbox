#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

#include <algorithm>
#include <array>

namespace gbx::api::user_interface::tree::detail
{
namespace
{

using graphics::ColorRgb565;
using graphics::Rgb565Canvas;
using graphics::e72::E72FontFace;
using graphics::e72::E72Renderer;
using graphics::e72::E72TextAlign;

void PaintMapOverlay(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const std::int32_t cx = node.x + node.w / 2;
    const std::int32_t cy = node.y + node.h / 2;
    E72Renderer::FillRect(canvas, cx - 10, cy - 10, 6, 2, E72Renderer::C565(0x18C3U));
    E72Renderer::FillRect(canvas, cx - 10, cy - 10, 2, 6, E72Renderer::C565(0x18C3U));
    E72Renderer::FillRect(canvas, cx + 4, cy - 10, 6, 2, E72Renderer::C565(0x18C3U));
    E72Renderer::FillRect(canvas, cx + 8, cy - 10, 2, 6, E72Renderer::C565(0x18C3U));
    E72Renderer::FillRect(canvas, cx - 10, cy + 8, 6, 2, E72Renderer::C565(0x18C3U));
    E72Renderer::FillRect(canvas, cx - 10, cy + 4, 2, 6, E72Renderer::C565(0x18C3U));
    E72Renderer::FillRect(canvas, cx + 4, cy + 8, 6, 2, E72Renderer::C565(0x18C3U));
    E72Renderer::FillRect(canvas, cx + 8, cy + 4, 2, 6, E72Renderer::C565(0x18C3U));
    E72Renderer::FillRoundRect(canvas, cx - 2, cy - 2, 5, 5, 2, E72Renderer::C565(0xD8A3U));
    E72Renderer::FillRectAlpha(canvas, node.x, node.y, node.w, 30, E72Renderer::C565(0x1082U),
                               195U);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 8, node.y + 1, 15, tree.TextOf(node.text0),
                                      E72Renderer::C565(0xFFFFU), E72FontFace::Title16, 260);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 8, node.y + 15, 13, tree.TextOf(node.text1),
                                      E72Renderer::C565(0xCE79U), E72FontFace::Small13, 260);
    const std::int32_t zx = node.x + node.w - 17;
    const std::int32_t zy = node.y + 34;
    E72Renderer::FillRoundRect(canvas, zx, zy, 14, 126, 2, E72Renderer::C565(0x18C3U), 215U);
    E72Renderer::DrawTextVertCentered(canvas, zx + 7, zy + 2, 16, "+", E72Renderer::C565(0xFFFFU),
                                      E72FontFace::Small13, 12, E72TextAlign::Center);
    E72Renderer::DrawTextVertCentered(canvas, zx + 7, zy + 106, 16, "-", E72Renderer::C565(0xFFFFU),
                                      E72FontFace::Small13, 12, E72TextAlign::Center);
    E72Renderer::FillRect(canvas, zx + 6, zy + 22, 2, 80, E72Renderer::C565(0x8410U));
    const std::int32_t zSliderY = zy + 94 - std::clamp<std::int32_t>((node.i2 - 6) * 8, 0, 70);
    E72Renderer::FillRect(canvas, zx + 2, zSliderY, 10, 4, E72Renderer::C565(0xFFFFU));
    E72Renderer::FillRoundRect(canvas, node.x + 8, node.y + node.h - 32, 22, 22, 4,
                               E72Renderer::C565(0x18C3U), 210U);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 19, node.y + node.h - 32, 22, "N",
                                      E72Renderer::C565(0xFFFFU), E72FontFace::Bold14, 18,
                                      E72TextAlign::Center);
    E72Renderer::FillRectAlpha(canvas, node.x, node.y + node.h - 10, node.w, 10,
                               E72Renderer::C565(0x1082U), 190U);
    E72Renderer::FillRect(canvas, node.x + 38, node.y + node.h - 6, 60, 2,
                          E72Renderer::C565(0xFFFFU));
    E72Renderer::DrawTextVertCentered(canvas, node.x + 104, node.y + node.h - 11, 11,
                                      tree.TextOf(node.text2), E72Renderer::C565(0xFFFFU),
                                      E72FontFace::Small13, 120);
}

void PaintMapViewport(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto prevClip = canvas.ClipRect();
    canvas.SetClipRect(prevClip.intersection(
        {static_cast<std::int16_t>(node.x), static_cast<std::int16_t>(node.y),
         static_cast<std::uint16_t>(node.w), static_cast<std::uint16_t>(node.h)}));
    const std::int32_t panX = node.i0;
    const std::int32_t panY = node.i1;
    // Authentic Nokia E72 Ovi Maps: warm cream ground, parks, river, streets, highway.
    E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h, E72Renderer::C565(0xF77BU));
    E72Renderer::FillRoundRect(canvas, node.x + 14 + (panX % 40), node.y + 40 + (panY % 30), 76, 52,
                               6, E72Renderer::C565(0xCF13U));
    E72Renderer::FillRoundRect(canvas, node.x + 210 + (panX % 30), node.y + 112 + (panY % 30), 82,
                               58, 8, E72Renderer::C565(0xCF13U));
    E72Renderer::DrawLine(canvas, node.x - 10, node.y + 168 + (panY % 24), node.x + 145,
                          node.y + 135 + (panY % 24), E72Renderer::C565(0x8DFDU), 12);
    E72Renderer::DrawLine(canvas, node.x + 145, node.y + 135 + (panY % 24), node.x + 330,
                          node.y + 152 + (panY % 24), E72Renderer::C565(0x8DFDU), 12);
    const ColorRgb565 streetCasing = E72Renderer::C565(0xCE79U);
    const ColorRgb565 streetWhite = E72Renderer::C565(0xFFFFU);
    for (std::int32_t i = -1; i < 10; ++i)
    {
        const std::int32_t gx = node.x + i * 38 + (panX % 38);
        E72Renderer::FillRect(canvas, gx, node.y, 4, node.h, streetCasing);
        E72Renderer::FillRect(canvas, gx + 1, node.y, 2, node.h, streetWhite);
    }
    for (std::int32_t i = -1; i < 7; ++i)
    {
        const std::int32_t gy = node.y + i * 34 + (panY % 34);
        E72Renderer::FillRect(canvas, node.x, gy, node.w, 4, streetCasing);
        E72Renderer::FillRect(canvas, node.x, gy + 1, node.w, 2, streetWhite);
    }
    const ColorRgb565 hwyCase = E72Renderer::C565(0x9C6AU);
    const ColorRgb565 hwyFill = E72Renderer::C565(0xFE49U);
    E72Renderer::DrawLine(canvas, node.x, node.y + 72, node.x + node.w, node.y + 52, hwyCase, 7);
    E72Renderer::DrawLine(canvas, node.x, node.y + 73, node.x + node.w, node.y + 53, hwyFill, 5);
    E72Renderer::DrawLine(canvas, node.x + 112, node.y, node.x + 162, node.y + node.h, hwyCase, 6);
    E72Renderer::DrawLine(canvas, node.x + 113, node.y, node.x + 163, node.y + node.h, hwyFill, 4);
    E72Renderer::FillRoundRect(canvas, node.x + 224, node.y + 50, 34, 15, 2,
                               E72Renderer::C565(0xFE49U));
    E72Renderer::StrokeRoundRect(canvas, node.x + 224, node.y + 50, 34, 15, 2,
                                 E72Renderer::C565(0x3186U));
    E72Renderer::DrawTextVertCentered(canvas, node.x + 241, node.y + 50, 15, "M-10",
                                      E72Renderer::C565(0x0000U), E72FontFace::Small13, 30,
                                      E72TextAlign::Center);
    PaintMapOverlay(tree, node, canvas);
    canvas.SetClipRect(prevClip);
}

void PaintCalendarGrid(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h, E72Renderer::C565(th.paper));
    E72Renderer::FillRect(canvas, node.x + 42, node.y, 1, node.h, E72Renderer::C565(0x8410U));
    const std::array<std::string_view, 5U> hrs{"08:00", "09:00", "10:00", "11:00", "12:00"};
    const std::int32_t rowH = node.h / 5;
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        const std::int32_t ry = node.y + static_cast<std::int32_t>(i) * rowH;
        E72Renderer::DrawTextVertCentered(canvas, node.x + 38, ry, rowH, hrs[i],
                                          E72Renderer::C565(0x3186U), E72FontFace::Small13, 36,
                                          E72TextAlign::End);
        E72Renderer::FillRect(canvas, node.x + 43, ry + rowH - 1, node.w - 43, 1,
                              E72Renderer::C565(0xDEDBU));
        if (static_cast<std::int32_t>(i) == node.i0)
        {
            DrawSelectionCard(canvas, node.x + 46, ry + 2, node.w - 50, rowH - 4, th);
        }
    }
    const std::int32_t evY = node.y + rowH * 2 + 4;
    E72Renderer::FillRoundRect(canvas, node.x + 46, evY, node.w - 56, rowH - 8, 3,
                               E72Renderer::C565(0x4BF6U));
    E72Renderer::DrawTextVertCentered(canvas, node.x + 54, evY, rowH - 8, tree.TextOf(node.text0),
                                      E72Renderer::C565(0xFFFFU), E72FontFace::Grid14, node.w - 72);
}

void PaintTerminalPane(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h, E72Renderer::C565(0x1082U));
    const auto* lines = static_cast<const std::string_view*>(node.userData);
    const auto count = static_cast<std::size_t>(std::max<std::int32_t>(node.i0, 0));
    if (lines == nullptr)
    {
        return;
    }
    const std::int32_t lineH = 16;
    for (std::size_t i = 0U; i < count; ++i)
    {
        const std::int32_t ly = node.y + 5 + static_cast<std::int32_t>(i) * lineH;
        if ((ly + lineH) > (node.y + node.h))
        {
            break;
        }
        const ColorRgb565 col = (i == 0U) ? E72Renderer::C565(0x87E9U) : E72Renderer::C565(0xE71CU);
        E72Renderer::DrawTextVertCentered(canvas, node.x + 6, ly, lineH, lines[i], col,
                                          E72FontFace::Mono14, node.w - 12);
    }
}

void PaintPixelViewport(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    if ((node.flags & kFlagAccent) != 0U)
    {
        const auto* cb = static_cast<const PixelViewportCallback*>(node.userData);
        if (cb != nullptr && cb->draw != nullptr)
        {
            const auto prevClip = canvas.ClipRect();
            canvas.SetClipRect(prevClip.intersection(
                {static_cast<std::int16_t>(node.x), static_cast<std::int16_t>(node.y),
                 static_cast<std::uint16_t>(node.w), static_cast<std::uint16_t>(node.h)}));
            cb->draw(cb->ctx, canvas, node.x, node.y, node.w, node.h);
            canvas.SetClipRect(prevClip);
        }
        return;
    }
    const auto* pixels = static_cast<const std::uint16_t*>(node.userData);
    const std::int32_t srcW = node.i0;
    const std::int32_t srcH = node.i1;
    if (pixels == nullptr || srcW <= 0 || srcH <= 0)
    {
        E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h, E72Renderer::C565(0x0000U));
        return;
    }
    E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h, E72Renderer::C565(0x0841U));
    const std::int32_t dx = node.x + (node.w - srcW) / 2;
    const std::int32_t dy = node.y + (node.h - srcH) / 2;
    for (std::int32_t r = 0; r < srcH; ++r)
    {
        const std::int32_t py = dy + r;
        if (py < node.y || py >= (node.y + node.h) || py < 0 || py >= canvas.Height())
        {
            continue;
        }
        auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(py));
        for (std::int32_t c = 0; c < srcW; ++c)
        {
            const std::int32_t px = dx + c;
            if (px >= node.x && px < (node.x + node.w) && px >= 0 && px < canvas.Width())
            {
                row[static_cast<std::size_t>(px)] = pixels[r * srcW + c];
            }
        }
    }
}

} // namespace

void PaintViewportNode(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    switch (node.kind)
    {
    case UiNodeKind::CalendarGrid:
        PaintCalendarGrid(tree, node, canvas);
        break;
    case UiNodeKind::MapViewport:
        PaintMapViewport(tree, node, canvas);
        break;
    case UiNodeKind::TerminalPane:
        PaintTerminalPane(node, canvas);
        break;
    case UiNodeKind::PixelViewport:
        PaintPixelViewport(node, canvas);
        break;
    default:
        break;
    }
}

} // namespace gbx::api::user_interface::tree::detail
