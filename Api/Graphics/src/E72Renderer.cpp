#include "gbx/Api/Graphics/E72Renderer.hpp"

#include <algorithm>
#include <array>

namespace gbx::api::graphics::e72
{
namespace
{

constexpr std::int32_t kMaxIconSide = 44;

constexpr std::array<std::int16_t, 36U> kSinDeg10Q8{
    0,    44,   88,   128,  165,  196,  222,  241,  252,  256,  252,  241,
    222,  196,  165,  128,  88,   44,   0,    -44,  -88,  -128, -165, -196,
    -222, -241, -252, -256, -252, -241, -222, -196, -165, -128, -88,  -44,
};

[[nodiscard]] const E72SpriteSlice& SelectSlice(E72IconId id, E72IconSize sizeSlot) noexcept
{
    const auto idx = std::min<std::size_t>(static_cast<std::size_t>(id),
                                           static_cast<std::size_t>(E72IconId::Count) - 1U);
    const E72IconRecord& rec = kE72Icons[idx];
    if (sizeSlot == E72IconSize::S44)
    {
        return (rec.s44.dataLength > 0U) ? rec.s44 : rec.s32;
    }
    if (sizeSlot == E72IconSize::S32)
    {
        return (rec.s32.dataLength > 0U) ? rec.s32 : rec.s16;
    }
    if (sizeSlot == E72IconSize::S24)
    {
        return (rec.s24.dataLength > 0U) ? rec.s24 : rec.s32;
    }
    return (rec.s16.dataLength > 0U) ? rec.s16 : rec.s32;
}

[[nodiscard]] std::int32_t CornerInset(std::int32_t row, std::int32_t h,
                                       std::int32_t radius) noexcept
{
    const std::int32_t dist =
        (radius <= 0) ? -1 : ((row < radius) ? (radius - 1 - row) : (row - (h - radius)));
    if (dist < 0)
    {
        return 0;
    }
    return (radius == 1) ? 1 : ((dist >= radius - 1) ? 2 : ((dist >= radius - 2) ? 1 : 0));
}

void DecodeSpriteIndices(const E72SpriteSlice& sl,
                         std::array<std::uint8_t, kMaxIconSide * kMaxIconSide>& out) noexcept
{
    const std::size_t total = static_cast<std::size_t>(sl.size) * static_cast<std::size_t>(sl.size);
    std::size_t px = 0U;
    std::size_t pos = sl.dataOffset;
    const std::size_t end = pos + sl.dataLength;
    while (pos < end && px < total)
    {
        const std::uint8_t cmd = kE72IconRle[pos++];
        const std::uint8_t type = cmd & 0xC0U;
        const std::size_t count = static_cast<std::size_t>(cmd & 0x3FU) + 1U;
        if (type == 0x00U || type == 0x40U)
        {
            const std::uint8_t val = (type == 0x40U && pos < end) ? kE72IconRle[pos++] : 0U;
            const std::size_t n = std::min(count, total - px);
            std::fill_n(out.data() + px, n, val);
            px += n;
        }
        else
        {
            const std::size_t n = std::min({count, total - px, end - pos});
            std::copy_n(kE72IconRle.data() + pos, n, out.data() + px);
            pos += n;
            px += n;
        }
    }
}

void BlendPixel(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, ColorRgb565 color,
                std::uint8_t alpha) noexcept
{
    if (alpha == 0U)
    {
        return;
    }
    const auto clip = canvas.ClipRect();
    if (x < clip.x || y < clip.y || x >= (clip.x + clip.width) || y >= (clip.y + clip.height) ||
        x < 0 || y < 0 || x >= canvas.Width() || y >= canvas.Height())
    {
        return;
    }
    auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(y));
    const auto idx = static_cast<std::size_t>(x);
    row[idx] = (alpha >= 255U)
                   ? color.raw()
                   : E72Renderer::Blend(ColorRgb565::from_raw(row[idx]), color, alpha).raw();
}

} // namespace

ColorRgb565 E72Renderer::Blend(ColorRgb565 dst, ColorRgb565 src, std::uint8_t alpha) noexcept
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
    const std::uint16_t r = static_cast<std::uint16_t>((sr * alpha + dr * inv + 127U) / 255U);
    const std::uint16_t g = static_cast<std::uint16_t>((sg * alpha + dg * inv + 127U) / 255U);
    const std::uint16_t b = static_cast<std::uint16_t>((sb * alpha + db * inv + 127U) / 255U);
    return ColorRgb565::from_raw(static_cast<std::uint16_t>((r << 11U) | (g << 5U) | b));
}

void E72Renderer::FillRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                           std::int32_t h, ColorRgb565 color) noexcept
{
    if (w <= 0 || h <= 0)
    {
        return;
    }
    canvas.FillRect({static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                     static_cast<std::uint16_t>(w), static_cast<std::uint16_t>(h)},
                    color);
}

void E72Renderer::FillRectAlpha(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                std::int32_t w, std::int32_t h, ColorRgb565 color,
                                std::uint8_t alpha) noexcept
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
    const auto clip = canvas.ClipRect();
    const std::int32_t x0 = std::max<std::int32_t>(x, clip.x);
    const std::int32_t y0 = std::max<std::int32_t>(y, clip.y);
    const std::int32_t x1 = std::min<std::int32_t>(x + w, clip.x + clip.width);
    const std::int32_t y1 = std::min<std::int32_t>(y + h, clip.y + clip.height);
    for (std::int32_t py = y0; py < y1; ++py)
    {
        auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(py));
        for (std::int32_t px = x0; px < x1; ++px)
        {
            const auto idx = static_cast<std::size_t>(px);
            row[idx] = Blend(ColorRgb565::from_raw(row[idx]), color, alpha).raw();
        }
    }
}

void E72Renderer::FillRoundRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                std::int32_t w, std::int32_t h, std::int32_t radius,
                                ColorRgb565 color, std::uint8_t alpha) noexcept
{
    for (std::int32_t row = 0; row < h; ++row)
    {
        const std::int32_t ins = CornerInset(row, h, radius);
        FillRectAlpha(canvas, x + ins, y + row, w - 2 * ins, 1, color, alpha);
    }
}

void E72Renderer::StrokeRoundRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                  std::int32_t w, std::int32_t h, std::int32_t radius,
                                  ColorRgb565 color, std::uint8_t alpha) noexcept
{
    for (std::int32_t row = 0; row < h; ++row)
    {
        const std::int32_t ins = CornerInset(row, h, radius);
        if (row == 0 || row == (h - 1))
        {
            FillRectAlpha(canvas, x + ins, y + row, w - 2 * ins, 1, color, alpha);
        }
        else
        {
            BlendPixel(canvas, x + ins, y + row, color, alpha);
            BlendPixel(canvas, x + w - 1 - ins, y + row, color, alpha);
        }
    }
}

void E72Renderer::FillRoundGradV(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                 std::int32_t w, std::int32_t h, std::int32_t radius,
                                 ColorRgb565 top, ColorRgb565 bottom, std::uint8_t alpha) noexcept
{
    const std::int32_t denom = std::max<std::int32_t>(h - 1, 1);
    for (std::int32_t row = 0; row < h; ++row)
    {
        const std::uint8_t t = static_cast<std::uint8_t>((row * 255) / denom);
        const std::int32_t ins = CornerInset(row, h, radius);
        FillRectAlpha(canvas, x + ins, y + row, w - 2 * ins, 1, Blend(top, bottom, t), alpha);
    }
}

void E72Renderer::DrawLine(Rgb565Canvas& canvas, std::int32_t x0, std::int32_t y0, std::int32_t x1,
                           std::int32_t y1, ColorRgb565 color, std::int32_t thickness) noexcept
{
    const std::int32_t dx = x1 - x0;
    const std::int32_t dy = y1 - y0;
    const std::int32_t steps =
        std::max<std::int32_t>({(dx < 0) ? -dx : dx, (dy < 0) ? -dy : dy, 1});
    for (std::int32_t i = 0; i <= steps; ++i)
    {
        FillRect(canvas, x0 + (dx * i + steps / 2) / steps, y0 + (dy * i + steps / 2) / steps,
                 thickness, thickness, color);
    }
}

void E72Renderer::DrawIcon(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot, std::int32_t x,
                           std::int32_t y, std::uint8_t alpha) noexcept
{
    const E72SpriteSlice& sl = SelectSlice(id, sizeSlot);
    if (alpha == 0U || sl.size == 0U || sl.paletteCount == 0U || sl.dataLength == 0U)
    {
        return;
    }
    std::array<std::uint8_t, kMaxIconSide * kMaxIconSide> indices{};
    DecodeSpriteIndices(sl, indices);
    for (std::int32_t row = 0; row < sl.size; ++row)
    {
        const std::size_t rowBase =
            static_cast<std::size_t>(row) * static_cast<std::size_t>(sl.size);
        for (std::int32_t col = 0; col < sl.size; ++col)
        {
            const std::uint8_t pi = indices[rowBase + static_cast<std::size_t>(col)];
            if (pi == 0U || pi > sl.paletteCount)
            {
                continue;
            }
            const E72PaletteColor& pc = kE72IconPalette[sl.paletteOffset + pi - 1U];
            BlendPixel(
                canvas, x + col, y + row, C565(pc.rgb565),
                static_cast<std::uint8_t>((static_cast<std::uint16_t>(pc.alpha) * alpha) / 255U));
        }
    }
}

void E72Renderer::DrawIconScaled(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot,
                                 std::int32_t cx, std::int32_t cy, std::uint16_t scaleQ8,
                                 std::uint8_t alpha) noexcept
{
    const E72SpriteSlice& sl = SelectSlice(id, sizeSlot);
    const std::int32_t dstSide = (static_cast<std::int32_t>(sl.size) * scaleQ8 + 128) >> 8;
    if (scaleQ8 == 0U || alpha == 0U || dstSide <= 1 || sl.paletteCount == 0U ||
        sl.dataLength == 0U)
    {
        return;
    }
    if (scaleQ8 == 256U)
    {
        DrawIcon(canvas, id, sizeSlot, cx - sl.size / 2, cy - sl.size / 2, alpha);
        return;
    }
    std::array<std::uint8_t, kMaxIconSide * kMaxIconSide> indices{};
    DecodeSpriteIndices(sl, indices);
    const std::int32_t x0 = cx - dstSide / 2;
    const std::int32_t y0 = cy - dstSide / 2;
    for (std::int32_t dy = 0; dy < dstSide; ++dy)
    {
        const std::size_t rowBase =
            static_cast<std::size_t>((dy * sl.size) / dstSide) * static_cast<std::size_t>(sl.size);
        for (std::int32_t dx = 0; dx < dstSide; ++dx)
        {
            const std::uint8_t pi =
                indices[rowBase + static_cast<std::size_t>((dx * sl.size) / dstSide)];
            if (pi == 0U || pi > sl.paletteCount)
            {
                continue;
            }
            const E72PaletteColor& pc = kE72IconPalette[sl.paletteOffset + pi - 1U];
            BlendPixel(
                canvas, x0 + dx, y0 + dy, C565(pc.rgb565),
                static_cast<std::uint8_t>((static_cast<std::uint16_t>(pc.alpha) * alpha) / 255U));
        }
    }
}

void E72Renderer::DrawIconRotated(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot,
                                  std::int32_t cx, std::int32_t cy, std::uint16_t angleDeg,
                                  std::uint8_t alpha) noexcept
{
    const E72SpriteSlice& sl = SelectSlice(id, sizeSlot);
    if (sl.size == 0U || sl.paletteCount == 0U || sl.dataLength == 0U || alpha == 0U)
    {
        return;
    }
    const std::size_t step = (static_cast<std::size_t>(angleDeg) / 10U) % 36U;
    if (step == 0U)
    {
        DrawIcon(canvas, id, sizeSlot, cx - sl.size / 2, cy - sl.size / 2, alpha);
        return;
    }
    std::array<std::uint8_t, kMaxIconSide * kMaxIconSide> indices{};
    DecodeSpriteIndices(sl, indices);
    const std::int32_t s = kSinDeg10Q8[step];
    const std::int32_t c = kSinDeg10Q8[(step + 9U) % 36U];
    const std::int32_t half = sl.size / 2;
    for (std::int32_t dy = -half; dy < (sl.size - half); ++dy)
    {
        for (std::int32_t dx = -half; dx < (sl.size - half); ++dx)
        {
            const std::int32_t sx = ((dx * c + dy * s + 128) >> 8) + half;
            const std::int32_t sy = ((-dx * s + dy * c + 128) >> 8) + half;
            if (sx < 0 || sy < 0 || sx >= sl.size || sy >= sl.size)
            {
                continue;
            }
            const std::uint8_t pi =
                indices[static_cast<std::size_t>(sy) * static_cast<std::size_t>(sl.size) +
                        static_cast<std::size_t>(sx)];
            if (pi == 0U || pi > sl.paletteCount)
            {
                continue;
            }
            const E72PaletteColor& pc = kE72IconPalette[sl.paletteOffset + pi - 1U];
            BlendPixel(
                canvas, cx + dx, cy + dy, C565(pc.rgb565),
                static_cast<std::uint8_t>((static_cast<std::uint16_t>(pc.alpha) * alpha) / 255U));
        }
    }
}

} // namespace gbx::api::graphics::e72
