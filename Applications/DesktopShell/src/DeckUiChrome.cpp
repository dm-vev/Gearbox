#include "gbx/Applications/DesktopShell/DeckUiArt.hpp"

#include <algorithm>
#include <array>

#include "gbx/Api/Graphics/DeckUiFont.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::art
{
namespace
{

using api::graphics::DeckFontFace;
using api::graphics::DeckUiFont;
using api::user_interface::ThemePalette;

constexpr ColorRgb565 kSilverColor = Hex(0xB9C9E5U);
constexpr ColorRgb565 kGreenLight = Hex(0x90FFA5U);
constexpr ColorRgb565 kWhite = Hex(0xFFFFFFU);
constexpr ColorRgb565 kBlack = Hex(0x090B18U);

} // namespace

void DrawBevelBox(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                  std::int32_t h, ColorRgb565 color) noexcept
{
    FillRect(canvas, x + 1, y, w - 2, h, color);
    FillRect(canvas, x, y + 1, w, h - 2, color);
}

void DrawBevelBoxAlpha(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                       std::int32_t h, ColorRgb565 color, std::uint8_t alpha) noexcept
{
    FillRectAlpha(canvas, x + 1, y, w - 2, 1, color, alpha);
    FillRectAlpha(canvas, x, y + 1, w, h - 2, color, alpha);
    FillRectAlpha(canvas, x + 1, y + h - 1, w - 2, 1, color, alpha);
}

void DrawFocusBevel(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                    std::int32_t h, bool night) noexcept
{
    DrawBevelBox(canvas, x, y, w, h, Hex(0x092966U));
    FillGradV(canvas, x + 1, y + 1, w - 2, h - 2, night ? Hex(0x3876CCU) : Hex(0x2163B5U),
              Hex(0x103786U));
    FillRect(canvas, x + 2, y + 1, w - 4, 1, Hex(0x82CFFFU));
    FillRect(canvas, x + 2, y + h - 2, w - 4, 1, Hex(0x3683DEU));
    FillRectAlpha(canvas, x + 1, y + h / 2, w - 2, std::max<std::int32_t>(0, h / 2 - 2),
                  Hex(0x102688U), 51U);
}

void DrawDeckStatusBar(Rgb565Canvas& canvas, const api::user_interface::StatusBarState& state,
                       bool onHome, bool isRuLayout, std::string_view profileLabel,
                       bool flightMode) noexcept
{
    FillGradV(canvas, 0, 0, 320, 18, Hex(0x394159U), Hex(0x0B0E1BU));
    FillRect(canvas, 0, 17, 320, 1, Hex(0x646786U));

    const ColorRgb565 barColor = flightMode ? kSilverColor : kGreenLight;
    for (std::int32_t i = 0; i < 4; ++i)
    {
        FillRect(canvas, 5 + i * 4, 12 - i * 3, 3, 3 + i * 3, barColor);
    }
    static_cast<void>(DeckUiFont::DrawText(canvas, 24, 1, flightMode ? "OFF" : "LoRa", kWhite,
                                           DeckFontFace::Bold12));

    for (std::int32_t i = 0; i < 3; ++i)
    {
        for (std::int32_t j = -2 * i; j <= 2 * i; ++j)
        {
            const std::int32_t aj = (j < 0) ? -j : j;
            FillRect(canvas, 71 + j, 12 - i * 4 + (aj * 42) / 100, 2, 2, kSilverColor);
        }
    }
    if (state.m_wifiMode != api::user_interface::StatusWifiMode::Connected)
    {
        DrawThickLine(canvas, 66, 4, 77, 14, kWhite, 1);
    }

    DeckUiFont::DrawTextCentered(canvas, 127, 1, profileLabel, kWhite, DeckFontFace::Bold12, 84);

    DrawBevelBox(canvas, 177, 2, 23, 14, Hex(0x566078U));
    DeckUiFont::DrawTextCentered(canvas, 189, 1, isRuLayout ? "RU" : "EN", kWhite,
                                 DeckFontFace::Bold12, 22);

    std::array<char, 16U> midBuf{};
    foundation::BufferWriter mw{midBuf};
    if (onHome)
    {
        mw.write("\xE2\x86\x91").write_u64(state.m_outboxCount > 0U ? state.m_outboxCount : 2U);
    }
    else
    {
        const std::uint8_t hh = state.m_hour;
        const std::uint8_t mm = state.m_minute;
        if (hh < 10U)
        {
            mw.write("0");
        }
        mw.write_u64(hh).write(":");
        if (mm < 10U)
        {
            mw.write("0");
        }
        mw.write_u64(mm);
    }
    DeckUiFont::DrawTextCentered(canvas, 226, 2, mw.view(), onHome ? kSilverColor : kWhite,
                                 DeckFontFace::Mono11, 40);

    std::array<char, 12U> pctBuf{};
    foundation::BufferWriter pw{pctBuf};
    pw.write_u64(state.m_batteryPercent).write("%");
    DeckUiFont::DrawTextRight(canvas, 284, 1, pw.view(), kWhite, DeckFontFace::Bold12, 36);

    FillRect(canvas, 289, 4, 23, 11, kWhite);
    FillRect(canvas, 312, 7, 2, 5, kWhite);
    FillRect(canvas, 290, 5, 21, 9, kBlack);
    const std::int32_t segs = static_cast<std::int32_t>((state.m_batteryPercent + 19U) / 25U);
    for (std::int32_t i = 0; i < 4 && i < segs; ++i)
    {
        FillGradV(canvas, 291 + 4 * i, 6, 3, 7, Hex(0xCAFFAAU), Hex(0x39C475U));
    }
}

void DrawDeckCommandBar(Rgb565Canvas& canvas, std::string_view leftText,
                        std::string_view centerText, std::string_view rightText) noexcept
{
    FillGradV(canvas, 0, 218, 320, 22, Hex(0x363E52U), Hex(0x080B16U));
    FillRect(canvas, 0, 218, 320, 1, Hex(0x76809CU));
    FillRect(canvas, 98, 221, 1, 16, Hex(0x515770U));
    FillRect(canvas, 221, 221, 1, 16, Hex(0x515770U));
    DeckUiFont::DrawTextCentered(canvas, 49, 221, leftText, kWhite, DeckFontFace::Bold12, 94);
    DeckUiFont::DrawTextCentered(canvas, 160, 221, centerText, Hex(0xA6DAFFU), DeckFontFace::Bold12,
                                 116);
    DeckUiFont::DrawTextCentered(canvas, 271, 221, rightText, kWhite, DeckFontFace::Bold12, 94);
}

void DrawDeckTitleBar(Rgb565Canvas& canvas, std::string_view title, std::string_view rightInfo,
                      const ThemePalette& theme) noexcept
{
    const bool night = (theme.m_mode == api::user_interface::UiThemeMode::ObsidianNight);
    FillGradV(canvas, 0, 18, 320, 26, night ? Hex(0x323850U) : kWhite, theme.m_tabSurface);
    FillRect(canvas, 0, 43, 320, 1, theme.m_divider);
    const std::int32_t rw = DeckUiFont::MeasureWidth(rightInfo, DeckFontFace::Mono11);
    static_cast<void>(DeckUiFont::DrawText(canvas, 7, 23, title, theme.m_textPrimary,
                                           DeckFontFace::Bold12, 300 - rw));
    if (!rightInfo.empty())
    {
        DeckUiFont::DrawTextRight(canvas, 313, 24, rightInfo, theme.m_accentLink,
                                  DeckFontFace::Mono11, 140);
    }
}

void DrawDeckSectionStrip(Rgb565Canvas& canvas, std::int32_t y, std::string_view leftText,
                          std::string_view rightText, const ThemePalette& theme) noexcept
{
    FillRect(canvas, 0, y, 320, 20, theme.m_tabSurface);
    FillRect(canvas, 0, y + 19, 320, 1, theme.m_divider);
    const std::int32_t rw = DeckUiFont::MeasureWidth(rightText, DeckFontFace::Regular12);
    static_cast<void>(DeckUiFont::DrawText(canvas, 7, y + 2, leftText, theme.m_textMuted,
                                           DeckFontFace::Bold12, 300 - rw));
    if (!rightText.empty())
    {
        DeckUiFont::DrawTextRight(canvas, 313, y + 2, rightText, theme.m_accentLink,
                                  DeckFontFace::Regular12, 160);
    }
}

void DrawDeckModalOverlay(Rgb565Canvas& canvas, std::string_view title,
                          std::span<const std::string_view> items, std::size_t cursor,
                          const ThemePalette& theme) noexcept
{
    const bool night = (theme.m_mode == api::user_interface::UiThemeMode::ObsidianNight);
    FillRectAlpha(canvas, 0, 18, 320, 200, Hex(0x000000U), 153U);
    const std::int32_t count = static_cast<std::int32_t>(items.size());
    const std::int32_t y = 113 - count * 13;
    DrawBevelBox(canvas, 35, y - 2, 250, 32 + count * 26, kBlack);
    FillRect(canvas, 37, y, 246, 28 + count * 26, theme.m_background);
    FillRect(canvas, 37, y, 246, 26, theme.m_tabSurface);
    DeckUiFont::DrawTextCentered(canvas, 160, y + 5, title, theme.m_textPrimary,
                                 DeckFontFace::Bold12, 230);
    for (std::int32_t i = 0; i < count; ++i)
    {
        const std::int32_t ty = y + 27 + i * 26;
        const bool sel = (static_cast<std::size_t>(i) == cursor);
        if (sel)
        {
            DrawFocusBevel(canvas, 38, ty, 244, 26, night);
        }
        static_cast<void>(
            DeckUiFont::DrawText(canvas, 48, ty + 5, items[static_cast<std::size_t>(i)],
                                 sel ? kWhite : theme.m_textPrimary, DeckFontFace::Regular12, 222));
    }
    DrawDeckCommandBar(canvas, "\xE2\x86\x91 \xE2\x86\x93", "OK",
                       (title == "Menu") ? "Back" : "Назад");
}

} // namespace gbx::apps::desktop_shell::art
