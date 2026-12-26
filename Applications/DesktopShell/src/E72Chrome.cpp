#include "gbx/Applications/DesktopShell/E72Chrome.hpp"

#include <algorithm>
#include <array>

#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::e72_ui
{
namespace
{

constexpr std::uint16_t Pack565(std::int32_t r, std::int32_t g, std::int32_t b) noexcept
{
    const auto cr = static_cast<std::uint16_t>(std::clamp<std::int32_t>(r, 0, 255));
    const auto cg = static_cast<std::uint16_t>(std::clamp<std::int32_t>(g, 0, 255));
    const auto cb = static_cast<std::uint16_t>(std::clamp<std::int32_t>(b, 0, 255));
    return static_cast<std::uint16_t>(((cr >> 3U) << 11U) | ((cg >> 2U) << 5U) | (cb >> 3U));
}

constexpr std::array<std::int8_t, 12U> kClockTickX{0, 12,  24,  24,  24,  12,
                                                   0, -12, -24, -24, -24, -12};
constexpr std::array<std::int8_t, 12U> kClockTickY{-24, -24, -12, 0, 12,  24,
                                                   24,  24,  12,  0, -12, -24};

} // namespace

const E72ThemePalette& ThemeForId(E72ThemeId id) noexcept
{
    const auto idx = std::min<std::size_t>(static_cast<std::size_t>(id),
                                           api::graphics::e72::kE72Themes.size() - 1U);
    return api::graphics::e72::kE72Themes[idx];
}

void DrawE72Wallpaper(Rgb565Canvas& canvas, E72ThemeId themeId) noexcept
{
    const E72ThemePalette& th = ThemeForId(themeId);
    // Exact linear axis from DESIGN_SYSTEM.md: (64,274) -> (222,-43), stops 0, 0.72, 1.
    constexpr std::int32_t kDx = 222 - 64;
    constexpr std::int32_t kDy = -43 - 274;
    constexpr std::int32_t kLenSq = kDx * kDx + kDy * kDy;
    const std::int32_t r0 = th.baseRgb[0];
    const std::int32_t g0 = th.baseRgb[1];
    const std::int32_t b0 = th.baseRgb[2];
    const std::int32_t r1 = th.metalRgb[0];
    const std::int32_t g1 = th.metalRgb[1];
    const std::int32_t b1 = th.metalRgb[2];
    const std::int32_t r2 = th.sheenRgb[0];
    const std::int32_t g2 = th.sheenRgb[1];
    const std::int32_t b2 = th.sheenRgb[2];

    for (std::int32_t y = 0; y < 240; ++y)
    {
        auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(y));
        const std::int32_t baseDot = (y - 274) * kDy;
        for (std::int32_t x = 0; x < 320; ++x)
        {
            const std::int32_t dot = (x - 64) * kDx + baseDot;
            std::int32_t t = (dot * 256) / kLenSq;
            t = std::clamp<std::int32_t>(t, 0, 256);
            std::int32_t rr = 0;
            std::int32_t gg = 0;
            std::int32_t bb = 0;
            if (t <= 184)
            {
                const std::int32_t k = (t * 256) / 184;
                rr = r0 + (((r1 - r0) * k) >> 8);
                gg = g0 + (((g1 - g0) * k) >> 8);
                bb = b0 + (((b1 - b0) * k) >> 8);
            }
            else
            {
                const std::int32_t k = ((t - 184) * 256) / 72;
                rr = r1 + (((r2 - r1) * k) >> 8);
                gg = g1 + (((g2 - g1) * k) >> 8);
                bb = b1 + (((b2 - b1) * k) >> 8);
            }
            // Subtle deterministic metallic micro-grain (no PRNG, no libm).
            const std::int32_t gMod = ((43 * x + 37 * y + 3 * x * y) % 11) - 5;
            const std::int32_t grain = (gMod * 3) / 7;
            row[static_cast<std::size_t>(x)] = Pack565(rr + grain, gg + grain, bb + grain);
        }
    }
}

void DrawE72SelectionCard(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                          std::int32_t h, const E72ThemePalette& theme, std::uint8_t alpha) noexcept
{
    if (w < 6 || h < 6 || alpha == 0U)
    {
        return;
    }
    E72Renderer::FillRoundRect(canvas, x, y, w, h, 4, E72Renderer::C565(theme.rim), alpha);
    E72Renderer::FillRoundRect(canvas, x + 1, y + 1, w - 2, h - 2, 3,
                               E72Renderer::C565(theme.inner), alpha);
    const std::int32_t mid = (h - 4) / 2;
    E72Renderer::FillRoundGradV(canvas, x + 2, y + 2, w - 4, mid, 2, E72Renderer::C565(0xFFFFU),
                                E72Renderer::C565(0xFFDFU), alpha);
    E72Renderer::FillRoundGradV(canvas, x + 2, y + 2 + mid, w - 4, (h - 4) - mid, 2,
                                E72Renderer::C565(0xFFDFU), E72Renderer::C565(theme.bottom), alpha);
}

void DrawE72DottedHLine(Rgb565Canvas& canvas, std::int32_t x0, std::int32_t x1, std::int32_t y,
                        ColorRgb565 color) noexcept
{
    if (y < 0 || y >= canvas.Height())
    {
        return;
    }
    const std::int32_t sx = std::max<std::int32_t>(x0, 0);
    const std::int32_t ex = std::min<std::int32_t>(x1, canvas.Width());
    auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(y));
    for (std::int32_t x = sx; x < ex; x += 2)
    {
        row[static_cast<std::size_t>(x)] = color.raw();
    }
}

void DrawE72StatusPane(Rgb565Canvas& canvas, const E72ThemePalette& theme, std::string_view title,
                       std::string_view rightDate, std::string_view radioLabel, bool offline,
                       std::uint8_t signalBars, std::uint8_t batteryBars) noexcept
{
    const ColorRgb565 ink = E72Renderer::C565(theme.ink);
    E72Renderer::FillRectAlpha(canvas, 0, 0, 320, 21,
                               theme.isLight ? E72Renderer::C565(0x0000U)
                                             : E72Renderer::C565(0xFFFFU),
                               theme.isLight ? 14U : 10U);
    if (offline)
    {
        E72Renderer::DrawLine(canvas, 2, 13, 7, 18, ink, 1);
        E72Renderer::DrawLine(canvas, 7, 13, 2, 18, ink, 1);
    }
    else
    {
        const std::uint8_t bars = std::min<std::uint8_t>(signalBars, 7U);
        for (std::int32_t i = 0; i < 7; ++i)
        {
            const std::uint8_t a = (i >= (7 - bars)) ? 255U : 80U;
            E72Renderer::FillRectAlpha(canvas, 2, 1 + i * 3, 5, 2, ink, a);
        }
        static_cast<void>(
            E72Renderer::DrawText(canvas, 9, 17, radioLabel, ink, E72FontFace::Small11, 22));
    }
    const std::int32_t titleMaxW = rightDate.empty() ? 260 : 140;
    static_cast<void>(
        E72Renderer::DrawText(canvas, 32, 17, title, ink, E72FontFace::Title14, titleMaxW));
    if (!rightDate.empty())
    {
        E72Renderer::DrawTextRight(canvas, 290, 17, rightDate, ink, E72FontFace::Title14, 138);
    }
    // Authentic Nokia E72 battery icon (301,9,5,7) + 7 horizontal thin bars on right edge.
    E72Renderer::FillRect(canvas, 302, 8, 3, 1, ink);
    E72Renderer::StrokeRoundRect(canvas, 301, 9, 5, 7, 0, ink);
    const std::uint8_t bBars = std::min<std::uint8_t>(batteryBars, 7U);
    for (std::int32_t i = 0; i < 7; ++i)
    {
        const std::uint8_t a = (i < bBars) ? 255U : 70U;
        E72Renderer::FillRectAlpha(canvas, 313, 19 - i * 3, 5, 2, ink, a);
    }
}

void DrawE72SoftkeyBar(Rgb565Canvas& canvas, const E72ThemePalette& theme, std::string_view left,
                       std::string_view clockText, std::string_view right, bool showUsb,
                       bool darkBar) noexcept
{
    const ColorRgb565 ink = darkBar ? E72Renderer::C565(0xFFFFU) : E72Renderer::C565(theme.ink);
    if (darkBar)
    {
        E72Renderer::FillRect(canvas, 0, 219, 320, 21, E72Renderer::C565(0x2104U));
    }
    else
    {
        E72Renderer::FillRectAlpha(canvas, 0, 216, 320, 24, E72Renderer::C565(0x0000U),
                                   theme.isLight ? 16U : 34U);
    }
    static_cast<void>(E72Renderer::DrawText(canvas, 3, 235, left, ink, E72FontFace::Title14, 120));
    if (showUsb)
    {
        E72Renderer::FillRect(canvas, 130, 228, 10, 2, ink);
        E72Renderer::FillRect(canvas, 128, 227, 2, 4, ink);
        E72Renderer::FillRect(canvas, 135, 225, 3, 1, ink);
        E72Renderer::FillRect(canvas, 135, 232, 3, 1, ink);
    }
    if (!clockText.empty())
    {
        E72Renderer::DrawTextCentered(canvas, showUsb ? 209 : 214, 235, clockText, ink,
                                      E72FontFace::Grid12, 68);
    }
    E72Renderer::DrawTextRight(canvas, 317, 235, right, ink, E72FontFace::Title14, 80);
}

void DrawE72Scrollbar(Rgb565Canvas& canvas, const E72ThemePalette& theme, std::int32_t x,
                      std::int32_t y, std::int32_t h, std::size_t visible, std::size_t total,
                      std::size_t first) noexcept
{
    if (total == 0U || h < 8)
    {
        return;
    }
    E72Renderer::FillRoundRect(canvas, x, y, 6, h, 3, E72Renderer::C565(0xAD55U), 153U);
    const std::size_t vis = std::min(visible, total);
    const std::int32_t thumbH = std::max<std::int32_t>(
        12, static_cast<std::int32_t>((static_cast<std::size_t>(h) * vis) / total));
    const std::size_t maxFirst = (total > vis) ? (total - vis) : 1U;
    const std::int32_t thumbY =
        y + static_cast<std::int32_t>(
                (static_cast<std::size_t>(h - thumbH) * std::min(first, maxFirst)) / maxFirst);
    const ColorRgb565 thumb =
        theme.isLight ? E72Renderer::C565(0x630DU) : E72Renderer::C565(0xFFFFU);
    E72Renderer::FillRoundRect(canvas, x, thumbY, 6, thumbH, 3, thumb);
}

void DrawE72AnalogClock(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::uint8_t hour,
                        std::uint8_t minute, std::uint8_t second) noexcept
{
    // Exact 58x57 square metallic-beveled Nokia E72 clock widget.
    E72Renderer::FillRoundRect(canvas, x, y, 58, 57, 4, E72Renderer::C565(0xFFFFU));
    E72Renderer::FillRoundGradV(canvas, x + 1, y + 1, 56, 28, 3, E72Renderer::C565(0xB576U),
                                E72Renderer::C565(0x52AAU));
    E72Renderer::FillRoundGradV(canvas, x + 1, y + 29, 56, 27, 3, E72Renderer::C565(0x4A29U),
                                E72Renderer::C565(0x39C8U));
    const std::int32_t cx = x + 29;
    const std::int32_t cy = y + 28;
    for (std::size_t i = 0U; i < 12U; ++i)
    {
        const std::int32_t sz = ((i % 3U) == 0U) ? 4 : 2;
        E72Renderer::FillRect(canvas, cx + kClockTickX[i] - sz / 2, cy + kClockTickY[i] - sz / 2,
                              sz, sz, E72Renderer::C565(0xFFFFU));
    }
    // Classic E72 crisp white hands (approx 6:03 -> hour down, minute up-right).
    const std::int32_t minIdx = (minute / 5U) % 12U;
    const std::int32_t hrIdx = (hour % 12U);
    E72Renderer::DrawLine(canvas, cx - 1, cy - 2, cx - 1 + (kClockTickX[hrIdx] * 11) / 24,
                          cy + (kClockTickY[hrIdx] * 11) / 24, E72Renderer::C565(0xFFFFU), 3);
    E72Renderer::DrawLine(canvas, cx - 1, cy, cx - 1 + (kClockTickX[minIdx] * 19) / 24,
                          cy + (kClockTickY[minIdx] * 19) / 24, E72Renderer::C565(0xFFFFU), 2);
    if ((second & 1U) == 0U)
    {
        const std::int32_t sIdx = (second / 5U) % 12U;
        E72Renderer::DrawLine(canvas, cx, cy, cx + (kClockTickX[sIdx] * 21) / 24,
                              cy + (kClockTickY[sIdx] * 21) / 24, E72Renderer::C565(0xDEFBU), 1);
    }
}

void DrawE72OptionsPopup(Rgb565Canvas& canvas, const E72ThemePalette& theme,
                         std::span<const std::string_view> items, std::size_t cursor,
                         std::int32_t offsetY, std::uint8_t alpha, std::string_view leftSoft,
                         std::string_view rightSoft) noexcept
{
    E72Renderer::FillRectAlpha(canvas, 0, 0, 320, 240, E72Renderer::C565(0x0000U),
                               static_cast<std::uint8_t>((alpha * 70U) / 255U));
    const std::int32_t py = 55 + offsetY;
    E72Renderer::FillRoundRect(canvas, 76, py, 197, 155, 2, E72Renderer::C565(0xFFFFU), alpha);
    E72Renderer::FillRectAlpha(canvas, 78, py + 2, 193, 151, E72Renderer::C565(theme.popup), alpha);
    const std::size_t visible = std::min<std::size_t>(items.size(), 6U);
    const std::size_t first = (cursor >= visible) ? (cursor - visible + 1U) : 0U;
    for (std::size_t row = 0U; row < visible; ++row)
    {
        const std::size_t idx = first + row;
        const std::int32_t ry = py + 6 + static_cast<std::int32_t>(row) * 23;
        const bool sel = (idx == cursor);
        if (sel)
        {
            DrawE72SelectionCard(canvas, 80, ry, 178, 23, theme, alpha);
        }
        static_cast<void>(E72Renderer::DrawText(canvas, 87, ry + 17, items[idx],
                                                E72Renderer::C565(0x0000U), E72FontFace::Title14,
                                                166, alpha));
    }
    if (items.size() > 6U)
    {
        DrawE72Scrollbar(canvas, theme, 261, py + 5, 137, visible, items.size(), first);
    }
    DrawE72SoftkeyBar(canvas, theme, leftSoft, "", rightSoft, false, true);
}

void FormatE72Clock12Or24(std::uint8_t hour, std::uint8_t minute, bool ru24h,
                          std::span<char, 16U> out) noexcept
{
    foundation::BufferWriter w{out};
    if (ru24h)
    {
        if (hour < 10U)
        {
            w.write("0");
        }
        w.write_u64(hour).write(":");
        if (minute < 10U)
        {
            w.write("0");
        }
        w.write_u64(minute);
        return;
    }
    const bool pm = (hour >= 12U);
    std::uint8_t h12 = hour % 12U;
    if (h12 == 0U)
    {
        h12 = 12U;
    }
    w.write_u64(h12).write(":");
    if (minute < 10U)
    {
        w.write("0");
    }
    w.write_u64(minute).write(pm ? " pm" : " am");
}

} // namespace gbx::apps::desktop_shell::e72_ui
