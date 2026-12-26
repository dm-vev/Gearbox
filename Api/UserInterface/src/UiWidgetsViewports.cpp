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

void PaintMapPins(const UiNode& node, const MapOverlayData* overlay, Rgb565Canvas& canvas) noexcept
{
    if (overlay == nullptr)
    {
        return;
    }
    const std::int32_t cx = node.x + node.w / 2;
    const std::int32_t cy = node.y + node.h / 2;
    const std::size_t count = std::min<std::size_t>(overlay->pinCount, overlay->pins.size());
    for (std::size_t i = 0U; i < count; ++i)
    {
        const auto& pin = overlay->pins[i];
        const std::int32_t px = cx + pin.dx;
        const std::int32_t py = cy + pin.dy;
        if (px < node.x + 4 || px > node.x + node.w - 20 || py < node.y + 32 ||
            py > node.y + node.h - 14)
        {
            continue;
        }
        const ColorRgb565 fill = (pin.kind == 0U) ? E72Renderer::C565(0xF5C6U)
                                                  : ((pin.kind == 1U) ? E72Renderer::C565(0x2D48U)
                                                                      : E72Renderer::C565(0x2C7FU));
        E72Renderer::FillRoundRect(canvas, px - 5, py - 5, 10, 10, (pin.kind == 2U) ? 5 : 2, fill);
        E72Renderer::StrokeRoundRect(canvas, px - 5, py - 5, 10, 10, (pin.kind == 2U) ? 5 : 2,
                                     E72Renderer::C565(0xFFFFU));
        if (!pin.label.empty())
        {
            E72Renderer::FillRoundRect(canvas, px + 7, py - 7, 56, 14, 2,
                                       E72Renderer::C565(0x1082U), 205U);
            E72Renderer::DrawTextVertCentered(canvas, px + 10, py - 7, 14, pin.label,
                                              E72Renderer::C565(0xFFFFU), E72FontFace::Small13, 50);
        }
    }
}

void PaintMapOverlay(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto* overlay = static_cast<const MapOverlayData*>(node.userData);
    PaintMapPins(node, overlay, canvas);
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
                                      E72Renderer::C565(0xFFFFU), E72FontFace::Title16, 210);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 8, node.y + 15, 13, tree.TextOf(node.text1),
                                      E72Renderer::C565(0xCE79U), E72FontFace::Small13, 210);
    if (overlay != nullptr)
    {
        E72Renderer::FillRoundRect(canvas, node.x + node.w - 64, node.y + 6, 56, 17, 3,
                                   overlay->gpsLocked ? E72Renderer::C565(0x2D48U)
                                                      : E72Renderer::C565(0xA145U));
        E72Renderer::DrawTextVertCentered(
            canvas, node.x + node.w - 36, node.y + 6, 17, overlay->gpsLocked ? "GPS FIX" : "NO GPS",
            E72Renderer::C565(0xFFFFU), E72FontFace::Small13, 52, E72TextAlign::Center);
    }
    const std::int32_t zx = node.x + node.w - 17;
    const std::int32_t zy = node.y + 34;
    const std::int32_t barH = std::min<std::int32_t>(112, node.h - 48);
    E72Renderer::FillRoundRect(canvas, zx, zy, 14, barH, 2, E72Renderer::C565(0x18C3U), 215U);
    E72Renderer::DrawTextVertCentered(canvas, zx + 7, zy + 1, 15, "+", E72Renderer::C565(0xFFFFU),
                                      E72FontFace::Small13, 12, E72TextAlign::Center);
    E72Renderer::DrawTextVertCentered(canvas, zx + 7, zy + barH - 16, 15, "-",
                                      E72Renderer::C565(0xFFFFU), E72FontFace::Small13, 12,
                                      E72TextAlign::Center);
    E72Renderer::FillRect(canvas, zx + 6, zy + 18, 2, std::max<std::int32_t>(barH - 36, 16),
                          E72Renderer::C565(0x8410U));
    const std::int32_t zSliderY =
        zy + (barH - 22) - std::clamp<std::int32_t>((node.i2 - 6) * 7, 0, barH - 42);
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
    const std::int32_t stepX = std::clamp<std::int32_t>(24 + (node.i2 - 8) * 5, 22, 54);
    const std::int32_t stepY = std::clamp<std::int32_t>(20 + (node.i2 - 8) * 4, 20, 48);
    E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h, E72Renderer::C565(0xF77BU));
    E72Renderer::FillRoundRect(canvas, node.x + 14 + (panX % 40), node.y + 40 + (panY % 30), 76, 52,
                               6, E72Renderer::C565(0xCF13U));
    E72Renderer::FillRoundRect(canvas, node.x + 210 + (panX % 30), node.y + 102 + (panY % 30), 82,
                               58, 8, E72Renderer::C565(0xCF13U));
    E72Renderer::DrawLine(canvas, node.x - 10, node.y + node.h - 24 + (panY % 24), node.x + 145,
                          node.y + node.h - 52 + (panY % 24), E72Renderer::C565(0x8DFDU), 12);
    E72Renderer::DrawLine(canvas, node.x + 145, node.y + node.h - 52 + (panY % 24), node.x + 330,
                          node.y + node.h - 36 + (panY % 24), E72Renderer::C565(0x8DFDU), 12);
    const ColorRgb565 streetCasing = E72Renderer::C565(0xCE79U);
    const ColorRgb565 streetWhite = E72Renderer::C565(0xFFFFU);
    for (std::int32_t gx = node.x - stepX + (panX % stepX); gx < node.x + node.w; gx += stepX)
    {
        E72Renderer::FillRect(canvas, gx, node.y, 4, node.h, streetCasing);
        E72Renderer::FillRect(canvas, gx + 1, node.y, 2, node.h, streetWhite);
    }
    for (std::int32_t gy = node.y - stepY + (panY % stepY); gy < node.y + node.h; gy += stepY)
    {
        E72Renderer::FillRect(canvas, node.x, gy, node.w, 4, streetCasing);
        E72Renderer::FillRect(canvas, node.x, gy + 1, node.w, 2, streetWhite);
    }
    E72Renderer::DrawLine(canvas, node.x, node.y + 68, node.x + node.w, node.y + 48,
                          E72Renderer::C565(0x9C6AU), 7);
    E72Renderer::DrawLine(canvas, node.x, node.y + 69, node.x + node.w, node.y + 49,
                          E72Renderer::C565(0xFE49U), 5);
    E72Renderer::DrawLine(canvas, node.x + 112, node.y, node.x + 162, node.y + node.h,
                          E72Renderer::C565(0x9C6AU), 6);
    E72Renderer::DrawLine(canvas, node.x + 113, node.y, node.x + 163, node.y + node.h,
                          E72Renderer::C565(0xFE49U), 4);
    E72Renderer::FillRoundRect(canvas, node.x + 224, node.y + 46, 34, 15, 2,
                               E72Renderer::C565(0xFE49U));
    E72Renderer::StrokeRoundRect(canvas, node.x + 224, node.y + 46, 34, 15, 2,
                                 E72Renderer::C565(0x3186U));
    E72Renderer::DrawTextVertCentered(canvas, node.x + 241, node.y + 46, 15, "M-10",
                                      E72Renderer::C565(0x0000U), E72FontFace::Small13, 30,
                                      E72TextAlign::Center);
    PaintMapOverlay(tree, node, canvas);
    canvas.SetClipRect(prevClip);
}

void PaintCalendarGrid(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const auto* overlay = static_cast<const CalendarOverlayData*>(node.userData);
    E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h, E72Renderer::C565(th.paper));
    std::int32_t topY = node.y;
    if (overlay != nullptr && !overlay->dayLabel.empty())
    {
        E72Renderer::FillRect(canvas, node.x, node.y, node.w, 20, E72Renderer::C565(0xDEDBU));
        E72Renderer::FillRect(canvas, node.x, node.y + 19, node.w, 1, E72Renderer::C565(0x8410U));
        E72Renderer::DrawTextVertCentered(canvas, node.x + node.w / 2, node.y, 20,
                                          overlay->dayLabel, E72Renderer::C565(0x0000U),
                                          E72FontFace::Bold14, node.w - 20, E72TextAlign::Center);
        topY += 20;
    }
    const std::int32_t gridH = std::max<std::int32_t>(node.y + node.h - topY, 20);
    E72Renderer::FillRect(canvas, node.x + 42, topY, 1, gridH, E72Renderer::C565(0x8410U));
    static constexpr std::array<std::string_view, 5U> kHrs{"08:00", "10:00", "12:00", "14:00",
                                                           "16:00"};
    const std::int32_t rowH = gridH / 5;
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        const std::int32_t ry = topY + static_cast<std::int32_t>(i) * rowH;
        E72Renderer::DrawTextVertCentered(canvas, node.x + 38, ry, rowH, kHrs[i],
                                          E72Renderer::C565(0x3186U), E72FontFace::Small13, 36,
                                          E72TextAlign::End);
        E72Renderer::FillRect(canvas, node.x + 43, ry + rowH - 1, node.w - 43, 1,
                              E72Renderer::C565(0xDEDBU));
        if (static_cast<std::int32_t>(i) == node.i0)
        {
            DrawSelectionCard(canvas, node.x + 46, ry + 2, node.w - 50, rowH - 4, th);
        }
    }
    if (overlay != nullptr && overlay->eventCount > 0U)
    {
        const std::size_t n = std::min<std::size_t>(overlay->eventCount, overlay->events.size());
        for (std::size_t i = 0U; i < n; ++i)
        {
            const auto& ev = overlay->events[i];
            const std::int32_t sl = std::clamp<std::int32_t>(ev.slot, 0, 4);
            const std::int32_t ey = topY + rowH * sl + 3;
            const std::int32_t eh = std::max<std::int32_t>(rowH - 6, 14);
            E72Renderer::FillRoundRect(canvas, node.x + 46, ey, node.w - 56, eh, 3,
                                       E72Renderer::C565(ev.color565));
            E72Renderer::DrawTextVertCentered(canvas, node.x + 52, ey, eh, ev.title,
                                              E72Renderer::C565(0xFFFFU), E72FontFace::Grid14,
                                              node.w - 68);
        }
        return;
    }
    const std::int32_t evY = topY + rowH * 2 + 4;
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
    const std::int32_t lineH = (node.h >= 150) ? 15 : 14;
    for (std::size_t i = 0U; i < count; ++i)
    {
        const std::int32_t ly = node.y + 4 + static_cast<std::int32_t>(i) * lineH;
        if ((ly + lineH) > (node.y + node.h))
        {
            break;
        }
        ColorRgb565 col = (i == 0U) ? E72Renderer::C565(0x87E9U) : E72Renderer::C565(0xE71CU);
        if (node.i1 != 0 && !lines[i].empty())
        {
            const char c0 = lines[i][0];
            if (c0 == '$' || c0 == '>' || lines[i].find('@') != std::string_view::npos)
            {
                col = E72Renderer::C565(0x87E9U);
            }
            else if (c0 == '!' || lines[i].starts_with("ERR") || lines[i].starts_with("[!]"))
            {
                col = E72Renderer::C565(0xF9A6U);
            }
            else if (c0 == '#' || c0 == '-')
            {
                col = E72Renderer::C565(0x7EBFU);
            }
        }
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
