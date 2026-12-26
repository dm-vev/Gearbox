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

void PaintCalendarWeek(const UiNode& node, const CalendarOverlayData* overlay,
                       Rgb565Canvas& canvas) noexcept
{
    static constexpr std::array<std::string_view, 7U> kDays{"Mon", "Tue", "Wed", "Thu",
                                                            "Fri", "Sat", "Sun"};
    const std::int32_t rulerW = 26;
    const std::int32_t colW = (node.w - rulerW) / 7;
    E72Renderer::FillRect(canvas, node.x, node.y, node.w, 20, E72Renderer::C565(0x3186U));
    for (std::size_t d = 0U; d < 7U; ++d)
    {
        const std::int32_t cx = node.x + rulerW + static_cast<std::int32_t>(d) * colW;
        const bool act = (d == overlay->activeDay);
        if (act)
        {
            E72Renderer::FillRect(canvas, cx, node.y, colW, 20, E72Renderer::C565(0x1082U));
            E72Renderer::FillRect(canvas, cx, node.y + 20, colW, node.h - 20,
                                  E72Renderer::C565(0xFFFFU));
            E72Renderer::StrokeRoundRect(canvas, cx, node.y + 20, colW, node.h - 20, 0,
                                         E72Renderer::C565(0x1082U));
        }
        E72Renderer::DrawTextVertCentered(
            canvas, cx + colW / 2, node.y, 20, kDays[d], E72Renderer::C565(0xFFFFU),
            act ? E72FontFace::Bold14 : E72FontFace::Small13, colW - 2, E72TextAlign::Center);
        E72Renderer::FillRect(canvas, cx, node.y + 20, 1, node.h - 20, E72Renderer::C565(0xD6BAU));
    }
    const std::int32_t slotH = (node.h - 20) / 6;
    static constexpr std::array<std::string_view, 6U> kHr{"08", "10", "12", "14", "16", "18"};
    for (std::int32_t r = 0; r < 6; ++r)
    {
        const std::int32_t ry = node.y + 20 + r * slotH;
        E72Renderer::FillRect(canvas, node.x + rulerW, ry, node.w - rulerW, 1,
                              E72Renderer::C565(0xD6BAU));
        E72Renderer::DrawTextVertCentered(canvas, node.x + rulerW - 3, ry, 14, kHr[r],
                                          E72Renderer::C565(0x3186U), E72FontFace::Small13, 22,
                                          E72TextAlign::End);
    }
    const std::size_t n = std::min<std::size_t>(overlay->eventCount, overlay->events.size());
    for (std::size_t i = 0U; i < n; ++i)
    {
        const auto& ev = overlay->events[i];
        const std::int32_t dx = node.x + rulerW + std::min<std::int32_t>(ev.day, 6) * colW + 3;
        const std::int32_t ey = node.y + 22 + std::min<std::int32_t>(ev.slot, 5) * slotH;
        const std::int32_t eh = std::max<std::int32_t>(ev.span * slotH - 4, 12);
        E72Renderer::FillRoundRect(canvas, dx, ey, colW - 6, eh, 2, E72Renderer::C565(ev.color565));
    }
}

void PaintCalendarGrid(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const auto* overlay = static_cast<const CalendarOverlayData*>(node.userData);
    E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h, E72Renderer::C565(th.paper));
    if (overlay != nullptr && overlay->weekMode != 0U)
    {
        PaintCalendarWeek(node, overlay, canvas);
        return;
    }
    const std::int32_t topY =
        node.y + ((overlay != nullptr && !overlay->dayLabel.empty()) ? 22 : 0);
    if (topY > node.y)
    {
        E72Renderer::FillRect(canvas, node.x, node.y, node.w, 22, E72Renderer::C565(0xE71CU));
        E72Renderer::FillRect(canvas, node.x, node.y + 21, node.w, 1, E72Renderer::C565(0x9492U));
        E72Renderer::DrawTextVertCentered(canvas, node.x + 8, node.y, 22, overlay->dayLabel,
                                          E72Renderer::C565(0x1082U), E72FontFace::Row17,
                                          node.w - 16);
    }
    const std::int32_t rowH = std::max<std::int32_t>((node.y + node.h - topY) / 4, 24);
    const std::size_t n = (overlay != nullptr)
                              ? std::min<std::size_t>(overlay->eventCount, overlay->events.size())
                              : 0U;
    for (std::size_t i = 0U; i < n && i < 4U; ++i)
    {
        const auto& ev = overlay->events[i];
        const std::int32_t ry = topY + static_cast<std::int32_t>(i) * rowH;
        if (static_cast<std::int32_t>(i) == node.i0)
        {
            DrawSelectionCard(canvas, node.x + 2, ry + 1, node.w - 4, rowH - 2, th);
        }
        else if (i > 0U)
        {
            E72Renderer::FillRect(canvas, node.x + 6, ry, node.w - 12, 1,
                                  E72Renderer::C565(0xD6BAU));
        }
        E72Renderer::FillRect(canvas, node.x + 56, ry + 6, 4, rowH - 12,
                              E72Renderer::C565(ev.color565));
        E72Renderer::DrawTextVertCentered(canvas, node.x + 66, ry, rowH, ev.title,
                                          E72Renderer::C565(0x1082U), E72FontFace::Row17,
                                          node.w - 78);
    }
    if (n == 0U)
    {
        E72Renderer::DrawTextVertCentered(canvas, node.x + node.w / 2, topY, node.h - 22,
                                          tree.TextOf(node.text0), E72Renderer::C565(0x52AAU),
                                          E72FontFace::Title16, node.w - 20, E72TextAlign::Center);
    }
}

void PaintTerminalPane(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    DrawBevelBox(canvas, node.x + 4, node.y + 3, node.w - 8, node.h - 6, 4,
                 E72Renderer::C565(0x6B6DU), E72Renderer::C565(0xF79EU),
                 E72Renderer::C565(0x2104U));
    DrawBevelBox(canvas, node.x + 6, node.y + 5, node.w - 12, node.h - 10, 3,
                 E72Renderer::C565(0x0841U), E72Renderer::C565(0x9CD3U),
                 E72Renderer::C565(0x1082U));
    E72Renderer::FillRect(canvas, node.x + 7, node.y + 6, node.w - 14, node.h - 12,
                          E72Renderer::C565(0x10A3U));
    const auto* lines = static_cast<const std::string_view*>(node.userData);
    const auto count = static_cast<std::size_t>(std::max<std::int32_t>(node.i0, 0));
    if (lines == nullptr)
    {
        return;
    }
    const std::int32_t lineH = (node.h >= 150) ? 18 : 15;
    for (std::size_t i = 0U; i < count; ++i)
    {
        const std::int32_t ly = node.y + 10 + static_cast<std::int32_t>(i) * lineH;
        if ((ly + lineH) > (node.y + node.h - 8))
        {
            break;
        }
        ColorRgb565 col = E72Renderer::C565(0x6F2CU);
        if (!lines[i].empty())
        {
            if (lines[i].starts_with("[WRN]") || lines[i].starts_with("SRAM") ||
                lines[i].starts_with("Loaded:") || lines[i].starts_with("ESP-ROM"))
            {
                col = E72Renderer::C565(0xFDC7U);
            }
            else if (lines[i].starts_with("ERR") || lines[i].starts_with("[ERR]"))
            {
                col = E72Renderer::C565(0xF9A6U);
            }
            else if (!lines[i].starts_with("gbx$") && !lines[i].starts_with("ops@") &&
                     !lines[i].starts_with("[INF]"))
            {
                col = E72Renderer::C565(0xE71CU);
            }
        }
        E72Renderer::DrawTextVertCentered(canvas, node.x + 12, ly, lineH, lines[i], col,
                                          E72FontFace::Mono14, node.w - 24);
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
    const std::int32_t dx = node.x + (node.w - srcW) / 2;
    const std::int32_t dy = node.y + (node.h - srcH) / 2;
    DrawBevelBox(canvas, dx - 4, dy - 4, srcW + 8, srcH + 8, 4, E72Renderer::C565(0xCE79U),
                 E72Renderer::C565(0x52AAU), E72Renderer::C565(0x18E3U));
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
        PaintMapNode(tree, node, canvas);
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
