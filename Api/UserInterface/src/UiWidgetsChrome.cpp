/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiUserInterface
 * File:   UiWidgetsChrome.cpp
 * Status header, softkey bar, analog clock, bevel box, and scrollbar painters.
 */
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

#include <algorithm>
#include <array>

#include "gbx/Api/UserInterface/UiFastRender.hpp"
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
using graphics::e72::E72ThemePalette;

constexpr std::array<std::int8_t, 16U> kSinQ7{0,  13,  27,  40,  52,  64,  75,  86,
                                              95, 104, 111, 117, 122, 125, 127, 127};

[[nodiscard]] std::int32_t Sin60Q7(std::uint32_t step60) noexcept
{
    const std::uint32_t s = step60 % 60U;
    return (s <= 15U) ? kSinQ7[s]
                      : ((s <= 30U) ? kSinQ7[30U - s]
                                    : ((s <= 45U) ? -kSinQ7[s - 30U] : -kSinQ7[60U - s]));
}

void DrawWifiArcs(Rgb565Canvas& canvas, std::int32_t cx, std::int32_t cy, ColorRgb565 col) noexcept
{
    // Exact 3-arc Wi-Fi indicator at x=276..288 aligned with 4-seg battery.
    static constexpr std::int8_t kArcs[9][4]{{-3, -6, 7, 1}, {-5, -5, 2, 1}, {4, -5, 2, 1},
                                             {-6, -4, 1, 1}, {6, -4, 1, 1},  {-2, -3, 5, 1},
                                             {-3, -2, 1, 1}, {3, -2, 1, 1},  {-1, 0, 3, 2}};
    for (const auto& r : kArcs)
    {
        R::FillRect(canvas, cx + r[0], cy + r[1], r[2], r[3], col);
    }
}

void DrawBatteryWidget(Rgb565Canvas& canvas, std::int32_t percent, ColorRgb565 border,
                       bool isLight) noexcept
{
    // Exact Astra horizontal 4-segment green Nokia battery icon (x=293..315).
    R::FillRoundRect(canvas, 293, 6, 20, 10, 1, isLight ? R::C565(0xEF7DU) : R::C565(0x18E3U));
    R::StrokeRoundRect(canvas, 293, 6, 20, 10, 1, border);
    R::FillRect(canvas, 313, 8, 2, 6, border);
    const std::int32_t segs = std::clamp<std::int32_t>((percent * 4 + 50) / 100, 1, 4);
    const ColorRgb565 fillCol =
        (percent <= 15) ? R::C565(0xE228U)
                        : ((percent <= 30) ? R::C565(0xF5C6U)
                                           : (isLight ? R::C565(0x2D48U) : R::C565(0x6E45U)));
    for (std::int32_t i = 0; i < 4; ++i)
    {
        R::FillRect(canvas, 295 + i * 4, 8, 3, 6, (i < segs) ? fillCol : R::C565(0x31A7U));
    }
}

void PaintStatusHeader(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const ColorRgb565 ink = R::C565(th.ink);
    // Exact Astra dark metallic bevel (#3A3A3C -> #1C1C1E) with crisp 1px specular sheen.
    R::FillRoundGradV(canvas, node.x, node.y, node.w, node.h - 1, 0,
                      th.isLight ? R::C565(0xEF7EU) : R::C565(0x39C7U),
                      th.isLight ? R::C565(0xCE59U) : R::C565(0x18E3U), th.isLight ? 240U : 232U);
    R::FillRectAlpha(canvas, node.x, node.y, node.w, 1, R::C565(0xFFFFU), th.isLight ? 160U : 56U);
    R::FillRectAlpha(canvas, node.x, node.y + node.h - 1, node.w, 1,
                     th.isLight ? R::C565(0x8410U) : R::C565(0xFFFFU), th.isLight ? 180U : 48U);
    const bool offline = (node.flags & kFlagOffline) != 0U;
    std::int32_t titleX = 24;
    if (offline)
    {
        R::DrawLine(canvas, 7, 7, 15, 15, ink, 2);
        R::DrawLine(canvas, 15, 7, 7, 15, ink, 2);
        titleX = 26;
    }
    else
    {
        const std::int32_t bars = std::clamp<std::int32_t>(node.i0, 0, 5);
        for (std::int32_t i = 0; i < 5; ++i)
        {
            const std::int32_t bh = 3 + i * 2;
            R::FillRectAlpha(canvas, 5 + i * 3, 17 - bh, 2, bh, ink, (i < bars) ? 255U : 78U);
        }
        const std::string_view radio = tree.TextOf(node.text2);
        if (!radio.empty())
        {
            R::DrawTextVertCentered(canvas, 23, node.y, node.h, radio,
                                    th.isLight ? ink : R::C565(0xDEDCU), F::Small13, 34);
            titleX = 56;
        }
    }
    const std::string_view rightDate = tree.TextOf(node.text1);
    const std::int32_t maxW = rightDate.empty() ? (272 - titleX) : (175 - titleX);
    R::DrawTextVertCentered(canvas, titleX, node.y, node.h, tree.TextOf(node.text0), ink,
                            F::Title16, maxW);
    if (!rightDate.empty())
    {
        R::DrawTextVertCentered(canvas, 286, node.y, node.h, rightDate, ink, F::Title16, 114,
                                A::End);
    }
    else if (!offline)
    {
        DrawWifiArcs(canvas, 282, 14, th.isLight ? ink : R::C565(0xE71CU));
    }
    const auto extras = static_cast<std::uint32_t>(node.i2);
    if ((extras & 0x400U) != 0U)
    {
        R::StrokeRoundRect(canvas, 260, 6, 6, 5, 2, ink);
        R::FillRect(canvas, 259, 10, 8, 7, ink);
    }
    else if ((extras & 0xFFU) > 0U && rightDate.empty())
    {
        std::array<char, 8U> ubuf{};
        foundation::BufferWriter uw{ubuf};
        const std::uint32_t u = extras & 0xFFU;
        (u > 99U) ? (void)uw.write("99+") : (void)uw.write_u64(u);
        DrawBevelBox(canvas, 254, 5, 18, 13, 6, R::C565(0xF9A6U), R::C565(0xB882U),
                     R::C565(0x6041U));
        R::DrawTextVertCentered(canvas, 263, 5, 13, uw.view(), R::C565(0xFFFFU), F::Small13, 16,
                                A::Center);
    }
    DrawBatteryWidget(canvas, node.i1, th.isLight ? ink : R::C565(0xE73DU), th.isLight);
    if ((extras & 0x200U) != 0U)
    {
        R::DrawLine(canvas, 304, 7, 300, 11, R::C565(0xFFE0U), 1);
        R::DrawLine(canvas, 300, 11, 305, 11, R::C565(0xFFE0U), 1);
        R::DrawLine(canvas, 305, 11, 301, 15, R::C565(0xFFE0U), 1);
    }
}

void PaintSoftKeyBar(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const bool darkBar = (node.flags & kFlagDarkBg) != 0U;
    const ColorRgb565 ink = darkBar ? R::C565(0xFFFFU) : R::C565(th.ink);
    R::FillRectAlpha(canvas, node.x, node.y, node.w, node.h,
                     darkBar ? R::C565(0x18E3U) : R::C565(0x0000U),
                     darkBar ? 255U : (th.isLight ? 24U : 84U));
    R::FillRectAlpha(canvas, node.x, node.y, node.w, 1,
                     th.isLight && !darkBar ? R::C565(0x8410U) : R::C565(0x0000U), 120U);
    R::DrawTextVertCentered(canvas, node.x + 6, node.y, node.h, tree.TextOf(node.text0), ink,
                            F::Soft16, 108);
    const std::string_view mid = tree.TextOf(node.text1);
    if (!mid.empty())
    {
        const std::int32_t cx = (node.i0 != 0) ? (node.x + 206) : (node.x + node.w / 2);
        R::DrawTextVertCentered(canvas, cx, node.y, node.h, mid, ink, F::Time14, 106, A::Center);
    }
    R::DrawTextVertCentered(canvas, node.x + node.w - 6, node.y, node.h, tree.TextOf(node.text2),
                            ink, F::Soft16, 108, A::End);
}

void PaintAnalogClock(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const std::int32_t w = (node.w >= 80) ? node.w : 58;
    const std::int32_t h = (node.h >= 80) ? node.h : 57;
    // Brushed-silver rounded bevel frame with crisp 12-hour ticks (Astra 12_clock spec).
    R::FillRoundRect(canvas, node.x, node.y + 2, w, h, 6, R::C565(0x1082U), 136U);
    DrawBevelBox(canvas, node.x, node.y, w, h, 6, R::C565(0xFFFFU), R::C565(0xAD56U),
                 R::C565(0x2945U));
    R::FillRoundGradV(canvas, node.x + 2, node.y + 2, w - 4, h - 4, 4, R::C565(0x4208U),
                      R::C565(0xAD55U));
    const std::int32_t midH = (h - 6) / 2;
    R::FillRoundGradV(canvas, node.x + 3, node.y + 3, w - 6, midH, 3, R::C565(0x8410U),
                      R::C565(0x528AU));
    R::FillRoundGradV(canvas, node.x + 3, node.y + 3 + midH, w - 6, (h - 6) - midH, 3,
                      R::C565(0x39C7U), R::C565(0x528AU));
    R::FillRoundRect(canvas, node.x + 4, node.y + 4, w - 8, midH - 2, 2, R::C565(0xFFFFU), 32U);
    const std::int32_t cx = node.x + w / 2, cy = node.y + h / 2, halfSpan = (w - 14) / 2;
    for (std::uint32_t i = 0U; i < 12U; ++i)
    {
        const std::int32_t sx = Sin60Q7(i * 5U), cyv = -Sin60Q7(i * 5U + 15U);
        const std::int32_t maxC = std::max(std::abs(sx), std::abs(cyv));
        const std::int32_t tx = (sx * halfSpan) / maxC, ty = (cyv * halfSpan) / maxC;
        const std::int32_t sz = ((i % 3U) == 0U) ? ((w >= 80) ? 5 : 4) : ((w >= 80) ? 3 : 2);
        R::FillRectAlpha(canvas, cx + tx - sz / 2, cy + ty - sz / 2 + 1, sz, sz, R::C565(0x18E3U),
                         140U);
        R::FillRect(canvas, cx + tx - sz / 2, cy + ty - sz / 2, sz, sz, R::C565(0xFFFFU));
    }
    const auto mStep = static_cast<std::uint32_t>(std::max<std::int32_t>(node.i1, 0)) % 60U;
    const auto hStep =
        ((static_cast<std::uint32_t>(std::max<std::int32_t>(node.i0, 0)) % 12U) * 5U +
         mStep / 12U) %
        60U;
    const std::int32_t hLen = (halfSpan * 56) / 100, mLen = (halfSpan * 84) / 100;
    const std::int32_t hx = cx + (Sin60Q7(hStep) * hLen) / 127;
    const std::int32_t hy = cy - (Sin60Q7(hStep + 15U) * hLen) / 127;
    const std::int32_t mx = cx + (Sin60Q7(mStep) * mLen) / 127;
    const std::int32_t my = cy - (Sin60Q7(mStep + 15U) * mLen) / 127;
    R::DrawLine(canvas, cx, cy + 1, hx, hy + 1, R::C565(0x2104U), 4);
    R::DrawLine(canvas, cx, cy, hx, hy, R::C565(0xFFFFU), 3);
    R::DrawLine(canvas, cx, cy + 1, mx, my + 1, R::C565(0x2104U), 3);
    R::DrawLine(canvas, cx, cy, mx, my, R::C565(0xFFFFU), 2);
    R::FillRoundRect(canvas, cx - 3, cy - 3, 6, 6, 3, R::C565(0xFFFFU));
    R::FillRect(canvas, cx - 1, cy - 1, 2, 2, R::C565(0x4A49U));
}

} // namespace

void DrawPaperclipGlyph(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y) noexcept
{
    static constexpr std::int8_t kSeg[6][4]{{2, 8, 9, 1},   {9, 1, 12, 4}, {12, 4, 5, 11},
                                            {5, 11, 1, 11}, {1, 11, 1, 8}, {4, 9, 9, 4}};
    for (const auto& s : kSeg)
    {
        R::DrawLine(canvas, x + s[0], y + s[1], x + s[2], y + s[3], R::C565(0x4B0FU), 1);
    }
}

void DrawRssBadgeGlyph(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                       std::uint16_t idx) noexcept
{
    static constexpr std::uint16_t kTop[5]{0xFDA6U, 0xA6A8U, 0xB47CU, 0x5E3FU, 0xFC0EU};
    static constexpr std::uint16_t kBot[5]{0xAB20U, 0x3301U, 0x490EU, 0x122FU, 0x88C3U};
    const auto i = static_cast<std::size_t>((idx - 1U) % 5U);
    DrawBevelBox(canvas, x, y, 24, 24, 5, R::C565(kTop[i]), R::C565(kBot[i]), R::C565(kBot[i]));
    R::FillRoundRect(canvas, x + 2, y + 2, 20, 9, 3, R::C565(0xFFFFU), 72U);
    R::FillRoundRect(canvas, x + 5, y + 16, 4, 4, 2, R::C565(0xFFFFU));
    R::DrawLine(canvas, x + 5, y + 11, x + 12, y + 18, R::C565(0xFFFFU), 2);
    R::DrawLine(canvas, x + 5, y + 6, x + 17, y + 18, R::C565(0xFFFFU), 2);
}

void DrawBevelBox(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                  std::int32_t h, std::int32_t radius, ColorRgb565 top, ColorRgb565 bottom,
                  ColorRgb565 border) noexcept
{
    R::FillRoundRect(canvas, x, y, w, h, radius, border);
    R::FillRoundGradV(canvas, x + 1, y + 1, w - 2, h - 2, std::max<std::int32_t>(radius - 1, 0),
                      top, bottom);
}

const E72ThemePalette& PaletteFor(E72ThemeId id) noexcept
{
    const auto idx =
        std::min<std::size_t>(static_cast<std::size_t>(id), graphics::e72::kE72Themes.size() - 1U);
    return graphics::e72::kE72Themes[idx];
}

void DrawWallpaper(Rgb565Canvas& canvas, E72ThemeId themeId) noexcept
{
    WallpaperCache::Instance().Blit(canvas, themeId, canvas.ClipRect());
}

void DrawSelectionCard(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                       std::int32_t h, const E72ThemePalette& theme, std::uint8_t alpha) noexcept
{
    if (w < 6 || h < 6 || alpha == 0U)
    {
        return;
    }
    // Glossy white-to-lavender rounded Symbian selection card with dark rim.
    R::FillRoundRect(canvas, x, y, w, h, 4, R::C565(theme.rim), alpha);
    R::FillRoundRect(canvas, x + 1, y + 1, w - 2, h - 2, 3, R::C565(0xFFFFU), alpha);
    const std::int32_t mid = (h - 4) / 2;
    R::FillRoundGradV(canvas, x + 2, y + 2, w - 4, mid, 2, R::C565(0xFFFFU), R::C565(0xF7BEU),
                      alpha);
    R::FillRoundGradV(canvas, x + 2, y + 2 + mid, w - 4, (h - 4) - mid, 2, R::C565(0xEF5DU),
                      R::C565(0xDF1CU), alpha);
    R::FillRectAlpha(canvas, x + 3, y + 2, w - 6, 1, R::C565(0xFFFFU), alpha);
}

void DrawDottedLine(Rgb565Canvas& canvas, std::int32_t x0, std::int32_t x1, std::int32_t y,
                    ColorRgb565 color) noexcept
{
    if (y < 0 || y >= canvas.Height())
    {
        return;
    }
    auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(y));
    const std::int32_t ex = std::min<std::int32_t>(x1, canvas.Width());
    for (std::int32_t x = std::max<std::int32_t>(x0, 0); x < ex; x += 2)
    {
        row[static_cast<std::size_t>(x)] = color.raw();
    }
}

void DrawScrollbar(Rgb565Canvas& canvas, const E72ThemePalette& theme, std::int32_t x,
                   std::int32_t y, std::int32_t h, std::size_t visible, std::size_t total,
                   std::size_t first) noexcept
{
    if (total == 0U || h < 8)
    {
        return;
    }
    R::FillRoundRect(canvas, x, y, 6, h, 3, R::C565(0x8C51U), 200U);
    R::StrokeRoundRect(canvas, x, y, 6, h, 3, R::C565(0x3186U), 140U);
    const std::size_t vis = std::min(visible, total);
    const std::int32_t th = std::max<std::int32_t>(
        16, static_cast<std::int32_t>((static_cast<std::size_t>(h - 2) * vis) / total));
    const std::size_t maxF = (total > vis) ? (total - vis) : 1U;
    const std::int32_t ty =
        y + 1 +
        static_cast<std::int32_t>((static_cast<std::size_t>(std::max<std::int32_t>(h - 2 - th, 0)) *
                                   std::min(first, maxF)) /
                                  maxF);
    DrawBevelBox(canvas, x, ty, 6, th, 3, theme.isLight ? R::C565(0x6B6DU) : R::C565(0xFFFFU),
                 theme.isLight ? R::C565(0x4208U) : R::C565(0xCE59U), R::C565(0x2104U));
}

void PaintChromeNode(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    switch (node.kind)
    {
    case UiNodeKind::StatusHeader:
        return PaintStatusHeader(tree, node, canvas);
    case UiNodeKind::SoftKeyBar:
        return PaintSoftKeyBar(tree, node, canvas);
    case UiNodeKind::Scrollbar:
        return DrawScrollbar(canvas, th, node.x, node.y, node.h, static_cast<std::size_t>(node.i0),
                             static_cast<std::size_t>(node.i1), static_cast<std::size_t>(node.i2));
    case UiNodeKind::DottedDivider:
        return DrawDottedLine(canvas, node.x, node.x + node.w, node.y, R::C565(th.dots));
    case UiNodeKind::SelectionCard:
        return DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th, node.alpha);
    case UiNodeKind::AnalogClock:
        return PaintAnalogClock(node, canvas);
    default:
        return PaintMenuNode(tree, node, canvas);
    }
}

} // namespace gbx::api::user_interface::tree::detail
