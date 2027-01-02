/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   UiWidgetsE72.cpp
 *
 * Themed declarative UI widget drawing primitives for cards, lists, and headers.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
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

void FillMountainRidge(Rgb565Canvas& canvas, std::int32_t ox, std::int32_t oy,
                       const std::int16_t* vx, const std::int16_t* vy, std::size_t n,
                       std::int32_t baseY, ColorRgb565 col) noexcept
{
    for (std::size_t i = 0U; i + 1U < n; ++i)
    {
        const std::int32_t x0 = vx[i], x1 = vx[i + 1U], y0 = vy[i], y1 = vy[i + 1U];
        const std::int32_t dx = std::max<std::int32_t>(x1 - x0, 1);
        for (std::int32_t x = x0; x <= x1; ++x)
        {
            const std::int32_t topY = y0 + ((y1 - y0) * (x - x0)) / dx;
            if (topY < baseY)
            {
                R::FillRect(canvas, ox + x, oy + topY, 1, baseY - topY, col);
            }
        }
    }
}

void DrawAlbumArt(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y) noexcept
{
    // Exact Astra 88x88 sunset/lake/mountains/pines/birds cover art in beveled chrome frame.
    DrawBevelBox(canvas, x - 3, y - 3, 95, 95, 3, R::C565(0xFFDFU), R::C565(0x9CD4U),
                 R::C565(0x18C4U));
    R::FillRect(canvas, x - 1, y - 1, 90, 90, R::C565(0x18C4U));
    R::FillRoundGradV(canvas, x, y, 88, 22, 0, R::C565(0x12AFU), R::C565(0x75B7U));
    R::FillRoundGradV(canvas, x, y + 22, 88, 20, 0, R::C565(0x75B7U), R::C565(0xFE50U));
    R::FillRoundGradV(canvas, x, y + 42, 88, 15, 0, R::C565(0xFE50U), R::C565(0xFB89U));
    R::FillRoundRect(canvas, x + 42, y + 18, 28, 28, 14, R::C565(0xFF97U));
    static constexpr std::int16_t kFarX[7]{0, 15, 34, 42, 54, 75, 87};
    static constexpr std::int16_t kFarY[7]{37, 27, 44, 39, 46, 30, 39};
    static constexpr std::int16_t kNearX[7]{0, 16, 24, 46, 66, 70, 87};
    static constexpr std::int16_t kNearY[7]{25, 38, 36, 51, 43, 44, 28};
    FillMountainRidge(canvas, x, y, kFarX, kFarY, 7U, 56, R::C565(0xA2CCU));
    FillMountainRidge(canvas, x, y, kNearX, kNearY, 7U, 57, R::C565(0x41ECU));
    R::FillRoundGradV(canvas, x, y + 55, 88, 17, 0, R::C565(0xFDEEU), R::C565(0xBB90U));
    R::FillRoundGradV(canvas, x, y + 72, 88, 16, 0, R::C565(0xBB90U), R::C565(0x320CU));
    for (std::int32_t i = 0; i < 13; ++i)
    {
        const std::int32_t rw = 3 + ((i * 13) % 17);
        R::FillRect(canvas, x + 55 - (rw >> 1), y + 56 + i * 2, rw, 1, R::C565(0xFF13U));
    }
    const ColorRgb565 dark = R::C565(0x1168U);
    for (std::int32_t r = 0; r < 18; ++r)
    {
        R::FillRect(canvas, x, y + 40 + r, (r * 42) / 18, 1, dark);
        R::FillRect(canvas, x + 88 - (r * 28) / 18, y + 43 + r, (r * 28) / 18, 1, dark);
    }
    for (std::int32_t r = 0; r < 22; ++r)
    {
        R::FillRect(canvas, x, y + 71 + (r * 17) / 22, 16 + r * 2, 1, dark);
        R::FillRect(canvas, x + 88 - (r * 38) / 22, y + 66 + r, (r * 38) / 22, 1, dark);
    }
    static constexpr std::int16_t kPines[5][3]{
        {5, 23, 37}, {14, 32, 25}, {22, 40, 16}, {75, 35, 22}, {83, 24, 34}};
    for (const auto& p : kPines)
    {
        for (std::int32_t j = 0; j < 4; ++j)
        {
            const std::int32_t ty = y + p[1] + (j * p[2]) / 5,
                               th = std::max<std::int32_t>((p[2] * 34) / 100, 4);
            for (std::int32_t dy = 0; dy < th; ++dy)
            {
                const std::int32_t hw = ((2 + j) * dy) / th;
                R::FillRect(canvas, x + p[0] - hw, ty + dy, hw * 2 + 1, 1, dark);
            }
        }
    }
    const ColorRgb565 bird = R::C565(0x21A9U);
    R::DrawLineAA(canvas, x + 18, y + 15, x + 23, y + 18, bird, 256);
    R::DrawLineAA(canvas, x + 23, y + 18, x + 29, y + 13, bird, 256);
    R::DrawLineAA(canvas, x + 32, y + 10, x + 35, y + 12, bird, 256);
    R::DrawLineAA(canvas, x + 35, y + 12, x + 39, y + 9, bird, 256);
}

void DrawTransportBtn(Rgb565Canvas& canvas, std::int32_t cx, std::int32_t cy, std::int32_t dir,
                      bool playing) noexcept
{
    const std::int32_t r = (dir == 0) ? 23 : 18;
    const ColorRgb565 ink = R::C565(0x18C4U);
    R::FillRoundRect(canvas, cx - r - 2, cy - r - 1, (r + 2) * 2, (r + 2) * 2, r + 2,
                     R::C565(0xFFFFU), 96U);
    DrawBevelBox(canvas, cx - r - 2, cy - r - 2, (r + 2) * 2, (r + 2) * 2, r + 2, R::C565(0x1083U),
                 R::C565(0x4209U), ink);
    DrawBevelBox(canvas, cx - r, cy - r, r * 2, r * 2, r, R::C565(0xFFFFU), R::C565(0xB597U),
                 R::C565(0x8C52U));
    R::StrokeRoundRect(canvas, cx - r + 2, cy - r + 2, (r - 2) * 2, (r - 2) * 2, r - 2,
                       R::C565(0xFFFFU), 180U);
    if (dir == 0)
    {
        if (playing)
        {
            R::FillRoundRect(canvas, cx - 8, cy - 9, 6, 18, 1, ink);
            R::FillRoundRect(canvas, cx + 2, cy - 9, 6, 18, 1, ink);
            return;
        }
        for (std::int32_t d = 0; d < 14; ++d)
        {
            const std::int32_t hh = ((14 - d) * 10) / 14;
            R::FillRect(canvas, cx - 5 + d, cy - hh, 1, hh * 2 + 1, ink);
        }
        return;
    }
    R::FillRect(canvas, (dir > 0) ? (cx + 4) : (cx - 8), cy - 7, 4, 14, ink);
    for (std::int32_t d = 0; d < 11; ++d)
    {
        const std::int32_t hh = ((11 - d) * 7) / 11;
        R::FillRect(canvas, (dir > 0) ? (cx - 8 + d) : (cx + 8 - d), cy - hh, 1, hh * 2 + 1, ink);
    }
}

void DrawNowPlayingFooter(Rgb565Canvas& canvas, std::int32_t x, std::int32_t cy,
                          std::uint32_t volPct, bool playing) noexcept
{
    DrawTransportBtn(canvas, x + 109, cy, -1, playing);
    DrawTransportBtn(canvas, x + 160, cy, 0, playing);
    DrawTransportBtn(canvas, x + 211, cy, 1, playing);
    R::FillRect(canvas, x + 10, cy - 3, 6, 7, R::C565(0xFFFFU));
    R::DrawLineAA(canvas, x + 15, cy - 3, x + 20, cy - 8, R::C565(0xFFFFU), 512);
    R::DrawLineAA(canvas, x + 15, cy + 3, x + 20, cy + 8, R::C565(0xFFFFU), 512);
    R::FillRect(canvas, x + 20, cy - 8, 2, 17, R::C565(0xFFFFU));
    R::DrawLineAA(canvas, x + 24, cy - 4, x + 26, cy, R::C565(0xFFFFU), 256);
    R::DrawLineAA(canvas, x + 26, cy, x + 24, cy + 4, R::C565(0xFFFFU), 256);
    const std::int32_t lit = static_cast<std::int32_t>((volPct * 8U + 50U) / 100U);
    for (std::int32_t i = 0; i < 8; ++i)
    {
        const std::int32_t bh = 5 + i, by = cy + 4 - i;
        (i < lit) ? DrawBevelBox(canvas, x + 32 + i * 5, by, 4, bh, 1, R::C565(0xFFFFU),
                                 R::C565(0xBEBDU), R::C565(0x18C4U))
                  : R::FillRect(canvas, x + 32 + i * 5, by, 4, bh, R::C565(0x8410U));
    }
    const ColorRgb565 ic = R::C565(0xF79FU);
    R::DrawLineAA(canvas, x + 257, cy - 5, x + 276, cy + 5, ic, 512);
    R::DrawLineAA(canvas, x + 257, cy + 5, x + 276, cy - 5, ic, 512);
    R::StrokeRoundRect(canvas, x + 289, cy - 5, 19, 10, 2, ic);
    R::FillRect(canvas, x + 305, cy - 7, 4, 4, ic);
    R::FillRect(canvas, x + 287, cy + 3, 4, 4, ic);
}

void DrawNowPlayingDeck(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    DrawAlbumArt(canvas, node.x + 13, node.y + 9);
    R::DrawTextVertCentered(canvas, node.x + 116, node.y + 12, 22, tree.TextOf(node.text0),
                            R::C565(0xFFFFU), F::Row17, node.w - 124);
    R::DrawTextVertCentered(canvas, node.x + 116, node.y + 36, 18, tree.TextOf(node.text1),
                            R::C565(0xFFFFU), F::Title16, node.w - 124);
    const std::string_view meta = tree.TextOf(node.text2);
    const std::size_t sep = meta.find('|');
    const std::string_view album = (sep != std::string_view::npos) ? meta.substr(0U, sep) : meta;
    const std::string_view codec =
        (sep != std::string_view::npos) ? meta.substr(sep + 1U) : "FLAC · 44.1 kHz · Stereo";
    R::DrawTextVertCentered(canvas, node.x + 116, node.y + 56, 18, album, R::C565(0xE71CU),
                            F::Title16, node.w - 124);
    R::DrawTextVertCentered(canvas, node.x + 116, node.y + 79, 16, codec, R::C565(0xE71CU),
                            F::Small13, node.w - 124);
    const auto packed = static_cast<std::uint32_t>(std::max<std::int32_t>(node.i2, 0));
    const std::uint32_t vol = packed & 0x7FU, posSec = (packed >> 7U) & 0x3FFU;
    const std::uint32_t durSec = std::max<std::uint32_t>((packed >> 17U) & 0x3FFU, 1U);
    auto fmtT = [](std::uint32_t s, std::span<char, 8U> o) -> std::string_view
    {
        return foundation::BufferWriter{o}
            .write((s / 60U) < 10U ? "0" : "")
            .write_u64(s / 60U)
            .write((s % 60U) < 10U ? ":0" : ":")
            .write_u64(s % 60U)
            .view();
    };
    std::array<char, 8U> t0{}, t1{};
    const std::int32_t barY = node.y + 114;
    R::DrawTextVertCentered(canvas, node.x + 10, barY - 2, 16, fmtT(posSec, t0), R::C565(0xFFFFU),
                            F::Small13, 42);
    R::DrawTextVertCentered(canvas, node.x + node.w - 10, barY - 2, 16, fmtT(durSec, t1),
                            R::C565(0xFFFFU), F::Small13, 42, A::End);
    DrawBevelBox(canvas, node.x + 53, barY, 214, 13, 6, R::C565(0x2104U), R::C565(0xBDD8U),
                 R::C565(0x18C4U));
    R::FillRoundRect(canvas, node.x + 55, barY + 2, 210, 9, 4, R::C565(0x31A7U));
    const std::int32_t fillW = (208 * std::clamp<std::int32_t>(node.i1, 0, 100)) / 100;
    R::FillRoundGradV(canvas, node.x + 56, barY + 3, std::max<std::int32_t>(fillW, 6), 7, 3,
                      R::C565(0xE7BFU), R::C565(0x3334U));
    const std::int32_t kx = node.x + 56 + fillW;
    DrawBevelBox(canvas, kx - 7, barY - 2, 14, 16, 7, R::C565(0xFFFFU), R::C565(0xB597U),
                 R::C565(0x18C4U));
    R::FillRect(canvas, kx - 2, barY + 2, 1, 8, R::C565(0xFFFFU));
    DrawNowPlayingFooter(canvas, node.x, node.y + 162, vol, (node.flags & kFlagActive) != 0U);
}

void DrawMicGlyph(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y) noexcept
{
    DrawBevelBox(canvas, x + 5, y + 1, 8, 12, 4, R::C565(0xD7FFU), R::C565(0x1B10U),
                 R::C565(0x18C4U));
    R::FillRect(canvas, x + 7, y + 4, 4, 1, R::C565(0x120CU));
    R::FillRect(canvas, x + 7, y + 7, 4, 1, R::C565(0x120CU));
    R::StrokeRoundRect(canvas, x + 3, y + 8, 12, 8, 4, R::C565(0xDEDCU));
    R::FillRect(canvas, x + 8, y + 16, 2, 3, R::C565(0x18C4U));
    R::FillRect(canvas, x + 5, y + 18, 8, 2, R::C565(0x18C4U));
}

void DrawRecordingsPanel(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const ColorRgb565 ink = R::C565(0x18C4U);
    const std::int32_t py = node.y + 103;
    DrawBevelBox(canvas, node.x + 8, py, 304, 82, 5, R::C565(th.paper), R::C565(th.paper),
                 R::C565(th.rim));
    R::FillRoundGradV(canvas, node.x + 10, py + 2, 300, 22, 3, R::C565(0xFFFFU), R::C565(0xDEDCU));
    R::DrawTextVertCentered(canvas, node.x + 16, py + 2, 22, "Recordings", ink, F::Bold14, 140);
    const std::array<std::string_view, 2U> rows{tree.TextOf(node.text1), tree.TextOf(node.text2)};
    for (std::size_t r = 0U; r < 2U; ++r)
    {
        if (rows[r].empty())
        {
            continue;
        }
        const std::int32_t ry = py + 25 + static_cast<std::int32_t>(r) * 26;
        DrawDottedLine(canvas, node.x + 16, node.x + 304, ry, R::C565(0x9493U));
        DrawMicGlyph(canvas, node.x + 16, ry + 3);
        const std::size_t bar = rows[r].find('|');
        const std::string_view name =
            (bar != std::string_view::npos) ? rows[r].substr(0U, bar) : rows[r];
        const std::string_view dur =
            (bar != std::string_view::npos) ? rows[r].substr(bar + 1U) : "";
        R::DrawTextVertCentered(canvas, node.x + 44, ry + 2, 24, name, ink, F::Title16, 194);
        R::DrawTextVertCentered(canvas, node.x + 302, ry + 2, 24, dur, R::C565(0x4A28U), F::Small13,
                                60, A::End);
    }
}

void DrawVoiceRecorderDeck(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const ColorRgb565 ink = R::C565(0x18C4U);
    DrawBevelBox(canvas, node.x + 8, node.y + 6, 303, 89, 5, R::C565(0xFFDFU), R::C565(0xBDD8U),
                 ink);
    const bool rec = (node.flags & kFlagActive) != 0U;
    DrawBevelBox(
        canvas, node.x + 17, node.y + 23, 16, 16, 8, rec ? R::C565(0xFCB1U) : R::C565(0x8C71U),
        rec ? R::C565(0x9801U) : R::C565(0x4208U), rec ? R::C565(0x7842U) : R::C565(0x3186U));
    R::DrawTextVertCentered(canvas, node.x + 37, node.y + 22, 18, "REC", R::C565(0x9863U),
                            F::Bold14, 34);
    R::DrawTextVertCentered(canvas, node.x + 74, node.y + 18, 26, tree.TextOf(node.text0), ink,
                            F::Row17, 82);
    R::DrawTextVertCentered(canvas, node.x + 166, node.y + 13, 12, "-24    -12     -6     0",
                            R::C565(0x4A28U), F::Small13, 138);
    DrawBevelBox(canvas, node.x + 163, node.y + 28, 139, 18, 3, R::C565(0x31A7U), R::C565(0xFFDFU),
                 R::C565(0x8C32U));
    R::FillRect(canvas, node.x + 165, node.y + 30, 135, 14, R::C565(0x2125U));
    const std::int32_t lit = std::clamp<std::int32_t>(node.i1, 0, 22);
    for (std::int32_t s = 0; s < 22; ++s)
    {
        const ColorRgb565 col =
            (s >= lit) ? R::C565(0x4249U)
                       : ((s >= 19) ? R::C565(0xFA05U)
                                    : ((s >= 15) ? R::C565(0xFDE3U) : R::C565(0x8666U)));
        R::FillRect(canvas, node.x + 168 + s * 6, node.y + 32, 4, 11, col);
        if (s < lit)
        {
            R::FillRectAlpha(canvas, node.x + 168 + s * 6, node.y + 32, 4, 3, R::C565(0xFFFFU),
                             120U);
        }
    }
    static constexpr std::array<std::string_view, 3U> kBtns{"Rec", "Stop", "Play"};
    const std::int32_t focusBtn = std::clamp<std::int32_t>(node.i2, 0, 2);
    for (std::int32_t i = 0; i < 3; ++i)
    {
        const std::int32_t bx = node.x + 19 + i * 97, by = node.y + 55;
        DrawBevelBox(canvas, bx, by, 87, 32, 5, R::C565(0x31A7U), R::C565(0xFFDFU),
                     R::C565(0x9CD4U));
        (i == focusBtn) ? DrawSelectionCard(canvas, bx + 2, by + 2, 83, 28, th)
                        : DrawBevelBox(canvas, bx + 2, by + 2, 83, 28, 4, R::C565(0xFFFFU),
                                       R::C565(0xB597U), R::C565(0x528BU));
        if (i == 0)
        {
            DrawBevelBox(canvas, bx + 16, by + 9, 14, 14, 7, R::C565(0xFC0EU), R::C565(0xA001U),
                         R::C565(0x7083U));
        }
        else if (i == 1)
        {
            R::FillRoundRect(canvas, bx + 16, by + 10, 12, 12, 1, ink);
        }
        else
        {
            for (std::int32_t d = 0; d < 12; ++d)
            {
                const std::int32_t hh = ((12 - d) * 7) / 12;
                R::FillRect(canvas, bx + 17 + d, by + 16 - hh, 1, hh * 2 + 1, ink);
            }
        }
        R::DrawTextVertCentered(canvas, bx + 37, by + 2, 28, kBtns[i], ink, F::Title16, 46);
    }
    DrawRecordingsPanel(tree, node, canvas);
}

} // namespace

void PaintE72MusicDeck(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    (node.i0 == 1) ? DrawVoiceRecorderDeck(tree, node, canvas)
                   : DrawNowPlayingDeck(tree, node, canvas);
}

} // namespace gbx::api::user_interface::tree::detail
