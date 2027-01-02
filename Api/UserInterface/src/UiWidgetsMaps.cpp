/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiUserInterface
 * File:   UiWidgetsMaps.cpp
 * Offline OSM tile viewport, route polyline, teardrop pins, and GPS compass.
 */
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

#include <algorithm>
#include <array>

#include "gbx/Api/Graphics/E72OsmSampleData.hpp"
#include "gbx/Foundation/Format.hpp"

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
        if (px < node.x + 8 || px > node.x + node.w - 22 || py < node.y + 30 ||
            py > node.y + node.h - 18)
        {
            continue;
        }
        const ColorRgb565 fill = (pin.kind == 0U) ? E72Renderer::C565(0x2C85U)
                                                  : ((pin.kind == 1U) ? E72Renderer::C565(0xD122U)
                                                                      : E72Renderer::C565(0x13FFU));
        E72Renderer::FillRoundRect(canvas, px - 5, py + 2, 10, 4, 2, E72Renderer::C565(0x18E3U),
                                   110U);
        E72Renderer::DrawLine(canvas, px, py + 3, px - 6, py - 9, E72Renderer::C565(0x2945U), 3);
        E72Renderer::DrawLine(canvas, px, py + 3, px + 6, py - 9, E72Renderer::C565(0x2945U), 3);
        E72Renderer::DrawLine(canvas, px, py + 1, px - 5, py - 9, fill, 2);
        E72Renderer::DrawLine(canvas, px, py + 1, px + 5, py - 9, fill, 2);
        E72Renderer::FillRoundRect(canvas, px - 8, py - 21, 16, 16, 8, E72Renderer::C565(0x2945U));
        E72Renderer::FillRoundRect(canvas, px - 7, py - 20, 14, 14, 7, fill);
        E72Renderer::FillRoundRect(canvas, px - 3, py - 16, 6, 6, 3, E72Renderer::C565(0xFFFFU));
        if (!pin.label.empty())
        {
            const std::int32_t lw = std::min<std::int32_t>(
                58, E72Renderer::MeasureText(pin.label, E72FontFace::Bold14) + 10);
            DrawBevelBox(canvas, px + 10, py - 21, lw, 16, 2, E72Renderer::C565(0xFFFFU),
                         E72Renderer::C565(0xEF7DU), E72Renderer::C565(0x2945U));
            E72Renderer::DrawTextVertCentered(canvas, px + 15, py - 21, 16, pin.label,
                                              E72Renderer::C565(0x1082U), E72FontFace::Bold14,
                                              lw - 8);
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
        E72Renderer::DrawLine(canvas, node.x + a.x, node.y + a.y, node.x + b.x, node.y + b.y,
                              E72Renderer::C565(0x0973U), 7);
        E72Renderer::DrawLine(canvas, node.x + a.x, node.y + a.y, node.x + b.x, node.y + b.y,
                              E72Renderer::C565(0x571FU), 3);
    }
    const auto& st = overlay->route[0U];
    const auto& en = overlay->route[n - 1U];
    E72Renderer::FillRoundRect(canvas, node.x + st.x - 6, node.y + st.y - 6, 12, 12, 6,
                               E72Renderer::C565(0x2C85U));
    E72Renderer::FillRoundRect(canvas, node.x + en.x - 6, node.y + en.y - 6, 12, 12, 6,
                               E72Renderer::C565(0xD122U));
}

void PaintMapOverlay(const UiTree& tree, const UiNode& node, const MapOverlayData* overlay,
                     Rgb565Canvas& canvas) noexcept
{
    if (overlay != nullptr && overlay->mode == 1U)
    {
        PaintMapRoute(node, overlay, canvas);
        E72Renderer::FillRectAlpha(canvas, node.x, node.y, node.w, 30, E72Renderer::C565(0x1082U),
                                   220U);
        E72Renderer::DrawTextVertCentered(canvas, node.x + 10, node.y + 2, 26, overlay->routeBanner,
                                          E72Renderer::C565(0xFFFFU), E72FontFace::Row17,
                                          node.w - 20);
        E72Renderer::FillRectAlpha(canvas, node.x, node.y + node.h - 20, node.w, 20,
                                   E72Renderer::C565(0x1082U), 215U);
        E72Renderer::DrawTextVertCentered(canvas, node.x + node.w / 2, node.y + node.h - 20, 20,
                                          overlay->routeEta, E72Renderer::C565(0xFFFFU),
                                          E72FontFace::Row17, node.w - 20, E72TextAlign::Center);
    }
    else
    {
        PaintMapPins(node, overlay, canvas);
        const std::int32_t cx = node.x + node.w / 2;
        const std::int32_t cy = node.y + node.h / 2;
        E72Renderer::FillRoundRect(canvas, cx - 7, cy - 7, 14, 14, 7, E72Renderer::C565(0xFFFFU));
        E72Renderer::FillRoundRect(canvas, cx - 5, cy - 5, 10, 10, 5, E72Renderer::C565(0x1B9FU));
        E72Renderer::FillRectAlpha(canvas, node.x, node.y + node.h - 18, node.w, 18,
                                   E72Renderer::C565(0x1082U), 195U);
        E72Renderer::FillRect(canvas, node.x + 8, node.y + node.h - 5, 36, 2,
                              E72Renderer::C565(0xFFFFU));
        E72Renderer::DrawTextVertCentered(canvas, node.x + 50, node.y + node.h - 18, 18,
                                          tree.TextOf(node.text2), E72Renderer::C565(0xFFFFU),
                                          E72FontFace::Small13, 60);
        E72Renderer::DrawTextVertCentered(
            canvas, node.x + node.w - 8, node.y + node.h - 18, 18,
            (overlay != nullptr) ? overlay->sdBadge : "SD:/maps/osm z14",
            E72Renderer::C565(0xEF7DU), E72FontFace::Small13, 140, E72TextAlign::End);
    }
    const int compassX = node.x + 25, compassY = std::min(199, node.y + node.h - 22);
    E72Renderer::FillRoundRect(canvas, compassX - 22, compassY - 22, 44, 44, 22,
                               E72Renderer::C565(0x18E3), 220);
    E72Renderer::StrokeRoundRect(canvas, compassX - 22, compassY - 22, 44, 44, 22,
                                 E72Renderer::C565(0xFFFF));
    E72Renderer::DrawTextCentered(canvas, compassX, compassY - 6, "N", E72Renderer::C565(0xFFFF),
                                  E72FontFace::Small13, 14);
    E72Renderer::DrawLineAA(canvas, compassX, compassY - 3, compassX + 6, compassY + 12,
                            E72Renderer::C565(0xE1C3), 512);
    E72Renderer::DrawLineAA(canvas, compassX, compassY - 3, compassX - 6, compassY + 12,
                            E72Renderer::C565(0xFFFF), 512);
    const std::int32_t zx = node.x + node.w - 20;
    const std::int32_t zy = node.y + 36;
    E72Renderer::FillRoundRect(canvas, zx, zy, 16, 76, 3, E72Renderer::C565(0x18E3U), 210U);
    E72Renderer::DrawTextVertCentered(canvas, zx + 8, zy + 2, 18, "+", E72Renderer::C565(0xFFFFU),
                                      E72FontFace::Bold14, 14, E72TextAlign::Center);
    E72Renderer::FillRect(canvas, zx + 3, zy + 38, 10, 1, E72Renderer::C565(0xCE79U));
    E72Renderer::DrawTextVertCentered(canvas, zx + 8, zy + 56, 18, "-", E72Renderer::C565(0xFFFFU),
                                      E72FontFace::Bold14, 14, E72TextAlign::Center);
}

constexpr std::array<std::int16_t, 36U> kCompassSinQ8{
    0,    44,   88,   128,  165,  196,  222,  241,  252,  256,  252,  241,
    222,  196,  165,  128,  88,   44,   0,    -44,  -88,  -128, -165, -196,
    -222, -241, -252, -256, -252, -241, -222, -196, -165, -128, -88,  -44,
};

void PaintCompassView(const UiNode& node, const MapOverlayData* overlay,
                      Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const std::int32_t cx = node.x + 74;
    const std::int32_t cy = node.y + 66;
    DrawBevelBox(canvas, cx - 54, cy - 54, 108, 108, 54, E72Renderer::C565(0xFFFFU),
                 E72Renderer::C565(0x9492U), E72Renderer::C565(0x2104U));
    DrawBevelBox(canvas, cx - 47, cy - 47, 94, 94, 47, E72Renderer::C565(0x18C3U),
                 E72Renderer::C565(0x3186U), E72Renderer::C565(0x1082U));
    for (std::size_t k = 0U; k < 12U; ++k)
    {
        const std::size_t sIdx = (k * 3U) % 36U;
        const std::int32_t sn = kCompassSinQ8[sIdx];
        const std::int32_t cs = kCompassSinQ8[(sIdx + 9U) % 36U];
        E72Renderer::DrawLine(canvas, cx + (sn * 39) / 256, cy - (cs * 39) / 256,
                              cx + (sn * 44) / 256, cy - (cs * 44) / 256,
                              E72Renderer::C565(0xFFFFU), 2);
    }
    E72Renderer::DrawTextVertCentered(canvas, cx, cy - 37, 14, "N", E72Renderer::C565(0xFFFFU),
                                      E72FontFace::Bold14, 16, E72TextAlign::Center);
    E72Renderer::DrawTextVertCentered(canvas, cx, cy + 23, 14, "S", E72Renderer::C565(0xFFFFU),
                                      E72FontFace::Bold14, 16, E72TextAlign::Center);
    E72Renderer::DrawTextVertCentered(canvas, cx + 30, cy - 7, 14, "E", E72Renderer::C565(0xFFFFU),
                                      E72FontFace::Bold14, 16, E72TextAlign::Center);
    E72Renderer::DrawTextVertCentered(canvas, cx - 30, cy - 7, 14, "W", E72Renderer::C565(0xFFFFU),
                                      E72FontFace::Bold14, 16, E72TextAlign::Center);
    const std::uint32_t headingDeg = ((overlay != nullptr) ? overlay->headingDeg : 34U) % 360U;
    const std::size_t hIdx = static_cast<std::size_t>((headingDeg / 10U) % 36U);
    const std::int32_t hSn = kCompassSinQ8[hIdx];
    const std::int32_t hCs = kCompassSinQ8[(hIdx + 9U) % 36U];
    E72Renderer::DrawLineAA(canvas, cx, cy, cx + (hSn * 30) / 256, cy - (hCs * 30) / 256,
                            E72Renderer::C565(0xE1C3U), 1024);
    E72Renderer::DrawLineAA(canvas, cx, cy, cx - (hSn * 26) / 256, cy + (hCs * 26) / 256,
                            E72Renderer::C565(0xCE79U), 1024);
    E72Renderer::FillRoundRect(canvas, cx - 5, cy - 5, 10, 10, 5, E72Renderer::C565(0xFFFFU));
    static constexpr std::array<std::string_view, 8U> kCardinals{"N", "NE", "E", "SE",
                                                                 "S", "SW", "W", "NW"};
    const std::size_t cardIdx = static_cast<std::size_t>(((headingDeg + 22U) % 360U) / 45U);
    std::array<char, 16U> hdgBuf{};
    foundation::BufferWriter hw{hdgBuf};
    hw.write_u64(headingDeg).write("° ").write(kCardinals[cardIdx]);
    E72Renderer::DrawTextVertCentered(canvas, cx, node.y + 126, 18, hw.view(),
                                      E72Renderer::C565(th.ink), E72FontFace::Row17, 110,
                                      E72TextAlign::Center);
    static constexpr std::array<std::string_view, 6U> kDef{"Fix: 3D · 9/12",  "55.7558° N",
                                                           "37.6173° E",      "Alt: 156 m",
                                                           "Speed: 4.2 km/h", "SD: 148 MB"};
    for (std::size_t i = 0U; i < 6U; ++i)
    {
        const std::string_view val = (overlay != nullptr && !overlay->telemetry[i].empty())
                                         ? overlay->telemetry[i]
                                         : kDef[i];
        const std::int32_t ry = node.y + 6 + static_cast<std::int32_t>(i) * 23;
        DrawBevelBox(canvas, node.x + 148, ry, 162, 20, 3, E72Renderer::C565(0xFFFFU),
                     E72Renderer::C565(0xD6BAU), E72Renderer::C565(0x2945U));
        E72Renderer::DrawTextVertCentered(canvas, node.x + 156, ry, 20, val,
                                          E72Renderer::C565(0x1082U), E72FontFace::Title16, 148);
    }
    E72Renderer::FillRect(canvas, node.x, node.y + node.h - 22, node.w, 22,
                          E72Renderer::C565(0x2945U));
    E72Renderer::FillRoundRect(canvas, node.x + 10, node.y + node.h - 17, 12, 12, 6,
                               E72Renderer::C565(0x6645U));
    E72Renderer::DrawTextVertCentered(canvas, node.x + 28, node.y + node.h - 22, 22,
                                      "Offline Ready", E72Renderer::C565(0xFFFFU),
                                      E72FontFace::Title16, 140);
    E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 10, node.y + node.h - 22, 22,
                                      (overlay != nullptr) ? overlay->sdBadge : "SD:/maps/osm z14",
                                      E72Renderer::C565(0xCE79U), E72FontFace::Small13, 140,
                                      E72TextAlign::End);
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
    const std::int32_t panX = node.i0;
    const std::int32_t panY = node.i1;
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
        bool loaded = false;
        if (overlay != nullptr && overlay->readTileRow != nullptr)
        {
            loaded =
                overlay->readTileRow(overlay->tileCtx, zoom, panX, panY + ry, rowBuf.data(), drawW);
        }
        if (!loaded)
        {
            graphics::e72::DecodeOsmSampleRow(panX, panY + ry, rowBuf.data(), drawW);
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
