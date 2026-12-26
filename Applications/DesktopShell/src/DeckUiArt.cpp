#include "gbx/Applications/DesktopShell/DeckUiArt.hpp"

#include <algorithm>
#include <array>

namespace gbx::apps::desktop_shell::art
{
namespace
{

std::uint32_t g_seed = 881U;

[[nodiscard]] float NextRand() noexcept
{
    g_seed = 1664525U * g_seed + 1013904223U;
    return static_cast<float>(g_seed) * (1.0F / 4294967296.0F);
}

[[nodiscard]] float FastSin(float x) noexcept
{
    constexpr float kPi = 3.14159265F;
    constexpr float kTwoPi = 6.28318530F;
    while (x > kPi)
    {
        x -= kTwoPi;
    }
    while (x < -kPi)
    {
        x += kTwoPi;
    }
    const float y = (4.0F / kPi) * x - (4.0F / (kPi * kPi)) * x * ((x < 0.0F) ? -x : x);
    return 0.225F * (y * ((y < 0.0F) ? -y : y) - y) + y;
}

[[nodiscard]] float FastCos(float x) noexcept
{
    return FastSin(x + 1.57079632F);
}

[[nodiscard]] float FastExpNeg(float t) noexcept
{
    if (t >= 10.0F)
    {
        return 0.0F;
    }
    const float inv = 1.0F / (1.0F + t + 0.48F * t * t + 0.235F * t * t * t);
    return inv;
}

[[nodiscard]] std::int32_t IntSqrt(std::int32_t v) noexcept
{
    if (v <= 0)
    {
        return 0;
    }
    std::int32_t x = v;
    std::int32_t y = (x + 1) / 2;
    while (y < x)
    {
        x = y;
        y = (x + v / x) / 2;
    }
    return x;
}

[[nodiscard]] std::int32_t RoundI(float v) noexcept
{
    return static_cast<std::int32_t>((v >= 0.0F) ? (v + 0.5F) : (v - 0.5F));
}

void DrawPine(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t h,
              ColorRgb565 c) noexcept
{
    FillRect(canvas, x, y - h, 1, h, c);
    for (std::int32_t a = 2; a < h - 2; ++a)
    {
        const float factor = 0.28F * (0.70F + NextRand() * 0.55F);
        const std::int32_t w = std::max<std::int32_t>(
            (a >= 4) ? 1 : 0, static_cast<std::int32_t>(static_cast<float>(a) * factor));
        FillRect(canvas, x - w, y - h + a, 2 * w + 1, 1, c);
    }
}

void DrawSkyLayer(Rgb565Canvas& canvas, bool day) noexcept
{
    FillGradV(canvas, 0, 18, 320, 58, day ? Hex(0x285CA7U) : Hex(0x292365U),
              day ? Hex(0x88DCFFU) : Hex(0xBC67AFU));
    FillGradV(canvas, 0, 68, 320, 29, day ? Hex(0x88DCFFU) : Hex(0xBC67AFU),
              day ? Hex(0xFFF5B4U) : Hex(0xFFB075U));
    for (int i = 0; i < 58; ++i)
    {
        FillRectAlpha(canvas, static_cast<std::int32_t>(NextRand() * 320.0F),
                      20 + static_cast<std::int32_t>(NextRand() * 44.0F), 1, 1, Hex(0xFFFFFFU),
                      170U);
    }
    for (int i = 0; i < 34; ++i)
    {
        const std::int32_t cx = static_cast<std::int32_t>(NextRand() * 320.0F);
        const std::int32_t cy = 45 + static_cast<std::int32_t>(NextRand() * 42.0F);
        FillRectAlpha(canvas, cx, cy, static_cast<std::int32_t>(NextRand() * 38.0F), 1,
                      Hex(0xFFDED8U), 90U);
        FillRectAlpha(canvas, cx + 8, cy - 2, static_cast<std::int32_t>(NextRand() * 20.0F), 2,
                      Hex(0xFFD9CFU), 51U);
    }
    DrawDisk(canvas, 206, 75, 15, Hex(0xFFCB94U));
    DrawDisk(canvas, 206, 74, 14, Hex(0xFFF5BDU));
    for (std::int32_t i = 0; i < 4; ++i)
    {
        FillRect(canvas, 184 + i * 3, 76 + 3 * i, 42, 1, Hex(0xFFB690U));
    }
}

void DrawMountainLakeLayer(Rgb565Canvas& canvas, bool day,
                           const std::array<ColorRgb565, 4>& shades) noexcept
{
    for (int k = 0; k < 4; ++k)
    {
        float j = 0.0F;
        for (std::int32_t x = 0; x < 320; ++x)
        {
            j = j * 0.86F + (NextRand() - 0.5F) * 2.0F;
            const float dx = static_cast<float>(x - 265) / 34.0F;
            const float leftSlope = static_cast<float>(std::max<std::int32_t>(0, 40 - x)) * 0.35F;
            const float yf =
                79.0F + static_cast<float>(k * 8) +
                5.0F * FastSin(static_cast<float>(x) / 19.0F + static_cast<float>(k * 5)) +
                3.0F * FastCos(static_cast<float>(x) / 7.0F + static_cast<float>(k)) + j -
                22.0F * FastExpNeg(dx * dx) - leftSlope;
            const std::int32_t y = RoundI(yf);
            FillRect(canvas, x, y, 1, 124 - y, shades[static_cast<std::size_t>(k)]);
            if (k == 3 && NextRand() < 0.33F)
            {
                DrawPine(canvas, x, y + 2, 4 + static_cast<std::int32_t>(NextRand() * 12.0F),
                         shades[3]);
            }
        }
    }
    FillGradV(canvas, 0, 100, 320, 32, day ? Hex(0x79CBEEU) : Hex(0xD684B1U), shades[2]);
    for (int i = 0; i < 220; ++i)
    {
        FillRectAlpha(canvas, static_cast<std::int32_t>(NextRand() * 320.0F),
                      100 + static_cast<std::int32_t>(NextRand() * 29.0F),
                      static_cast<std::int32_t>(NextRand() * 17.0F), 1, Hex(0x34316AU), 85U);
    }
    for (int i = 0; i < 48; ++i)
    {
        FillRectAlpha(canvas, 190 + static_cast<std::int32_t>(NextRand() * 24.0F),
                      100 + static_cast<std::int32_t>(NextRand() * 20.0F),
                      static_cast<std::int32_t>(NextRand() * 13.0F), 1, Hex(0xFFE899U), 170U);
    }
}

void DrawForegroundMast(Rgb565Canvas& canvas, ColorRgb565 fg) noexcept
{
    for (std::int32_t x = 0; x < 320; ++x)
    {
        const float d1 = static_cast<float>(x - 269) / 57.0F;
        const float d2 = static_cast<float>(x) / 94.0F;
        const float yf = 124.0F - 40.0F * FastExpNeg(d1 * d1) - 29.0F * FastExpNeg(d2 * d2) +
                         FastSin(static_cast<float>(x) / 10.0F) * 2.0F;
        const std::int32_t y = RoundI(yf);
        FillRect(canvas, x, y, 1, 132 - y, fg);
        if (NextRand() < 0.32F)
        {
            const float span = (x > 290 || x < 27) ? 32.0F : 13.0F;
            DrawPine(canvas, x, y + 3, static_cast<std::int32_t>(NextRand() * span) + 6, fg);
        }
    }
    for (const std::int32_t side : {-1, 1})
    {
        DrawThickLine(canvas, 263, 36, 263 + 9 * side, 86, fg, 2);
        DrawThickLine(canvas, 263, 44, 263 + 40 * side, 90, fg, 1);
        for (std::int32_t j = 0; j < 5; ++j)
        {
            const std::int32_t y = 39 + j * 9;
            DrawThickLine(canvas, 263 - side * (j + 1), y, 263 + side * (j + 3), y + 9, fg, 1);
            FillRect(canvas, 257, y, 14, 1, fg);
        }
    }
    FillRect(canvas, 263, 26, 2, 20, fg);
    FillRect(canvas, 255, 45, 18, 2, fg);
    FillRect(canvas, 258, 34, 12, 2, fg);
    DrawDiskAlpha(canvas, 264, 26, 3, Hex(0xFF7281U), 102U);
    DrawDisk(canvas, 264, 26, 1, Hex(0xFFDF95U));
    FillRect(canvas, 231, 83, 20, 11, fg);
    for (std::int32_t i = 0; i < 7; ++i)
    {
        FillRect(canvas, 228 + i, 83 - i, 26 - 2 * i, 1, fg);
    }
    FillRect(canvas, 234, 85, 4, 3, Hex(0xFFBE74U));
    FillRect(canvas, 241, 85, 3, 3, Hex(0xFFE788U));
    for (const std::int32_t px : {18, 34, 306, 315})
    {
        DrawPine(canvas, px, 111, 30 + static_cast<std::int32_t>(NextRand() * 31.0F),
                 Hex(0x0C102AU));
    }
}

} // namespace

ColorRgb565 BlendRgb565(ColorRgb565 dst, ColorRgb565 src, std::uint8_t alpha) noexcept
{
    if (alpha == 0U)
    {
        return dst;
    }
    if (alpha == 255U)
    {
        return src;
    }
    const std::uint32_t inv = 255U - alpha;
    const std::uint32_t sr = (src.raw() >> 11U) & 0x1FU;
    const std::uint32_t sg = (src.raw() >> 5U) & 0x3FU;
    const std::uint32_t sb = src.raw() & 0x1FU;
    const std::uint32_t dr = (dst.raw() >> 11U) & 0x1FU;
    const std::uint32_t dg = (dst.raw() >> 5U) & 0x3FU;
    const std::uint32_t db = dst.raw() & 0x1FU;
    const std::uint16_t r = static_cast<std::uint16_t>((sr * alpha + dr * inv) / 255U);
    const std::uint16_t g = static_cast<std::uint16_t>((sg * alpha + dg * inv) / 255U);
    const std::uint16_t b = static_cast<std::uint16_t>((sb * alpha + db * inv) / 255U);
    return ColorRgb565::from_raw(static_cast<std::uint16_t>((r << 11U) | (g << 5U) | b));
}

void FillRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h,
              ColorRgb565 color) noexcept
{
    if (w <= 0 || h <= 0)
    {
        return;
    }
    canvas.FillRect({static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                     static_cast<std::uint16_t>(w), static_cast<std::uint16_t>(h)},
                    color);
}

void FillRectAlpha(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                   std::int32_t h, ColorRgb565 color, std::uint8_t alpha) noexcept
{
    if (w <= 0 || h <= 0 || alpha == 0U)
    {
        return;
    }
    if (alpha == 255U)
    {
        FillRect(canvas, x, y, w, h, color);
        return;
    }
    const std::int32_t x0 = std::max<std::int32_t>(x, 0);
    const std::int32_t y0 = std::max<std::int32_t>(y, 0);
    const std::int32_t x1 = std::min<std::int32_t>(x + w, canvas.Width());
    const std::int32_t y1 = std::min<std::int32_t>(y + h, canvas.Height());
    for (std::int32_t py = y0; py < y1; ++py)
    {
        auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(py));
        for (std::int32_t px = x0; px < x1; ++px)
        {
            const auto dst = ColorRgb565::from_raw(row[static_cast<std::size_t>(px)]);
            row[static_cast<std::size_t>(px)] = BlendRgb565(dst, color, alpha).raw();
        }
    }
}

void FillGradV(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h,
               ColorRgb565 top, ColorRgb565 bottom) noexcept
{
    if (w <= 0 || h <= 0)
    {
        return;
    }
    canvas.FillGradientV({static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                          static_cast<std::uint16_t>(w), static_cast<std::uint16_t>(h)},
                         top, bottom);
}

void DrawDisk(Rgb565Canvas& canvas, std::int32_t cx, std::int32_t cy, std::int32_t r,
              ColorRgb565 color) noexcept
{
    for (std::int32_t i = -r; i <= r; ++i)
    {
        const std::int32_t w = IntSqrt(r * r - i * i);
        FillRect(canvas, cx - w, cy + i, 2 * w + 1, 1, color);
    }
}

void DrawDiskAlpha(Rgb565Canvas& canvas, std::int32_t cx, std::int32_t cy, std::int32_t r,
                   ColorRgb565 color, std::uint8_t alpha) noexcept
{
    for (std::int32_t i = -r; i <= r; ++i)
    {
        const std::int32_t w = IntSqrt(r * r - i * i);
        FillRectAlpha(canvas, cx - w, cy + i, 2 * w + 1, 1, color, alpha);
    }
}

void DrawThickLine(Rgb565Canvas& canvas, std::int32_t x0, std::int32_t y0, std::int32_t x1,
                   std::int32_t y1, ColorRgb565 color, std::int32_t thickness) noexcept
{
    const std::int32_t dx = x1 - x0;
    const std::int32_t dy = y1 - y0;
    const std::int32_t adx = (dx < 0) ? -dx : dx;
    const std::int32_t ady = (dy < 0) ? -dy : dy;
    const std::int32_t n = std::max<std::int32_t>(std::max<std::int32_t>(adx, ady), 1);
    for (std::int32_t i = 0; i <= n; ++i)
    {
        const std::int32_t px = x0 + (dx * i + n / 2) / n;
        const std::int32_t py = y0 + (dy * i + n / 2) / n;
        FillRect(canvas, px, py, thickness, thickness, color);
    }
}

void DrawAlpinePanorama(Rgb565Canvas& canvas, bool day) noexcept
{
    const auto prevClip = canvas.ClipRect();
    canvas.SetClipRect(prevClip.intersection({0, 18, 320U, 97U}));
    g_seed = 881U;
    DrawSkyLayer(canvas, day);
    const std::array<ColorRgb565, 4> shades =
        day ? std::array<ColorRgb565, 4>{Hex(0x759CBDU), Hex(0x4B799FU), Hex(0x214A77U),
                                         Hex(0x102949U)}
            : std::array<ColorRgb565, 4>{Hex(0x935694U), Hex(0x633F84U), Hex(0x392D68U),
                                         Hex(0x151639U)};
    DrawMountainLakeLayer(canvas, day, shades);
    DrawForegroundMast(canvas, shades[3]);
    canvas.SetClipRect(prevClip);
}

} // namespace gbx::apps::desktop_shell::art
