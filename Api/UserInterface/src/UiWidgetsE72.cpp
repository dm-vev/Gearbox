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
using graphics::e72::E72FontFace;
using graphics::e72::E72Renderer;
using graphics::e72::E72TextAlign;

constexpr std::uint8_t kSegMask[10]{0x3FU, 0x06U, 0x5BU, 0x4FU, 0x66U,
                                    0x6DU, 0x7DU, 0x07U, 0x7FU, 0x6FU};

void DrawSevenSegDigit(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, char ch,
                       ColorRgb565 col) noexcept
{
    if (ch == '.')
    {
        E72Renderer::FillRect(canvas, x, y + 23, 3, 3, col);
        return;
    }
    if (ch < '0' || ch > '9')
    {
        return;
    }
    const std::uint8_t m = kSegMask[static_cast<std::size_t>(ch - '0')];
    if ((m & 0x01U) != 0U)
    {
        E72Renderer::FillRect(canvas, x + 2, y, 12, 3, col);
    }
    if ((m & 0x02U) != 0U)
    {
        E72Renderer::FillRect(canvas, x + 13, y + 2, 3, 10, col);
    }
    if ((m & 0x04U) != 0U)
    {
        E72Renderer::FillRect(canvas, x + 13, y + 14, 3, 10, col);
    }
    if ((m & 0x08U) != 0U)
    {
        E72Renderer::FillRect(canvas, x + 2, y + 23, 12, 3, col);
    }
    if ((m & 0x10U) != 0U)
    {
        E72Renderer::FillRect(canvas, x, y + 14, 3, 10, col);
    }
    if ((m & 0x20U) != 0U)
    {
        E72Renderer::FillRect(canvas, x, y + 2, 3, 10, col);
    }
    if ((m & 0x40U) != 0U)
    {
        E72Renderer::FillRect(canvas, x + 2, y + 11, 12, 3, col);
    }
}

void DrawCalcKey(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                 std::int32_t h, std::string_view label, bool darkOp, bool focused,
                 const graphics::e72::E72ThemePalette& th) noexcept
{
    if (focused)
    {
        DrawSelectionCard(canvas, x, y, w, h, th);
    }
    else if (darkOp)
    {
        DrawBevelBox(canvas, x, y, w, h, 3, E72Renderer::C565(0x7BCEU), E72Renderer::C565(0x4A49U),
                     E72Renderer::C565(0x2945U));
    }
    else
    {
        DrawBevelBox(canvas, x, y, w, h, 3, E72Renderer::C565(0xFFFFU), E72Renderer::C565(0xD6BAU),
                     E72Renderer::C565(0x738EU));
    }
    const ColorRgb565 fg = focused
                               ? E72Renderer::C565(0x0000U)
                               : (darkOp ? E72Renderer::C565(0xFFFFU) : E72Renderer::C565(0x18E3U));
    E72Renderer::DrawTextVertCentered(canvas, x + w / 2, y, h, label, fg, E72FontFace::Bold14,
                                      w - 4, E72TextAlign::Center);
}

void DrawAlbumArt(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t sz) noexcept
{
    E72Renderer::FillRoundRect(canvas, x - 2, y - 2, sz + 4, sz + 4, 3, E72Renderer::C565(0xFFFFU));
    E72Renderer::StrokeRoundRect(canvas, x - 2, y - 2, sz + 4, sz + 4, 3,
                                 E72Renderer::C565(0x2945U));
    const std::int32_t horizon = (sz * 62) / 100;
    E72Renderer::FillRoundGradV(canvas, x, y, sz, horizon, 0, E72Renderer::C565(0x322BU),
                                E72Renderer::C565(0xFD52U));
    E72Renderer::FillRoundGradV(canvas, x, y + horizon, sz, sz - horizon, 0,
                                E72Renderer::C565(0xFCAEU), E72Renderer::C565(0x2189U));
    E72Renderer::FillRoundRect(canvas, x + sz / 2 - 14, y + horizon - 20, 28, 28, 14,
                               E72Renderer::C565(0xFF96U));
    for (std::int32_t k = 0; k < 5; ++k)
    {
        const std::int32_t rw = 26 - k * 4;
        E72Renderer::FillRect(canvas, x + (sz - rw) / 2, y + horizon + 4 + k * 5, rw, 2,
                              E72Renderer::C565(0xFDEEU));
    }
    E72Renderer::DrawLine(canvas, x, y + horizon + 2, x + sz / 3, y + horizon - 14,
                          E72Renderer::C565(0x4148U), 6);
    E72Renderer::DrawLine(canvas, x + sz, y + horizon + 4, x + (sz * 2) / 3, y + horizon - 10,
                          E72Renderer::C565(0x2945U), 6);
}

void DrawNowPlayingDeck(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    DrawAlbumArt(canvas, node.x + 12, node.y + 10, 84);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 108, node.y + 12, 22,
                                      tree.TextOf(node.text0), E72Renderer::C565(0xFFFFU),
                                      E72FontFace::Row17, node.w - 118);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 108, node.y + 34, 18,
                                      tree.TextOf(node.text1), E72Renderer::C565(0xDEDBU),
                                      E72FontFace::Title16, node.w - 118);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 108, node.y + 52, 16,
                                      tree.TextOf(node.text2), E72Renderer::C565(0xBDBAU),
                                      E72FontFace::Small13, node.w - 118);
    const std::int32_t barY = node.y + 108;
    const std::int32_t pos = std::clamp<std::int32_t>(node.i1, 0, 100);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 12, barY - 6, 16, "01:42",
                                      E72Renderer::C565(0xDEDBU), E72FontFace::Small13, 44);
    E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 12, barY - 6, 16, "04:18",
                                      E72Renderer::C565(0xDEDBU), E72FontFace::Small13, 44,
                                      E72TextAlign::End);
    DrawBevelBox(canvas, node.x + 56, barY, node.w - 112, 8, 4, E72Renderer::C565(0x2104U),
                 E72Renderer::C565(0x4A49U), E72Renderer::C565(0x1082U));
    const std::int32_t fillW = ((node.w - 114) * pos) / 100;
    E72Renderer::FillRoundGradV(canvas, node.x + 57, barY + 1, std::max<std::int32_t>(fillW, 6), 6,
                                3, E72Renderer::C565(0x8DDFU), E72Renderer::C565(th.accent));
    const std::int32_t thumbX = node.x + 57 + fillW - 5;
    DrawBevelBox(canvas, thumbX, barY - 3, 10, 14, 5, E72Renderer::C565(0xFFFFU),
                 E72Renderer::C565(0xBDBAU), E72Renderer::C565(0x2945U));
    // Metallic circular transport buttons: Prev / Pause / Next.
    const std::int32_t cy = node.y + 150;
    for (std::int32_t i = 0; i < 3; ++i)
    {
        const std::int32_t rad = (i == 1) ? 20 : 16;
        const std::int32_t bx = node.x + 114 + i * 46;
        DrawBevelBox(canvas, bx - rad, cy - rad, rad * 2, rad * 2, rad, E72Renderer::C565(0xFFFFU),
                     E72Renderer::C565(0xCE59U), E72Renderer::C565(0x2945U));
        const char* glyph = (i == 0) ? "<<" : ((i == 1) ? "||" : ">>");
        E72Renderer::DrawTextVertCentered(canvas, bx, cy - 10, 20, glyph,
                                          E72Renderer::C565(0x1082U), E72FontFace::Bold14, 28,
                                          E72TextAlign::Center);
    }
    for (std::int32_t i = 0; i < 6; ++i)
    {
        const std::int32_t bh = 3 + i * 2;
        E72Renderer::FillRect(canvas, node.x + 18 + i * 5, cy + 8 - bh, 3, bh,
                              (i < 5) ? E72Renderer::C565(0xFFFFU) : E72Renderer::C565(0x630CU));
    }
}

void DrawVoiceRecorderDeck(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    const auto& th = PaletteFor(node.theme);
    DrawBevelBox(canvas, node.x + 8, node.y + 8, node.w - 16, 102, 5, E72Renderer::C565(0xEF5DU),
                 E72Renderer::C565(0xC618U), E72Renderer::C565(0x2945U));
    const bool recording = (node.flags & kFlagActive) != 0U;
    E72Renderer::FillRoundRect(canvas, node.x + 18, node.y + 22, 16, 16, 8,
                               recording ? E72Renderer::C565(0xD924U) : E72Renderer::C565(0x630CU));
    E72Renderer::DrawTextVertCentered(canvas, node.x + 38, node.y + 20, 20,
                                      recording ? "REC" : "RDY", E72Renderer::C565(0xA882U),
                                      E72FontFace::Bold14, 34);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 76, node.y + 16, 28, tree.TextOf(node.text0),
                                      E72Renderer::C565(0x1082U), E72FontFace::Row17, 74);
    // Segmented metallic VU meter (-24 .. -6 .. 0 dB).
    const std::int32_t vx = node.x + 166;
    const std::int32_t vy = node.y + 24;
    E72Renderer::DrawTextVertCentered(canvas, vx, vy - 12, 12, "-24    -12     -6      0",
                                      E72Renderer::C565(0x3186U), E72FontFace::Small13, 134);
    DrawBevelBox(canvas, vx, vy, 134, 15, 2, E72Renderer::C565(0x2104U), E72Renderer::C565(0x4208U),
                 E72Renderer::C565(0x1082U));
    const std::int32_t lit = std::clamp<std::int32_t>(node.i1, 0, 20);
    for (std::int32_t s = 0; s < 20; ++s)
    {
        const ColorRgb565 col = (s >= lit) ? E72Renderer::C565(0x3186U)
                                           : ((s >= 16) ? E72Renderer::C565(0xE228U)
                                                        : ((s >= 12) ? E72Renderer::C565(0xFD60U)
                                                                     : E72Renderer::C565(0x6645U)));
        E72Renderer::FillRect(canvas, vx + 3 + s * 6, vy + 3, 4, 9, col);
    }
    const std::array<std::string_view, 3U> labels{"Rec", "Stop", "Play"};
    const std::int32_t focusBtn = std::clamp<std::int32_t>(node.i2, 0, 2);
    for (std::int32_t i = 0; i < 3; ++i)
    {
        const std::int32_t bx = node.x + 20 + i * 96;
        const std::int32_t by = node.y + 62;
        if (i == focusBtn)
        {
            DrawSelectionCard(canvas, bx, by, 88, 32, th);
        }
        else
        {
            DrawBevelBox(canvas, bx, by, 88, 32, 3, E72Renderer::C565(0xFFFFU),
                         E72Renderer::C565(0xD6BAU), E72Renderer::C565(0x630CU));
        }
        E72Renderer::DrawTextVertCentered(canvas, bx + 44, by, 32, labels[i],
                                          E72Renderer::C565(0x1082U), E72FontFace::Bold14, 78,
                                          E72TextAlign::Center);
    }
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
    DrawSelectionCard(canvas, node.x + 4, node.y + 4, node.w - 8, 30, th);
    E72Renderer::DrawLine(canvas, node.x + 12, node.y + 20, node.x + 16, node.y + 24,
                          E72Renderer::C565(0x4C64U), 2);
    E72Renderer::DrawLine(canvas, node.x + 16, node.y + 24, node.x + 24, node.y + 14,
                          E72Renderer::C565(0x4C64U), 2);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 30, node.y + 4, 30, data->preset,
                                      E72Renderer::C565(0x1082U), E72FontFace::Row17, node.w - 58);
    E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 14, node.y + 4, 30, "▾",
                                      E72Renderer::C565(0x1082U), E72FontFace::Small13, 18,
                                      E72TextAlign::End);
    const std::int32_t topY = node.y + 56;
    const std::int32_t botY = node.y + 140;
    const std::int32_t midY = (topY + botY) / 2;
    E72Renderer::DrawTextVertCentered(canvas, node.x + 10, node.y + 40, 14, "dB",
                                      E72Renderer::C565(0xDEDBU), E72FontFace::Small13, 24);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 6, topY - 7, 14, "+12",
                                      E72Renderer::C565(0xDEDBU), E72FontFace::Small13, 30);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 14, midY - 7, 14, "0",
                                      E72Renderer::C565(0xDEDBU), E72FontFace::Small13, 20);
    E72Renderer::DrawTextVertCentered(canvas, node.x + 8, botY - 7, 14, "-12",
                                      E72Renderer::C565(0xDEDBU), E72FontFace::Small13, 28);
    E72Renderer::FillRectAlpha(canvas, node.x + 36, midY, node.w - 46, 1,
                               E72Renderer::C565(0xFFFFU), 80U);
    const std::int32_t step = (node.w - 46) / 5;
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        const std::int32_t cx = node.x + 36 + static_cast<std::int32_t>(i) * step + step / 2;
        const std::int32_t db = std::clamp<std::int32_t>(data->dbValues[i], -12, 12);
        std::array<char, 8U> dbBuf{};
        foundation::BufferWriter dw{dbBuf};
        if (db > 0)
        {
            dw.write("+");
        }
        else if (db < 0)
        {
            dw.write("-");
        }
        dw.write_u64(static_cast<std::uint64_t>((db < 0) ? -db : db));
        E72Renderer::DrawTextVertCentered(canvas, cx, node.y + 40, 16, dw.view(),
                                          E72Renderer::C565(0xFFFFU), E72FontFace::Grid14, step,
                                          E72TextAlign::Center);
        DrawBevelBox(canvas, cx - 3, topY, 6, botY - topY, 3, E72Renderer::C565(0x18E3U),
                     E72Renderer::C565(0x4A49U), E72Renderer::C565(0x7BCEU));
        const std::int32_t ty = midY - (db * (botY - topY - 12)) / 24 - 6;
        DrawBevelBox(canvas, cx - 12, ty, 24, 12, 3,
                     (i == data->focusBand) ? E72Renderer::C565(0xFFFFU)
                                            : E72Renderer::C565(0xEF7DU),
                     E72Renderer::C565(0xBDBAU), E72Renderer::C565(0x18E3U));
        E72Renderer::DrawTextVertCentered(canvas, cx, botY + 8, 16, data->labels[i],
                                          E72Renderer::C565(0xEF7DU), E72FontFace::Small13,
                                          step + 4, E72TextAlign::Center);
    }
}

void PaintE72MusicDeck(const UiTree& tree, const UiNode& node, Rgb565Canvas& canvas) noexcept
{
    if (node.i0 == 1)
    {
        DrawVoiceRecorderDeck(tree, node, canvas);
        return;
    }
    DrawNowPlayingDeck(tree, node, canvas);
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
        DrawBevelBox(canvas, node.x + 7, node.y + 4, node.w - 14, 52, 5, E72Renderer::C565(0x630CU),
                     E72Renderer::C565(0x2945U), E72Renderer::C565(0xFFFFU));
        E72Renderer::DrawTextVertCentered(canvas, node.x + node.w / 2, node.y + 8, 44, data->result,
                                          E72Renderer::C565(0xFFFFU), E72FontFace::Row17,
                                          node.w - 30, E72TextAlign::Center);
        const std::array<std::string_view, 3U> btns{"Start", "Lap", "Reset"};
        for (std::int32_t i = 0; i < 3; ++i)
        {
            DrawCalcKey(canvas, node.x + 7 + i * 104, node.y + 62, 98, 26, btns[i], i != 0,
                        i == static_cast<std::int32_t>(data->focus), th);
        }
        return;
    }
    DrawBevelBox(canvas, node.x + 4, node.y + 4, node.w - 8, 66, 3, E72Renderer::C565(0xFFFFU),
                 E72Renderer::C565(0xEF7DU), E72Renderer::C565(0x52AAU));
    if (data->memoryActive)
    {
        DrawBevelBox(canvas, node.x + 10, node.y + 10, 18, 16, 2, E72Renderer::C565(0xEF7DU),
                     E72Renderer::C565(0xCE59U), E72Renderer::C565(0x630CU));
        E72Renderer::DrawTextVertCentered(canvas, node.x + 19, node.y + 10, 16, "M",
                                          E72Renderer::C565(0x2945U), E72FontFace::Small13, 14,
                                          E72TextAlign::Center);
    }
    E72Renderer::DrawTextVertCentered(canvas, node.x + node.w - 14, node.y + 9, 18, data->expr,
                                      E72Renderer::C565(0x18E3U), E72FontFace::Title16, 220,
                                      E72TextAlign::End);
    E72Renderer::FillRect(canvas, node.x + 10, node.y + 30, node.w - 20, 1,
                          E72Renderer::C565(0xB8C7U));
    E72Renderer::DrawTextVertCentered(canvas, node.x + 12, node.y + 36, 26, "=",
                                      E72Renderer::C565(0x18E3U), E72FontFace::Bold14, 16);
    std::int32_t dx = node.x + node.w - 14;
    for (std::size_t i = data->result.size(); i > 0U; --i)
    {
        const char ch = data->result[i - 1U];
        dx -= (ch == '.') ? 6 : 20;
        DrawSevenSegDigit(canvas, dx, node.y + 36, ch, E72Renderer::C565(0x1082U));
    }
    static constexpr std::array<std::string_view, 16U> kRows{
        "7", "8", "9", "/", "4", "5", "6", "*", "1", "2", "3", "-", "0", ".", "+/-", "+"};
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        const std::int32_t col = static_cast<std::int32_t>(i % 4U);
        const std::int32_t row = static_cast<std::int32_t>(i / 4U);
        const std::string_view lbl =
            (i < data->keyCount && !data->keys[i].empty()) ? data->keys[i] : kRows[i];
        DrawCalcKey(canvas, node.x + 4 + col * 63, node.y + 74 + row * 29, 59, 25, lbl, col == 3,
                    i == data->focus, th);
    }
    DrawCalcKey(canvas, node.x + 256, node.y + 74, 59, 54, "C", true, data->focus == 16U, th);
    DrawCalcKey(canvas, node.x + 256, node.y + 132, 59, 54, "=", false, data->focus == 17U, th);
}

} // namespace gbx::api::user_interface::tree::detail
