/* Gearbox6 OS — UiWidgetsVoice.cpp */
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

#include <algorithm>
#include <array>
#include <cstdio>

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
        if (!rows[r].empty())
        {
            const std::int32_t ry = py + 25 + static_cast<std::int32_t>(r) * 26;
            DrawDottedLine(canvas, node.x + 16, node.x + 304, ry, R::C565(0x9493U));
            DrawBevelBox(canvas, node.x + 21, ry + 4, 8, 12, 4, R::C565(0xD7FFU), R::C565(0x1B10U),
                         ink);
            R::StrokeRoundRect(canvas, node.x + 19, ry + 11, 12, 8, 4, R::C565(0xDEDCU));
            R::FillRect(canvas, node.x + 21, ry + 21, 8, 2, ink);
            const std::size_t bar = rows[r].find('|');
            const std::string_view nm =
                bar != std::string_view::npos ? rows[r].substr(0U, bar) : rows[r];
            const std::string_view dr =
                bar != std::string_view::npos ? rows[r].substr(bar + 1U) : "";
            R::DrawTextVertCentered(canvas, node.x + 44, ry + 2, 24, nm, ink, F::Title16, 194);
            R::DrawTextVertCentered(canvas, node.x + 302, ry + 2, 24, dr, R::C565(0x4A28U),
                                    F::Small13, 60, A::End);
        }
    }
}

} // namespace

void DrawVoiceRecorderDeck(const UiTree& tree, const UiNode& node, Rgb565Canvas& c) noexcept
{
    const auto& th = PaletteFor(node.theme);
    const ColorRgb565 ink = R::C565(0x18C4U);
    DrawBevelBox(c, node.x + 8, node.y + 6, 303, 89, 5, R::C565(0xFFDFU), R::C565(0xBDD8U), ink);
    const bool rec = (node.flags & kFlagActive) != 0U;
    DrawBevelBox(c, node.x + 17, node.y + 23, 16, 16, 8, rec ? R::C565(0xFCB1U) : R::C565(0x8C71U),
                 rec ? R::C565(0x9801U) : R::C565(0x4208U),
                 rec ? R::C565(0x7842U) : R::C565(0x3186U));
    R::DrawTextVertCentered(c, node.x + 37, node.y + 22, 18, "REC", R::C565(0x9863U), F::Bold14,
                            34);
    R::DrawTextVertCentered(c, node.x + 74, node.y + 18, 26, tree.TextOf(node.text0), ink, F::Row17,
                            82);
    R::DrawTextVertCentered(c, node.x + 166, node.y + 13, 12, "-24    -12     -6     0",
                            R::C565(0x4A28U), F::Small13, 138);
    DrawBevelBox(c, node.x + 163, node.y + 28, 139, 18, 3, R::C565(0x31A7U), R::C565(0xFFDFU),
                 R::C565(0x8C32U));
    R::FillRect(c, node.x + 165, node.y + 30, 135, 14, R::C565(0x2125U));
    const std::int32_t lit = std::clamp<std::int32_t>(node.i1, 0, 22);
    for (std::int32_t s = 0; s < 22; ++s)
    {
        const ColorRgb565 col =
            (s >= lit)
                ? R::C565(0x4249U)
                : (s >= 19 ? R::C565(0xFA05U) : (s >= 15 ? R::C565(0xFDE3U) : R::C565(0x8666U)));
        R::FillRect(c, node.x + 168 + s * 6, node.y + 32, 4, 11, col);
        s < lit
            ? R::FillRectAlpha(c, node.x + 168 + s * 6, node.y + 32, 4, 3, R::C565(0xFFFFU), 120U)
            : void();
    }
    static constexpr std::array<std::string_view, 4U> kBtns{"Rec", "Stop", "Play", "Delete"};
    const std::int32_t focusBtn = node.i2 & 3;
    const bool live = (node.i2 & 4) != 0;
    const auto width = live ? 70 : 87;
    for (std::int32_t i = 0; i < (live ? 4 : 3); ++i)
    {
        const std::int32_t bx = node.x + (live ? 10 : 19) + i * (live ? 76 : 97), by = node.y + 55;
        DrawBevelBox(c, bx, by, width, 32, 5, R::C565(0x31A7U), R::C565(0xFFDFU), R::C565(0x9CD4U));
        (i == focusBtn) ? DrawSelectionCard(c, bx + 2, by + 2, width - 4, 28, th)
                        : DrawBevelBox(c, bx + 2, by + 2, width - 4, 28, 4, R::C565(0xFFFFU),
                                       R::C565(0xB597U), R::C565(0x528BU));
        if (live)
        {
            const auto title = i == 2 && (node.i2 & 8) ? "Playing" : kBtns[i];
            R::DrawTextVertCentered(c, bx + width / 2, by + 2, 28, title, ink, F::Title16,
                                    width - 4, A::Center);
            continue;
        }
        if (i < 2)
        {
            i == 0 ? DrawBevelBox(c, bx + 16, by + 9, 14, 14, 7, R::C565(0xFC0EU), R::C565(0xA001U),
                                  R::C565(0x7083U))
                   : R::FillRoundRect(c, bx + 16, by + 10, 12, 12, 1, ink);
        }
        else
        {
            for (std::int32_t d = 0; d < 12; ++d)
            {
                const std::int32_t hh = ((12 - d) * 7) / 12;
                R::FillRect(c, bx + 17 + d, by + 16 - hh, 1, hh * 2 + 1, ink);
            }
        }
        R::DrawTextVertCentered(c, bx + 37, by + 2, 28, kBtns[i], ink, F::Title16, 46);
    }
    DrawRecordingsPanel(tree, node, c);
}

} // namespace gbx::api::user_interface::tree::detail
