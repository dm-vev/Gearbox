// Gearbox6 OS | UserInterface | Map viewport, route and compass.
#include "gbx/Api/Graphics/E72OsmSampleData.hpp"
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>
#include <array>

namespace gbx::api::user_interface::tree::detail
{
namespace
{

using graphics::ColorRgb565;
using graphics::Rgb565Canvas;
using F = graphics::e72::E72FontFace;
using R = graphics::e72::E72Renderer;
using A = graphics::e72::E72TextAlign;

constexpr std::array<std::int16_t, 36U> kCompassSinQ8{
    0,    44,   88,   128,  165,  196,  222,  241,  252,  256,  252,  241,
    222,  196,  165,  128,  88,   44,   0,    -44,  -88,  -128, -165, -196,
    -222, -241, -252, -256, -252, -241, -222, -196, -165, -128, -88,  -44,
};

void DrawSignalCacheMeter(Rgb565Canvas& canvas, std::int32_t rightX, std::int32_t bottomY,
                          std::string_view label, std::uint8_t activeSegs) noexcept
{
    const std::int32_t bx = rightX - 42, by = bottomY - 9;
    R::DrawTextVertCentered(canvas, rightX, by - 13, 13, label, R::C565(0x1082U), F::Small13, 96,
                            A::End),
        R::DrawTextVertCentered(canvas, rightX - 1, by - 14, 13, label, R::C565(0xFFFFU),
                                F::Small13, 96, A::End),
        R::FillRect(canvas, bx, by, 42, 9, R::C565(0x0000U));
    for (std::int32_t i = 0; i < 10; ++i)
    {
        R::FillRect(canvas, bx + 2 + i * 4, by + 2, 2, 5,
                    R::C565(i < static_cast<std::int32_t>(activeSegs) ? 0xFFE0U : 0x6B4DU));
    }
}

void DrawZoomPill(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t h,
                  std::uint8_t zoom, bool fullSlider) noexcept
{
    const std::int32_t w = 13;
    R::FillRoundRect(canvas, x, y, w, h, 5, R::C565(0x10A1U), 228U);
    R::StrokeRoundRect(canvas, x, y, w, h, 5, R::C565(0x528AU), 190U);
    R::FillRect(canvas, x + 3, y + 5, 7, 2, R::C565(0xFFFFU));
    R::DrawTextVertCentered(canvas, x + 6, y + 9, 13, "#", R::C565(0xFFFFU), F::Small13, 12,
                            A::Center);
    if (fullSlider && h >= 72)
    {
        R::FillRect(canvas, x + 2, y + 23, w - 4, 1, R::C565(0x738EU));
        R::FillRect(canvas, x + 2, y + h - 25, w - 4, 1, R::C565(0x738EU));
        const std::int32_t trackTop = y + 27;
        const std::int32_t trackH = std::max<std::int32_t>(h - 58, 12);
        const std::int32_t norm =
            std::clamp<std::int32_t>(18 - static_cast<std::int32_t>(zoom), 0, 18);
        const std::int32_t ty = trackTop + (norm * (trackH - 4)) / 18;
        R::FillRoundRect(canvas, x + 2, ty, w - 4, 4, 2, R::C565(0xFFFFU));
    }
    else
    {
        R::FillRect(canvas, x + 2, y + h / 2, w - 4, 1, R::C565(0x738EU));
    }
    R::DrawTextVertCentered(canvas, x + 6, y + h - 23, 13, "*", R::C565(0xFFFFU), F::Small13, 12,
                            A::Center);
    R::FillRect(canvas, x + 3, y + h - 8, 7, 2, R::C565(0xFFFFU));
    R::FillRect(canvas, x + 5, y + h - 10, 3, 6, R::C565(0xFFFFU));
}

void DrawE72Reticle(Rgb565Canvas& canvas, std::int32_t cx, std::int32_t cy, bool gpsLocked) noexcept
{
    constexpr std::int32_t r = 10, arm = 5;
    const ColorRgb565 blk = R::C565(0x0000U);
    R::FillRoundRect(canvas, cx - r - 1, cy - r - 1, (r + 1) * 2, (r + 1) * 2, 5, R::C565(0xFFFFU),
                     72U);
    R::FillRect(canvas, cx - r, cy - r, arm, 2, blk),
        R::FillRect(canvas, cx - r, cy - r, 2, arm, blk);
    R::FillRect(canvas, cx + r - arm, cy - r, arm, 2, blk),
        R::FillRect(canvas, cx + r - 2, cy - r, 2, arm, blk);
    R::FillRect(canvas, cx - r, cy + r - 2, arm, 2, blk),
        R::FillRect(canvas, cx - r, cy + r - arm, 2, arm, blk);
    R::FillRect(canvas, cx + r - arm, cy + r - 2, arm, 2, blk),
        R::FillRect(canvas, cx + r - 2, cy + r - arm, 2, arm, blk);
    if (gpsLocked)
    {
        R::FillRoundRect(canvas, cx - 4, cy - 4, 8, 8, 4, R::C565(0xFFFFU)),
            R::FillRoundRect(canvas, cx - 3, cy - 3, 6, 6, 3, R::C565(0x1B9FU));
    }
}

void DrawGeodeticScaleBar(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                          std::string_view scaleLbl) noexcept
{
    R::FillRectAlpha(canvas, x, y, w, 13, R::C565(0x5AEBU), 185U);
    R::DrawTextVertCentered(canvas, x + 54, y, 13, "2", R::C565(0xFFFFU), F::Small13, 24,
                            A::Center),
        R::DrawTextVertCentered(canvas, x + w / 2, y, 13, scaleLbl.empty() ? "200 m" : scaleLbl,
                                R::C565(0xFFFFU), F::Small13, 72, A::Center),
        R::DrawTextVertCentered(canvas, x + w - 54, y, 13, "2", R::C565(0xFFFFU), F::Small13, 24,
                                A::Center);
    const std::int32_t segW = w / 5;
    for (std::int32_t i = 0; i < 5; ++i)
    {
        R::FillRect(canvas, x + i * segW, y + 13, (i == 4) ? (w - i * segW) : segW, 8,
                    R::C565((i & 1) == 0 ? 0x0000U : 0xFFFFU));
    }
}

void PaintMapPins(const UiNode& node, const MapOverlayData* overlay, Rgb565Canvas& canvas) noexcept
{
    if (overlay == nullptr)
    {
        return;
    }
    const std::int32_t cx = node.x + node.w / 2, cy = node.y + node.h / 2;
    const std::size_t count = std::min<std::size_t>(overlay->pinCount, overlay->pins.size());
    for (std::size_t i = 0U; i < count; ++i)
    {
        const auto& pin = overlay->pins[i];
        const std::int32_t px = cx + pin.dx, py = cy + pin.dy;
        if (px < node.x + 10 || px > node.x + node.w - 26 || py < node.y + 36 ||
            py > node.y + node.h - 28)
        {
            continue;
        }
        const ColorRgb565 fill = (pin.kind == 0U)
                                     ? R::C565(0x2C85U)
                                     : ((pin.kind == 1U) ? R::C565(0xD122U) : R::C565(0x13FFU));
        R::DrawLine(canvas, px, py + 2, px - 5, py - 8, R::C565(0x2945U), 2),
            R::DrawLine(canvas, px, py + 2, px + 5, py - 8, R::C565(0x2945U), 2),
            R::FillRoundRect(canvas, px - 7, py - 18, 14, 14, 7, R::C565(0x2945U)),
            R::FillRoundRect(canvas, px - 6, py - 17, 12, 12, 6, fill),
            R::FillRoundRect(canvas, px - 2, py - 13, 4, 4, 2, R::C565(0xFFFFU));
        if (!pin.label.empty())
        {
            const int lw = std::min<std::int32_t>(54, R::MeasureText(pin.label, F::Small13) + 8);
            const int labelX = px + 9 + lw <= node.x + node.w - 17 ? px + 9 : px - 9 - lw;
            DrawBevelBox(canvas, labelX, py - 18, lw, 14, 2, R::C565(0xFE66U), R::C565(0xED20U),
                         R::C565(0x2104U));
            R::DrawTextVertCentered(canvas, labelX + 4, py - 18, 14, pin.label, R::C565(0x0000U),
                                    F::Small13, lw - 6);
        }
    }
}

void PaintMapRoute(const UiNode& node, const MapOverlayData* overlay, Rgb565Canvas& canvas) noexcept
{
    if (overlay == nullptr || overlay->routeCount < 2U)
    {
        return;
    }
    const std::size_t n = std::min<std::size_t>(overlay->routeCount, overlay->route.size());
    for (std::size_t i = 0U; i + 1U < n; ++i)
    {
        const auto& a = overlay->route[i];
        const auto& b = overlay->route[i + 1U];
        if (overlay->routeBreaks & (1U << (i + 1U)))
            continue;
        R::DrawLine(canvas, node.x + a.x, node.y + a.y, node.x + b.x, node.y + b.y,
                    R::C565(0x028FU), 9);
        R::DrawLine(canvas, node.x + a.x, node.y + a.y, node.x + b.x, node.y + b.y,
                    R::C565(0x05BFU), 6);
    }
    if (overlay->readTileRow)
        return;
    static constexpr std::array<std::string_view, 5U> kStepLbl{"0", "3", "5", "6", "7"};
    for (std::size_t i = 0U; i < n && i < kStepLbl.size(); ++i)
    {
        const std::int32_t wx = node.x + overlay->route[i].x, wy = node.y + overlay->route[i].y;
        R::FillRect(canvas, wx - 7, wy - 7, 15, 13, R::C565(0xFFFFU)),
            R::StrokeRoundRect(canvas, wx - 7, wy - 7, 15, 13, 0, R::C565(0x2104U)),
            R::DrawTextVertCentered(canvas, wx, wy - 7, 13, kStepLbl[i], R::C565(0x0000U),
                                    F::Small13, 13, A::Center);
    }
    const auto& st = overlay->route[0U];
    const auto& en = overlay->route[n - 1U];
    R::FillRect(canvas, node.x + st.x + 8, node.y + st.y - 16, 12, 9, R::C565(0x03DFU)),
        R::FillRect(canvas, node.x + st.x + 7, node.y + st.y - 16, 1, 16, R::C565(0x2104U));
    R::FillRect(canvas, node.x + en.x + 8, node.y + en.y - 16, 12, 9, R::C565(0xFFFFU)),
        R::FillRect(canvas, node.x + en.x + 8, node.y + en.y - 16, 6, 4, R::C565(0x1082U)),
        R::FillRect(canvas, node.x + en.x + 14, node.y + en.y - 12, 6, 5, R::C565(0x1082U)),
        R::FillRect(canvas, node.x + en.x + 7, node.y + en.y - 16, 1, 16, R::C565(0x2104U));
}

void PaintMapOverlay(const UiTree& tree, const UiNode& node, const MapOverlayData* overlay,
                     Rgb565Canvas& canvas) noexcept
{
    const auto zoom = static_cast<std::uint8_t>(std::clamp<std::int32_t>(node.i2, 0, 18));
    if (overlay != nullptr && overlay->mode == 1U)
    {
        PaintMapRoute(node, overlay, canvas);
        R::FillRectAlpha(canvas, node.x, node.y, 240, 16, R::C565(0x1082U), 225U);
        R::DrawTextVertCentered(canvas, node.x + 6, node.y, 16, overlay->routeEta, R::C565(0xEF7DU),
                                F::Small13, 228);
        const std::int32_t cx = node.x + 24, cy = node.y + node.h - 24;
        R::FillRoundRect(canvas, cx - 19, cy - 19, 38, 38, 19, R::C565(0x18E3U), 215U);
        R::StrokeRoundRect(canvas, cx - 19, cy - 19, 38, 38, 19, R::C565(0xFFFFU));
        R::DrawTextCentered(canvas, cx, cy - 5, "N", R::C565(0xFFFFU), F::Small13, 14);
        R::DrawLineAA(canvas, cx, cy - 2, cx + 5, cy + 10, R::C565(0xFFFFU), 512);
        R::DrawLineAA(canvas, cx, cy - 2, cx - 5, cy + 10, R::C565(0xFFFFU), 512);
        DrawZoomPill(canvas, node.x + node.w - 15, node.y + 58, 56, zoom, false);
        DrawSignalCacheMeter(canvas, node.x + node.w - 6, node.y + node.h - 4, overlay->cacheSize,
                             2U);
        return;
    }
    PaintMapRoute(node, overlay, canvas);
    PaintMapPins(node, overlay, canvas);
    R::FillRectAlpha(canvas, node.x, node.y, node.w, 14, R::C565(0x2104U), 215U);
    R::DrawTextVertCentered(canvas, node.x + 6, node.y, 14, tree.TextOf(node.text0),
                            R::C565(0xFFFFU), F::Small13, 180);
    R::DrawTextVertCentered(canvas, node.x + node.w - 6, node.y, 14,
                            (overlay != nullptr) ? overlay->sdBadge : "SD:/maps/osm z14",
                            R::C565(0xDEFB), F::Small13, 130, A::End);
    DrawE72Reticle(canvas, node.x + node.w / 2, node.y + node.h / 2,
                   overlay != nullptr && overlay->gpsLocked);
    if (overlay && overlay->readTileRow)
        DrawSignalCacheMeter(canvas, node.x + node.w - 26, node.y + node.h - 4, overlay->cacheSize,
                             2);
    DrawZoomPill(canvas, node.x + node.w - 15, node.y + 18, node.h - 43, zoom, true);
    DrawGeodeticScaleBar(canvas, node.x, node.y + node.h - 21, node.w, tree.TextOf(node.text2));
}

void PaintCompassView(const UiNode& node, const MapOverlayData* overlay,
                      Rgb565Canvas& canvas) noexcept
{
    R::FillRect(canvas, node.x, node.y, node.w, node.h, R::C565(0xCE59U));
    R::FillRect(canvas, node.x, node.y, node.w, 14, R::C565(0x2945U));
    R::DrawTextVertCentered(canvas, node.x + 6, node.y, 14, "GPS & Compass", R::C565(0xFFFFU),
                            F::Small13, 140);
    R::DrawTextVertCentered(canvas, node.x + node.w - 6, node.y, 14,
                            (overlay != nullptr) ? overlay->sdBadge : "SD:/maps/osm z14",
                            R::C565(0xDEFB), F::Small13, 160, A::End);
    const std::int32_t cx = node.x + 56, cy = node.y + 88;
    R::FillRoundRect(canvas, cx - 44, cy - 44, 88, 88, 44, R::C565(0xC8A2U)),
        R::FillRoundRect(canvas, cx - 39, cy - 39, 78, 78, 39, R::C565(0x4A69U)),
        R::StrokeRoundRect(canvas, cx - 39, cy - 39, 78, 78, 39, R::C565(0x2104U));
    for (std::size_t k = 0U; k < 12U; ++k)
    {
        const std::size_t sIdx = (k * 3U) % 36U;
        const std::int32_t sn = kCompassSinQ8[sIdx], cs = kCompassSinQ8[(sIdx + 9U) % 36U];
        R::DrawLine(canvas, cx + (sn * 31) / 256, cy - (cs * 31) / 256, cx + (sn * 36) / 256,
                    cy - (cs * 36) / 256, R::C565(0xEF7DU), 2);
    }
    R::DrawTextVertCentered(canvas, cx, cy - 31, 13, "N", R::C565(0xFFFFU), F::Bold14, 14,
                            A::Center),
        R::DrawTextVertCentered(canvas, cx, cy + 18, 13, "S", R::C565(0xEF7DU), F::Small13, 14,
                                A::Center),
        R::DrawTextVertCentered(canvas, cx + 25, cy - 6, 13, "E", R::C565(0xEF7DU), F::Small13, 14,
                                A::Center),
        R::DrawTextVertCentered(canvas, cx - 25, cy - 6, 13, "W", R::C565(0xEF7DU), F::Small13, 14,
                                A::Center);
    const std::uint32_t headingDeg = ((overlay != nullptr) ? overlay->headingDeg : 34U) % 360U;
    const std::size_t hIdx = static_cast<std::size_t>((headingDeg / 10U) % 36U);
    const std::int32_t hSn = kCompassSinQ8[hIdx], hCs = kCompassSinQ8[(hIdx + 9U) % 36U];
    R::DrawLineAA(canvas, cx, cy, cx + (hSn * 25) / 256, cy - (hCs * 25) / 256, R::C565(0xE1C3U),
                  1024);
    R::DrawLineAA(canvas, cx, cy, cx - (hSn * 22) / 256, cy + (hCs * 22) / 256, R::C565(0xDEDBU),
                  1024);
    R::FillRoundRect(canvas, cx - 4, cy - 4, 8, 8, 4, R::C565(0xFFFFU));
    static constexpr std::array<std::string_view, 8U> kCard{"N", "NE", "E", "SE",
                                                            "S", "SW", "W", "NW"};
    std::array<char, 16U> hdgBuf{};
    foundation::BufferWriter hw{hdgBuf};
    hw.write_u64(headingDeg).write("° ").write(kCard[((headingDeg + 22U) % 360U) / 45U]);
    R::DrawTextVertCentered(canvas, cx, node.y + 144, 18, hw.view(), R::C565(0x1082U), F::Row17, 96,
                            A::Center);
    static constexpr std::array<std::string_view, 6U> kDef{"Fix: 3D · 9/12",  "55.7558° N",
                                                           "37.6173° E",      "Alt: 156 m",
                                                           "Speed: 4.2 km/h", "SD: 148 MB"};
    for (std::size_t i = 0U; i < 6U; ++i)
    {
        const std::string_view val = (overlay != nullptr && !overlay->telemetry[i].empty())
                                         ? overlay->telemetry[i]
                                         : kDef[i];
        const std::int32_t ry = node.y + 34 + static_cast<std::int32_t>(i) * 23;
        if (i == 0U)
        {
            DrawBevelBox(canvas, node.x + 114, ry, 196, 21, 3, R::C565(0xFFFFU), R::C565(0xDEDBU),
                         R::C565(0x2945U));
        }
        R::DrawTextVertCentered(canvas, node.x + 122, ry, 21, val, R::C565(0x0000U), F::Title16,
                                184);
    }
    DrawSignalCacheMeter(canvas, node.x + node.w - 6, node.y + node.h - 4,
                         (overlay != nullptr) ? overlay->cacheSize : "148 MB",
                         (overlay != nullptr && overlay->gpsLocked) ? 7U : 2U);
}

} // namespace

void PaintMapNode(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto* overlay = static_cast<const MapOverlayData*>(node.userData);
    if (overlay != nullptr && overlay->mode == 2U)
    {
        PaintCompassView(node, overlay, canvas);
        return;
    }
    const auto prevClip = canvas.ClipRect();
    canvas.SetClipRect(prevClip.intersection(
        {static_cast<std::int16_t>(node.x), static_cast<std::int16_t>(node.y),
         static_cast<std::uint16_t>(node.w), static_cast<std::uint16_t>(node.h)}));
    const std::int32_t panX = node.i0, panY = node.i1;
    const auto zoom = static_cast<std::uint8_t>(std::clamp<std::int32_t>(node.i2, 0, 18));
    std::array<std::uint16_t, 320U> rowBuf{};
    const std::int32_t drawW = std::min<std::int32_t>(node.w, 320);
    for (std::int32_t ry = 0; ry < node.h; ++ry)
    {
        const std::int32_t py = node.y + ry;
        if (py < canvas.ClipRect().top() || py >= canvas.ClipRect().bottom())
        {
            continue;
        }
        if (overlay && overlay->readTileRow)
        {
            if (!overlay->readTileRow(overlay->tileCtx, zoom, panX, panY + ry, rowBuf.data(),
                                      drawW))
                rowBuf.fill(0xF79E);
        }
        else
        {
            graphics::e72::DecodeOsmSampleRow(panX, panY + ry, rowBuf.data(), drawW);
            const bool isRoute = (overlay != nullptr && overlay->mode == 1U);
            const ColorRgb565 tint = isRoute ? R::C565(0x31E4U) : R::C565(0xFFB9U);
            for (std::int32_t rx = 0; rx < drawW; ++rx)
            {
                rowBuf[static_cast<std::size_t>(rx)] =
                    R::Blend(R::C565(rowBuf[static_cast<std::size_t>(rx)]), tint,
                             isRoute ? 156U : 56U)
                        .raw();
            }
        }
        auto dst = canvas.MutableRowPixels(static_cast<std::uint16_t>(py));
        for (std::int32_t rx = 0; rx < drawW; ++rx)
        {
            const std::int32_t px = node.x + rx;
            if (px >= canvas.ClipRect().left() && px < canvas.ClipRect().right())
            {
                dst[static_cast<std::size_t>(px)] = rowBuf[static_cast<std::size_t>(rx)];
            }
        }
    }
    PaintMapOverlay(tree, node, overlay, canvas);
    canvas.SetClipRect(prevClip);
}

} // namespace gbx::api::user_interface::tree::detail
