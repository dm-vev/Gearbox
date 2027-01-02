/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiUserInterface
 * File:   UiWidgetsChrome.cpp
 * Status header, softkey bar, analog clock, bevel box, and scrollbar painters.
 */
#include "gbx/Api/Graphics/GlyphAtlas.hpp"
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
using graphics::e72::E72IconId;
using graphics::e72::E72IconSize;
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

void DrawBatteryWidget(Rgb565Canvas& canvas, int percent, ColorRgb565 ink) noexcept
{
    R::StrokeRoundRect(canvas, 301, 9, 5, 7, 0, ink);
    R::FillRect(canvas, 302, 8, 3, 1, ink);
    const int ticks = (std::clamp(percent, 0, 100) * 7 + 99) / 100;
    for (int i = 0; i < ticks; ++i)
        R::FillRect(canvas, 313, 19 - 3 * i, 5, 2, ink);
}

void PaintStatusHeader(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto ink = R::C565(PaletteFor(node.theme).ink);
    R::FillRectAlpha(canvas, node.x, node.y, node.w, 21, R::C565(0xFFFFU), 8);
    const bool expanded = (node.i2 & kStatusSevenBars) != 0;
    if ((node.flags & kFlagOffline) != 0)
    {
        R::DrawText(canvas, 1, 19, "×", ink, F::Title16, 14);
    }
    else
    {
        const auto radio = tree.TextOf(node.text2);
        graphics::GlyphAtlas::DrawText(canvas, 8, 10, radio == "Wi-Fi" ? "WiFi" : radio, ink);
        const int ticks = expanded ? std::clamp<int>(node.i0, 0, 7)
                                   : (std::clamp<int>(node.i0, 0, 4) * 7 + 2) / 4;
        for (int i = 0; i < 7; ++i)
        {
            R::FillRectAlpha(canvas, 2, 19 - i * 3, 5, 2, ink, i < ticks ? 255 : 56);
        }
    }
    const auto rightDate = tree.TextOf(node.text1);
    const bool hasBadge = (node.i2 & 0x4FF) != 0;
    const bool withIcon = (node.flags & kFlagAccent) != 0;
    const int titleX = withIcon ? 52 : 32;
    if (withIcon)
        R::DrawIcon(canvas, node.icon, E72IconSize::S16, 32, 2);
    const int end = rightDate.empty() ? (hasBadge ? 242 : 292) : (expanded && hasBadge ? 122 : 162);
    R::DrawText(canvas, titleX, 17, tree.TextOf(node.text0), ink, F::Title16, end - titleX);
    R::DrawTextRight(canvas, expanded && hasBadge ? 244 : 272, 17, rightDate, ink, F::Date16Light,
                     expanded && hasBadge ? 119 : 139);
    const auto extras = static_cast<std::uint32_t>(node.i2);
    if ((extras & 0x400U) != 0U)
    {
        R::StrokeRoundRect(canvas, 260, 6, 6, 5, 2, ink);
        R::FillRect(canvas, 259, 10, 8, 7, ink);
    }
    else if ((extras & 0xFFU) > 0U && (expanded || rightDate.empty()))
    {
        std::array<char, 8U> ubuf{};
        foundation::BufferWriter uw{ubuf};
        const std::uint32_t u = extras & 0xFFU;
        (u > 99U) ? (void)uw.write("99+") : (void)uw.write_u64(u);
        DrawBevelBox(canvas, 247, 5, 28, 14, 6, R::C565(0xF9A6U), R::C565(0xB882U),
                     R::C565(0x6041U));
        R::DrawTextVertCentered(canvas, 261, 5, 14, uw.view(), R::C565(0xFFFFU), F::Small13, 26,
                                A::Center);
    }
    if ((node.i2 & kStatusBatteryUnknown) != 0)
        R::DrawText(canvas, 304, 17, "?", ink, F::Title16, 13);
    else
        DrawBatteryWidget(canvas, node.i1, (node.i2 & kStatusBatteryLow) ? R::C565(0xF800U) : ink);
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
    if (darkBar)
    {
        R::FillRect(canvas, node.x, 219, node.w, 21, R::C565(th.isLight ? 0x18E3U : th.base));
    }
    R::DrawText(canvas, 2, 236, tree.TextOf(node.text0), ink, F::Soft16, 121);
    R::DrawTextCentered(canvas, node.i0 ? 214 : 209, 236, tree.TextOf(node.text1), ink, F::Time14,
                        68);
    R::DrawTextRight(canvas, 318, 236, tree.TextOf(node.text2), ink, F::Soft16, 70);
}

void PaintAnalogClock(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const std::int32_t w = (node.w >= 80) ? node.w : 58;
    const std::int32_t h = (node.h >= 80) ? node.h : 57;
    // Sample the upper reflection and lower slate separately from the dark inner rim.
    constexpr R::Stops slate{0xABA6AA, 0x938E93, 0x706B71, 0x514D51, 0x494749};
    R::FillRoundRect(canvas, node.x, node.y, w, h, 4, R::C565(0xFFFFU));
    R::FillSheen(canvas, node.x + 1, node.y + 1, w - 2, h - 2, 3, slate);
    R::StrokeRoundRect(canvas, node.x + 1, node.y + 1, w - 2, h - 2, 3,
                       ColorRgb565::from_hex(0x252328), 178);
    const int cx = node.x + w / 2, cy = node.y + h / 2, halfSpan = w / 2 - 5;
    for (std::uint32_t i = 0U; i < 12U; ++i)
    {
        const std::int32_t sx = Sin60Q7(i * 5U), cyv = -Sin60Q7(i * 5U + 15U);
        const std::int32_t maxC = std::max(std::abs(sx), std::abs(cyv));
        const auto tick = [=](int v) { return (v * halfSpan + (v < 0 ? -maxC : maxC) / 2) / maxC; };
        const int tx = tick(sx), ty = tick(cyv);
        const std::int32_t sz = ((i % 3U) == 0U) ? ((w >= 80) ? 5 : 4) : ((w >= 80) ? 3 : 2);
        R::FillRect(canvas, cx + tx - sz / 2, cy + ty - sz / 2, sz, sz, R::C565(0xFFFFU));
    }
    const auto mStep = static_cast<std::uint32_t>(std::max<std::int32_t>(node.i1, 0)) % 60U;
    const auto hStep =
        ((static_cast<std::uint32_t>(std::max<std::int32_t>(node.i0, 0)) % 12U) * 5U +
         mStep / 12U) %
        60U;
    const auto offset = [](unsigned step, int length)
    {
        const int v = Sin60Q7(step) * length;
        return (v + (v < 0 ? -63 : 63)) / 127;
    };
    const int x = cx - 1;
    const auto white = R::C565(0xFFFFU);
    R::DrawLineAA(canvas, x, cy, x + offset(mStep, halfSpan + 1),
                  cy - offset(mStep + 15, halfSpan + 1), white, 358);
    R::DrawLineAA(canvas, x - offset(hStep, 4), cy + offset(hStep + 15, 4),
                  x + offset(hStep, halfSpan / 2), cy - offset(hStep + 15, halfSpan / 2), white,
                  717);
    R::FillRoundRect(canvas, x - 1, cy - 1, 3, 3, 1, white);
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
    constexpr R::Stops pearl{0xFFFFFF, 0xF9F6FC, 0xFFFCFF, 0xF2EEF5, 0xECE8EE};
    // Back opaque AA corners with the layer beneath. Do not stack alpha during zoom.
    const auto border = alpha == 255 ? R::FillRoundRect : R::StrokeRoundRect;
    border(canvas, x, y, w, h, 4, R::C565(theme.rim), alpha);
    border(canvas, x + 1, y + 1, w - 2, h - 2, 3, R::C565(theme.inner), alpha);
    R::FillSheen(canvas, x + 2, y + 2, w - 4, h - 4, 2, pearl, alpha);
}

void DrawDottedLine(Rgb565Canvas& canvas, std::int32_t x0, std::int32_t x1, std::int32_t y,
                    ColorRgb565 color) noexcept
{
    const auto clip = canvas.ClipRect();
    if (y < clip.y || y >= clip.y + clip.height)
    {
        return;
    }
    auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(y));
    const std::int32_t ex = std::min<std::int32_t>(x1, clip.x + clip.width);
    for (std::int32_t x = x0 + 2 * ((std::max<int>(0, clip.x - x0) + 1) / 2); x < ex; x += 2)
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
    R::FillRoundRect(canvas, x, y, 6, h, 3, ColorRgb565::from_hex(0xAAA5AB), 153);
    const auto vis = std::min(visible, total);
    const auto travel = total - vis;
    const auto thumb = std::clamp<std::size_t>((h * vis + total / 2) / total, 1, h);
    const auto dy = travel ? ((h - thumb) * std::min(first, travel) + travel / 2) / travel : 0;
    R::FillRoundRect(canvas, x, y + static_cast<int>(dy), 6, static_cast<int>(thumb), 3,
                     ColorRgb565::from_hex(theme.isLight ? 0x65616B : 0xFFFFFF));
}

void PaintShortcut(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    if (node.icon != E72IconId::Profiles)
    {
        R::DrawIconScaled(canvas, node.icon, E72IconSize::S32, node.x + node.w / 2,
                          node.y + node.h / 2, static_cast<std::uint16_t>(node.w * 8));
        return;
    }
    const int x = node.x + 4, y = node.y + 4;
    DrawBevelBox(canvas, x, y, 21, 21, 2, R::C565(0xD75D), R::C565(0x4BD5), R::C565(0));
    R::FillRect(canvas, x + 2, y + 2, 17, 17, R::C565(0));
    for (int i = 0; i < 6; ++i)
    {
        R::FillRect(canvas, x + 3 + i, y + 10 - i, 1, 2 * i + 1, R::C565(0xFFFF));
        R::FillRect(canvas, x + 17 - i, y + 10 - i, 1, 2 * i + 1, R::C565(0xFFFF));
    }
}

void PaintSetting(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const bool sel = (node.flags & kFlagSelected) != 0;
    if (sel)
    {
        DrawSelectionCard(canvas, node.x, node.y, node.w, node.h, th);
    }
    const bool compact = node.h < 54;
    R::DrawText(canvas, node.x + 16, node.y + (compact ? 18 : 25), tree.TextOf(node.text0),
                R::C565(sel ? th.selected : th.ink), compact ? F::Title16 : F::Row17, 280);
    R::FillRoundRect(canvas, node.x + 128, node.y + node.h - 26, 175, 21, 2,
                     sel ? ColorRgb565::from_hex(0x716970) : R::C565(th.value));
    R::DrawTextCentered(canvas, node.x + 215, node.y + node.h - 9, tree.TextOf(node.text1),
                        R::C565(sel ? 0xFFFF : th.ink), F::Title16, 165);
}

void PaintStandbyIcon(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const int x = node.x + 2, y = node.y + 1;
    const auto white = R::C565(0xFFFF);
    if (node.icon == E72IconId::Email)
    {
        R::FillRoundRect(canvas, x + 1, y + 2, 20, 16, 8, ColorRgb565::from_hex(0x0B2180));
        R::StrokeRoundRect(canvas, x + 1, y + 2, 20, 16, 8, white);
        R::DrawTextCentered(canvas, x + 11, y + 15, "@", white, F::Row17, 18);
    }
    else if (node.icon == E72IconId::Messaging)
    {
        const auto red = ColorRgb565::from_hex(0xDF3018);
        R::FillRoundRect(canvas, x + 1, y + 3, 18, 14, 1, white);
        R::StrokeRoundRect(canvas, x + 1, y + 3, 18, 14, 1, red);
        R::DrawLineAA(canvas, x + 3, y + 5, x + 3, y + 16, red, 512);
        R::DrawLineAA(canvas, x + 17, y + 5, x + 17, y + 16, red, 512);
        R::DrawLineAA(canvas, x + 3, y + 5, x + 10, y + 12, red, 512);
        R::DrawLineAA(canvas, x + 10, y + 12, x + 17, y + 5, red, 512);
    }
    else
    {
        R::DrawIconScaled(canvas, node.icon, E72IconSize::S24, x + 10, y + 10, 213);
    }
}

void PaintChromeNode(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    switch (node.kind)
    {
    case UiNodeKind::Icon:
        return PaintShortcut(node, canvas);
    case UiNodeKind::SettingRow:
        return PaintSetting(tree, node, canvas);
    case UiNodeKind::StandbyRow:
        PaintStandbyIcon(node, canvas);
        R::DrawText(canvas, node.x + 26, node.y + 18, tree.TextOf(node.text0),
                    R::C565((node.flags & kFlagSelected) ? th.selected : th.ink), node.font, 226);
        return;
    case UiNodeKind::StandbyShortcut:
        return R::FillRoundRect(canvas, node.x + 1, node.y + 1, 37, 33, 2, R::C565(th.slot));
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
