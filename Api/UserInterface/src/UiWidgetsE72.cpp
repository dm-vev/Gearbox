/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — World1 Public API | Module: GbxApiUserInterface
 * File:   UiWidgetsE72.cpp — E72 Music deck, Voice recorder, and Equaliser list painters.
 */
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

#include <algorithm>
#include <array>
#include <cstdio>

#include "gbx/Foundation/Format.hpp"

namespace gbx::api::user_interface::tree::detail
{
void DrawVoiceRecorderDeck(const UiTree&, const UiNode&, graphics::Rgb565Canvas&) noexcept;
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

void DrawAlbumArt(Rgb565Canvas& c, std::int32_t x, std::int32_t y) noexcept
{
    DrawBevelBox(c, x - 3, y - 3, 95, 95, 3, R::C565(0xFFDFU), R::C565(0x9CD4U), R::C565(0x18C4U));
    R::FillRect(c, x - 1, y - 1, 90, 90, R::C565(0x18C4U));
    R::FillRoundGradV(c, x, y, 88, 22, 0, R::C565(0x12AFU), R::C565(0x75B7U));
    R::FillRoundGradV(c, x, y + 22, 88, 20, 0, R::C565(0x75B7U), R::C565(0xFE50U));
    R::FillRoundGradV(c, x, y + 42, 88, 15, 0, R::C565(0xFE50U), R::C565(0xFB89U));
    R::FillRoundRect(c, x + 42, y + 18, 28, 28, 14, R::C565(0xFF97U));
    static constexpr std::int16_t kFX[7]{0, 15, 34, 42, 54, 75, 87},
        kFY[7]{37, 27, 44, 39, 46, 30, 39}, kNX[7]{0, 16, 24, 46, 66, 70, 87},
        kNY[7]{25, 38, 36, 51, 43, 44, 28};
    FillMountainRidge(c, x, y, kFX, kFY, 7U, 56, R::C565(0xA2CCU));
    FillMountainRidge(c, x, y, kNX, kNY, 7U, 57, R::C565(0x41ECU));
    R::FillRoundGradV(c, x, y + 55, 88, 17, 0, R::C565(0xFDEEU), R::C565(0xBB90U));
    R::FillRoundGradV(c, x, y + 72, 88, 16, 0, R::C565(0xBB90U), R::C565(0x320CU));
    const ColorRgb565 dark = R::C565(0x1168U), bird = R::C565(0x21A9U);
    for (std::int32_t r = 0; r < 22; ++r)
    {
        if (r < 13)
        {
            const std::int32_t rw = 3 + ((r * 13) % 17);
            R::FillRect(c, x + 55 - (rw >> 1), y + 56 + r * 2, rw, 1, R::C565(0xFF13U));
        }
        if (r < 18)
        {
            R::FillRect(c, x, y + 40 + r, (r * 42) / 18, 1, dark);
            R::FillRect(c, x + 88 - (r * 28) / 18, y + 43 + r, (r * 28) / 18, 1, dark);
        }
        R::FillRect(c, x, y + 71 + (r * 17) / 22, 16 + r * 2, 1, dark);
        R::FillRect(c, x + 88 - (r * 38) / 22, y + 66 + r, (r * 38) / 22, 1, dark);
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
                R::FillRect(c, x + p[0] - hw, ty + dy, hw * 2 + 1, 1, dark);
            }
        }
    }
    static constexpr std::int8_t kBirds[4][4]{
        {18, 15, 23, 18}, {23, 18, 29, 13}, {32, 10, 35, 12}, {35, 12, 39, 9}};
    for (const auto& b : kBirds)
    {
        R::DrawLineAA(c, x + b[0], y + b[1], x + b[2], y + b[3], bird, 256);
    }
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
    if (dir == 0 && playing)
    {
        return R::FillRoundRect(canvas, cx - 8, cy - 9, 6, 18, 1, ink),
               R::FillRoundRect(canvas, cx + 2, cy - 9, 6, 18, 1, ink);
    }
    if (dir == 0)
    {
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
    static constexpr std::int8_t kSpk[4][5]{
        {15, -3, 20, -8, 2}, {15, 3, 20, 8, 2}, {24, -4, 26, 0, 1}, {26, 0, 24, 4, 1}};
    R::FillRect(canvas, x + 10, cy - 3, 6, 7, R::C565(0xFFFFU));
    R::FillRect(canvas, x + 20, cy - 8, 2, 17, R::C565(0xFFFFU));
    for (const auto& l : kSpk)
    {
        R::DrawLineAA(canvas, x + l[0], cy + l[1], x + l[2], cy + l[3], R::C565(0xFFFFU),
                      l[4] * 256);
    }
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
    const auto& palette = PaletteFor(node.theme);
    DrawAlbumArt(canvas, node.x + 13, node.y + 9);
    R::DrawTextVertCentered(canvas, node.x + 116, node.y + 12, 22, tree.TextOf(node.text0),
                            R::C565(palette.ink), F::Row17, node.w - 124);
    R::DrawTextVertCentered(canvas, node.x + 116, node.y + 36, 18, tree.TextOf(node.text1),
                            R::C565(palette.ink), F::Title16, node.w - 124);
    const std::string_view meta = tree.TextOf(node.text2);
    const std::size_t sep = meta.find('|');
    const std::string_view album = (sep != std::string_view::npos) ? meta.substr(0U, sep) : meta;
    const std::string_view codec = (sep != std::string_view::npos) ? meta.substr(sep + 1U) : "";
    R::DrawTextVertCentered(canvas, node.x + 116, node.y + 56, 18, album, R::C565(palette.dots),
                            F::Title16, node.w - 124);
    R::DrawTextVertCentered(canvas, node.x + 116, node.y + 79, 16, codec, R::C565(palette.dots),
                            F::Small13, node.w - 124);
    const auto packed = static_cast<std::uint32_t>(std::max<std::int32_t>(node.i2, 0));
    const auto progress = static_cast<std::uint32_t>(node.i1);
    const auto vol = packed & 127U, posSec = progress >> 7U, durSec = packed >> 7U;
    std::array<char, 12U> t0{}, t1{};
    std::snprintf(t0.data(), t0.size(), "%02u:%02u", static_cast<unsigned>(posSec / 60U),
                  static_cast<unsigned>(posSec % 60U));
    std::snprintf(t1.data(), t1.size(), "%02u:%02u", static_cast<unsigned>(durSec / 60U),
                  static_cast<unsigned>(durSec % 60U));
    const std::int32_t barY = node.y + 114;
    R::DrawTextVertCentered(canvas, node.x + 10, barY - 2, 16,
                            tree.TextOf(node.text1).empty() ? "--:--" : t0.data(),
                            R::C565(palette.ink), F::Small13, 42);
    R::DrawTextVertCentered(canvas, node.x + node.w - 10, barY - 2, 16,
                            tree.TextOf(node.text1).empty() ? "--:--" : t1.data(),
                            R::C565(palette.ink), F::Small13, 42, A::End);
    DrawBevelBox(canvas, node.x + 53, barY, 214, 13, 6, R::C565(0x2104U), R::C565(0xBDD8U),
                 R::C565(0x18C4U));
    R::FillRoundRect(canvas, node.x + 55, barY + 2, 210, 9, 4, R::C565(0x31A7U));
    const std::int32_t fillW = (208 * (node.i1 & 127)) / 100;
    R::FillRoundGradV(canvas, node.x + 56, barY + 3, std::max<std::int32_t>(fillW, 6), 7, 3,
                      R::C565(0xE7BFU), R::C565(0x3334U));
    const std::int32_t kx = node.x + 56 + fillW;
    DrawBevelBox(canvas, kx - 7, barY - 2, 14, 16, 7, R::C565(0xFFFFU), R::C565(0xB597U),
                 R::C565(0x18C4U));
    R::FillRect(canvas, kx - 2, barY + 2, 1, 8, R::C565(0xFFFFU));
    DrawNowPlayingFooter(canvas, node.x, node.y + 162, vol, (node.flags & kFlagActive) != 0U);
}

void DrawEqPresetList(const UiNode& node, Rgb565Canvas& c) noexcept
{
    static constexpr std::array<std::string_view, 6U> kP{
        "Default preset", "Bass booster", "Classical", "Jazz", "Pop", "Rock"};
    const auto& th = PaletteFor(node.theme);
    const std::int32_t cur = std::clamp<std::int32_t>(node.i1, 0, 5), act = node.i2;
    for (std::int32_t i = 0; i < 6; ++i)
    {
        const std::int32_t ry = node.y + 4 + i * 30, cx = node.x + 6, cy = ry + 5;
        i == cur ? DrawSelectionCard(c, node.x + 2, ry, 307, 28, th) : void();
        i == act ? (R::DrawLine(c, cx + 1, cy + 9, cx + 7, cy + 15, R::C565(0x1941U), 5),
                    R::DrawLine(c, cx + 7, cy + 15, cx + 19, cy + 3, R::C565(0x1941U), 5),
                    R::DrawLine(c, cx + 2, cy + 9, cx + 7, cy + 14, R::C565(0x65C2U), 3),
                    R::DrawLine(c, cx + 7, cy + 14, cx + 18, cy + 3, R::C565(0x65C2U), 3))
                 : void();
        R::DrawTextVertCentered(c, node.x + 36, ry, 28, kP[static_cast<std::size_t>(i)],
                                R::C565(i == cur ? 0x0000U : th.ink), F::Row17, 260);
    }
    R::FillRoundRect(c, node.x + 313, node.y + 3, 5, 181, 2, R::C565(0xFFFFU));
}

void DrawE72Converter(const UiTree& tree, const UiNode& node, Rgb565Canvas& c) noexcept
{
    static constexpr std::array<std::string_view, 5U> kL{"Type", "Unit", "Amount:", "Unit",
                                                         "Amount"};
    std::string_view rem = tree.TextOf(node.text0);
    for (std::int32_t i = 0; i < 5; ++i)
    {
        const std::size_t bar = rem.find('|');
        const std::string_view val = (bar != std::string_view::npos) ? rem.substr(0U, bar) : rem;
        rem = (bar != std::string_view::npos) ? rem.substr(bar + 1U) : "";
        const std::int32_t ry = node.y + 3 + i * 31;
        const bool sel = (i == node.i1);
        sel ? (R::FillRect(c, node.x + 1, ry - 1, 309, 31, R::C565(0x9CD3U)),
               R::StrokeRoundRect(c, node.x + 1, ry - 1, 309, 31, 0, R::C565(0xFFFFU)))
            : void();
        R::DrawTextVertCentered(
            c, node.x + 76, ry, 29, (i == 2 && !sel) ? "Amount" : kL[static_cast<std::size_t>(i)],
            R::C565(sel ? 0 : PaletteFor(node.theme).dots), F::Title16, 72, A::End);
        R::DrawTextVertCentered(c, node.x + 86, ry, 29, val,
                                R::C565(sel ? 0 : PaletteFor(node.theme).ink), F::Row17, 218);
    }
    R::FillRoundRect(c, node.x + 313, node.y + 3, 5, 181, 2, R::C565(0xFFFFU));
}
} // namespace
void PaintE72MusicDeck(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    node.i0 == 3   ? DrawE72Converter(tree, node, canvas)
    : node.i0 == 2 ? DrawEqPresetList(node, canvas)
    : node.i0 == 1 ? DrawVoiceRecorderDeck(tree, node, canvas)
                   : DrawNowPlayingDeck(tree, node, canvas);
}
} // namespace gbx::api::user_interface::tree::detail
