/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiUserInterface
 * File:   UiWidgetsExtra.cpp
 * TabStrip, ActionStrip, InfoRow, EQ meter, Calculator and Stopwatch LCD painters.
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

constexpr std::uint8_t kSegMask[10]{0x3FU, 0x06U, 0x5BU, 0x4FU, 0x66U,
                                    0x6DU, 0x7DU, 0x07U, 0x7FU, 0x6FU};
constexpr std::int8_t kSegRect[7][4]{{2, 0, 12, 3},  {13, 2, 3, 10}, {13, 14, 3, 10},
                                     {2, 23, 12, 3}, {0, 14, 3, 10}, {0, 2, 3, 10},
                                     {2, 11, 12, 3}};

void DrawSevenSegDigit(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, char ch,
                       ColorRgb565 col) noexcept
{
    if (ch == '.')
    {
        R::FillRect(canvas, x, y + 23, 3, 3, col);
        return;
    }
    if (ch < '0' || ch > '9')
    {
        return;
    }
    const std::uint8_t m = kSegMask[static_cast<std::size_t>(ch - '0')];
    for (std::size_t s = 0U; s < 7U; ++s)
    {
        if ((m & (1U << s)) != 0U)
        {
            R::FillRect(canvas, x + kSegRect[s][0], y + kSegRect[s][1], kSegRect[s][2],
                        kSegRect[s][3], col);
        }
    }
}

void DrawCalcKey(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                 std::int32_t h, std::string_view label, bool darkOp, bool focused,
                 const graphics::e72::E72ThemePalette& th) noexcept
{
    focused ? DrawSelectionCard(canvas, x, y, w, h, th)
            : DrawBevelBox(canvas, x, y, w, h, 3, darkOp ? R::C565(0x7BCEU) : R::C565(0xFFFFU),
                           darkOp ? R::C565(0x4A49U) : R::C565(0xD6BAU),
                           darkOp ? R::C565(0x2945U) : R::C565(0x738EU));
    const ColorRgb565 fg =
        focused ? R::C565(0x0000U) : (darkOp ? R::C565(0xFFFFU) : R::C565(0x18E3U));
    R::DrawTextVertCentered(canvas, x + w / 2, y, h, label, fg, F::Bold14, w - 4, A::Center);
}

void PaintTabStrip(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const auto* data = static_cast<const TabStripData*>(node.userData);
    R::FillRoundGradV(canvas, node.x, node.y, node.w, node.h, 0,
                      th.isLight ? R::C565(0xE71CU) : R::C565(0x2966U),
                      th.isLight ? R::C565(0xCE59U) : R::C565(0x39E7U));
    R::FillRect(canvas, node.x, node.y + node.h - 1, node.w, 1,
                th.isLight ? R::C565(0x8410U) : R::C565(0x2104U));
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
            R::FillRoundGradV(canvas, tx + 1, node.y + 1, tw - 2, node.h - 1, 2, R::C565(0xFFFFU),
                              R::C565(0xEF3DU));
        }
        else if (i > 0U && i != data->active + 1U)
        {
            R::FillRect(canvas, tx, node.y + 5, 1, node.h - 10, R::C565(0x6B6DU));
        }
        R::DrawTextVertCentered(canvas, tx + tw / 2, node.y, node.h, data->labels[i],
                                active ? R::C565(0x1082U)
                                       : (th.isLight ? R::C565(0x2125U) : R::C565(0xE71CU)),
                                active ? F::Bold14 : F::Small13, tw - 6, A::Center);
    }
}

void PaintActionStrip(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const auto* data = static_cast<const ActionStripData*>(node.userData);
    R::FillRect(canvas, node.x, node.y, node.w, node.h,
                th.isLight ? R::C565(0xE71CU) : R::C565(0x18E3U));
    R::FillRect(canvas, node.x, node.y, node.w, 1, R::C565(0x4208U));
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
        sel ? DrawSelectionCard(canvas, cx + 1, node.y + 2, chipW - 2, node.h - 4, th)
            : R::FillRoundRect(canvas, cx + 1, node.y + 2, chipW - 2, node.h - 4, 2,
                               th.isLight ? R::C565(0xCE79U) : R::C565(0x3186U));
        const ColorRgb565 fg = sel || th.isLight ? R::C565(0x0000U) : R::C565(0xFFFFU);
        R::DrawTextVertCentered(canvas, cx + chipW / 2, node.y + 1, node.h - 2, data->chips[i], fg,
                                F::Small13, chipW - 6, A::Center);
    }
}

void PaintInfoRow(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const bool sel = (node.flags & kFlagSelected) != 0U;
    const bool darkText = sel || (node.flags & kFlagDarkBg) != 0U;
    if ((node.flags & kFlagExpanded) != 0U)
    {
        const std::int32_t lw = (node.i0 > 0) ? node.i0 : 58;
        R::FillRect(canvas, node.x, node.y, node.w, node.h,
                    R::C565(darkText ? th.paper : th.metal));
        R::DrawTextVertCentered(canvas, node.x + 8, node.y, node.h, tree.TextOf(node.text0),
                                darkText ? R::C565(0x52AAU) : R::C565(th.dots), F::Small13, lw + 4);
        const std::int32_t fx = node.x + lw + 4, fw = node.w - lw - 12;
        R::FillRoundRect(canvas, fx, node.y + 3, fw, node.h - 6, 3, R::C565(0xFFFFU));
        R::StrokeRoundRect(canvas, fx, node.y + 3, fw, node.h - 6, 3,
                           sel ? R::C565(th.accent) : R::C565(0x8C51U));
        const std::string_view val = tree.TextOf(node.text1), hint = tree.TextOf(node.text2);
        const bool showHint = val.empty() && !hint.empty();
        R::DrawTextVertCentered(canvas, fx + 6, node.y + 3, node.h - 6, showHint ? hint : val,
                                showHint ? R::C565(0x8C71U)
                                         : ((darkText || sel) ? R::C565(0x1082U) : R::C565(th.ink)),
                                F::Title16, fw - 12);
        R::FillRect(canvas, node.x + 8, node.y + node.h - 1, node.w - 16, 1, R::C565(0xC618U));
        return;
    }
    sel ? DrawSelectionCard(canvas, node.x + 1, node.y, node.w - 2, node.h, th)
        : DrawDottedLine(canvas, node.x + 6, node.x + node.w - 6, node.y + node.h - 1,
                         R::C565(th.dots));
    const ColorRgb565 keyCol = darkText ? R::C565(0x4208U) : R::C565(th.dots);
    const ColorRgb565 valCol = (node.customColor != 0U)
                                   ? R::C565(node.customColor)
                                   : (darkText ? R::C565(0x0000U) : R::C565(th.ink));
    const std::string_view key = tree.TextOf(node.text0);
    const std::int32_t maxKeyW = node.w / 2 - 8;
    const std::int32_t keyW = std::min<std::int32_t>(R::MeasureText(key, F::Grid14) + 12, maxKeyW);
    R::DrawTextVertCentered(canvas, node.x + 10, node.y, node.h, key, keyCol, F::Grid14, maxKeyW);
    R::DrawTextVertCentered(canvas, node.x + node.w - 10, node.y, node.h, tree.TextOf(node.text1),
                            valCol, F::Bold14, node.w - keyW - 22, A::End);
}

} // namespace

void PaintE72EqMeter(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const auto* data = static_cast<const EqMeterData*>(node.userData);
    if (data == nullptr)
    {
        return;
    }
    DrawSelectionCard(canvas, node.x + 3, node.y + 3, node.w - 6, 30, th);
    R::DrawLine(canvas, node.x + 10, node.y + 18, node.x + 15, node.y + 23, R::C565(0x5483U), 2);
    R::DrawLine(canvas, node.x + 15, node.y + 23, node.x + 25, node.y + 12, R::C565(0x5483U), 2);
    R::DrawTextVertCentered(canvas, node.x + 34, node.y + 3, 30, data->preset, R::C565(0x18C4U),
                            F::Row17, node.w - 62);
    R::DrawTextVertCentered(canvas, node.x + node.w - 14, node.y + 3, 30, "v", R::C565(0x18C4U),
                            F::Small13, 18, A::End);
    const std::int32_t topY = node.y + 60, botY = node.y + 156, midY = (topY + botY) / 2;
    R::DrawTextVertCentered(canvas, node.x + 32, node.y + 42, 14, "dB", R::C565(th.dots),
                            F::Small13, 30, A::End);
    R::DrawTextVertCentered(canvas, node.x + 32, topY - 7, 14, "+12", R::C565(th.ink), F::Small13,
                            30, A::End);
    R::DrawTextVertCentered(canvas, node.x + 32, midY - 7, 14, "0", R::C565(th.ink), F::Small13, 30,
                            A::End);
    R::DrawTextVertCentered(canvas, node.x + 32, botY - 7, 14, "-12", R::C565(th.ink), F::Small13,
                            30, A::End);
    R::FillRectAlpha(canvas, node.x + 40, topY, node.w - 50, 1, R::C565(0xFFFFU), 76U);
    R::FillRectAlpha(canvas, node.x + 40, midY, node.w - 50, 1, R::C565(0xFFFFU), 140U);
    R::FillRectAlpha(canvas, node.x + 40, botY, node.w - 50, 1, R::C565(0xFFFFU), 76U);
    DrawDottedLine(canvas, node.x + 40, node.x + node.w - 10, (topY + midY) / 2, R::C565(0x8C71U));
    DrawDottedLine(canvas, node.x + 40, node.x + node.w - 10, (midY + botY) / 2, R::C565(0x8C71U));
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        const std::int32_t cx = node.x + 62 + static_cast<std::int32_t>(i) * 55;
        const std::int32_t db = std::clamp<std::int32_t>(data->dbValues[i], -12, 12);
        std::array<char, 8U> dbBuf{};
        foundation::BufferWriter dw{dbBuf};
        dw.write(db > 0 ? "+" : (db < 0 ? "-" : ""))
            .write_u64(static_cast<std::uint64_t>(std::abs(db)));
        R::DrawTextVertCentered(canvas, cx, node.y + 42, 16, dw.view(), R::C565(th.ink), F::Title16,
                                46, A::Center);
        DrawBevelBox(canvas, cx - 5, topY - 2, 11, botY - topY + 4, 5, R::C565(0x73AFU),
                     R::C565(0xDEDBU), R::C565(th.rim));
        R::FillRoundRect(canvas, cx - 4, topY, 8, botY - topY, 4, R::C565(0x2104U));
        const std::int32_t ty = midY - (db * (botY - topY)) / 24 - 7;
        R::FillRoundRect(canvas, cx - 14, ty + 2, 28, 15, 4, R::C565(0x0000U), 96U);
        DrawBevelBox(canvas, cx - 13, ty, 27, 15, 3,
                     (i == data->focusBand) ? R::C565(0xFFFFU) : R::C565(0xEF7DU), R::C565(0xB597U),
                     R::C565(0x18C4U));
        R::FillRect(canvas, cx - 10, ty + 7, 20, 1, R::C565(0x630DU));
        R::FillRect(canvas, cx - 10, ty + 8, 20, 1, R::C565(0xFFFFU));
        R::DrawTextVertCentered(canvas, cx, botY + 11, 16, data->labels[i], R::C565(th.ink),
                                F::Small13, 52, A::Center);
    }
}

void PaintStopwatchReadout(const UiNode& node, const KeypadData* data, Rgb565Canvas& canvas,
                           const graphics::e72::E72ThemePalette& th) noexcept
{
    DrawBevelBox(canvas, node.x + 7, node.y + 4, node.w - 14, 52, 5, R::C565(0x630CU),
                 R::C565(0x2945U), R::C565(0xFFFFU));
    R::FillRoundGradV(canvas, node.x + 10, node.y + 7, node.w - 20, 46, 3, R::C565(0x4208U),
                      R::C565(0x2104U));
    const std::string_view ts = data->result;
    std::int32_t totalW = 0;
    for (const char ch : ts)
    {
        totalW += (ch == '.' || ch == ':') ? 8 : 20;
    }
    std::int32_t cx = node.x + (node.w - totalW) / 2;
    for (const char ch : ts)
    {
        if (ch == ':')
        {
            R::FillRect(canvas, cx + 2, node.y + 22, 3, 4, R::C565(0xFFFFU));
            R::FillRect(canvas, cx + 2, node.y + 34, 3, 4, R::C565(0xFFFFU));
        }
        else
        {
            DrawSevenSegDigit(canvas, (ch == '.') ? (cx + 2) : cx, node.y + 17, ch,
                              R::C565(0xFFFFU));
        }
        cx += (ch == '.' || ch == ':') ? 8 : 20;
    }
    static constexpr std::array<std::string_view, 3U> kBtns{"Start", "Lap", "Reset"};
    for (std::int32_t i = 0; i < 3; ++i)
    {
        DrawCalcKey(canvas, node.x + 7 + i * 104, node.y + 62, 98, 26, kBtns[i], i != 0,
                    i == static_cast<std::int32_t>(data->focus), th);
    }
}

void PaintE72Keypad(const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const auto* data = static_cast<const KeypadData*>(node.userData);
    if (data == nullptr)
    {
        return;
    }
    if (data->mode == 1U)
    {
        return PaintStopwatchReadout(node, data, canvas, th);
    }
    DrawBevelBox(canvas, node.x + 4, node.y + 4, node.w - 8, 66, 3, R::C565(0xFFFFU),
                 R::C565(0xEF7DU), R::C565(0x52AAU));
    if (data->memoryActive)
    {
        DrawBevelBox(canvas, node.x + 10, node.y + 10, 18, 16, 2, R::C565(0xEF7DU),
                     R::C565(0xCE59U), R::C565(0x630CU));
        R::DrawTextVertCentered(canvas, node.x + 19, node.y + 10, 16, "M", R::C565(0x2945U),
                                F::Small13, 14, A::Center);
    }
    R::DrawTextVertCentered(canvas, node.x + node.w - 14, node.y + 9, 18, data->expr,
                            R::C565(0x18E3U), F::Title16, 220, A::End);
    R::FillRect(canvas, node.x + 10, node.y + 30, node.w - 20, 1, R::C565(0xB8C7U));
    R::DrawTextVertCentered(canvas, node.x + 12, node.y + 36, 26, "=", R::C565(0x18E3U), F::Bold14,
                            16);
    std::int32_t dx = node.x + node.w - 14;
    for (std::size_t i = data->result.size(); i > 0U; --i)
    {
        const char ch = data->result[i - 1U];
        dx -= (ch == '.') ? 6 : 20;
        DrawSevenSegDigit(canvas, dx, node.y + 36, ch, R::C565(0x1082U));
    }
    static constexpr std::array<std::string_view, 16U> kRows{
        "7", "8", "9", "/", "4", "5", "6", "*", "1", "2", "3", "-", "0", ".", "+/-", "+"};
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        const std::int32_t col = static_cast<std::int32_t>(i % 4U),
                           row = static_cast<std::int32_t>(i / 4U);
        const std::string_view lbl =
            (i < data->keyCount && !data->keys[i].empty()) ? data->keys[i] : kRows[i];
        DrawCalcKey(canvas, node.x + 4 + col * 63, node.y + 74 + row * 29, 59, 25, lbl, col == 3,
                    i == data->focus, th);
    }
    DrawCalcKey(canvas, node.x + 256, node.y + 74, 59, 54, "C", true, data->focus == 16U, th);
    DrawCalcKey(canvas, node.x + 256, node.y + 132, 59, 54, "=", false, data->focus == 17U, th);
}

void PaintExtraNode(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    switch (node.kind)
    {
    case UiNodeKind::TabStrip:
        return PaintTabStrip(node, canvas);
    case UiNodeKind::ActionStrip:
        return PaintActionStrip(node, canvas);
    case UiNodeKind::InfoRow:
        return PaintInfoRow(tree, node, canvas);
    case UiNodeKind::EqMeter:
        return PaintE72EqMeter(node, canvas);
    case UiNodeKind::KeypadGrid:
        return PaintE72Keypad(node, canvas);
    default:
        return;
    }
}

} // namespace gbx::api::user_interface::tree::detail
