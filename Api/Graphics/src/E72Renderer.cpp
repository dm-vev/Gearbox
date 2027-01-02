/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   E72Renderer.cpp
 * Implementation of themed UI cards, chrome, dividers, and icon rendering.
 */
#define GBX_DEFINE_E72_ICONS
#include "gbx/Api/Graphics/E72Renderer.hpp"
#undef GBX_DEFINE_E72_ICONS
#include <algorithm>
#include <array>
#include <cstdlib>
namespace gbx::api::graphics::e72
{
namespace
{
constexpr std::int32_t kMaxIconSide = 44;
using IconIndices = std::array<std::uint8_t, kMaxIconSide * kMaxIconSide>;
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
    const E72SpriteSlice& primary = (sizeSlot == E72IconSize::S44)   ? rec.s44
                                    : (sizeSlot == E72IconSize::S32) ? rec.s32
                                    : (sizeSlot == E72IconSize::S24) ? rec.s24
                                    : (sizeSlot == E72IconSize::S22) ? rec.s22
                                                                     : rec.s16;
    const E72SpriteSlice& fallback = (sizeSlot == E72IconSize::S32) ? rec.s16 : rec.s32;
    return (primary.dataLength > 0U) ? primary : fallback;
}
void DecodeSpriteIndices(const E72SpriteSlice& sl, IconIndices& out) noexcept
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

struct ClipRect
{
    std::int32_t x0, y0, x1, y1;
};

[[nodiscard]] ClipRect ClipToCanvas(const Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                    std::int32_t w, std::int32_t h) noexcept
{
    const auto clip = canvas.ClipRect();
    return {std::max(x, clip.left()), std::max(y, clip.top()), std::min(x + w, clip.right()),
            std::min(y + h, clip.bottom())};
}

struct Sprite
{
    const E72SpriteSlice& slice;
    IconIndices pixels{};
    [[nodiscard]] E72PaletteColor Sample(int x, int y) const noexcept
    {
        if (x < 0 || y < 0 || x >= slice.size || y >= slice.size)
        {
            return {};
        }
        const auto index =
            pixels[static_cast<std::size_t>(y) * slice.size + static_cast<std::size_t>(x)];
        return index == 0 || index > slice.paletteCount
                   ? E72PaletteColor{}
                   : kE72IconPalette[slice.paletteOffset + index - 1U];
    }

    // Weight colors by coverage before interpolation. Fully transparent texels have no hue.
    [[nodiscard]] E72PaletteColor Filter(int u, int v) const noexcept
    {
        const int x = u >> 16, y = v >> 16;
        const unsigned fx = (u >> 8) & 255U, fy = (v >> 8) & 255U;
        unsigned a = 0, r = 0, g = 0, b = 0;
        for (int j = 0; j < 2; ++j)
        {
            for (int i = 0; i < 2; ++i)
            {
                const auto pc = Sample(x + i, y + j);
                const auto weight = pc.alpha * (i ? fx : 256U - fx) * (j ? fy : 256U - fy);
                const auto c = E72Renderer::C565(pc.rgb565);
                a += weight;
                r += weight * c.r5();
                g += weight * c.g6();
                b += weight * c.b5();
            }
        }
        if (!a)
        {
            return {};
        }
        const auto channel = [a](unsigned value)
        { return static_cast<std::uint8_t>((value + a / 2) / a); };
        return {ColorRgb565::from_rgb565_components(channel(r), channel(g), channel(b)).raw(),
                static_cast<std::uint8_t>((a + 32768) >> 16)};
    }
};
} // namespace

ColorRgb565 E72Renderer::Blend(ColorRgb565 dst, ColorRgb565 src, std::uint8_t alpha) noexcept
{
    const auto mix = [alpha](unsigned a, unsigned b)
    { return static_cast<std::uint8_t>((a * (255U - alpha) + b * alpha + 127U) / 255U); };
    return ColorRgb565::from_rgb565_components(mix(dst.r5(), src.r5()), mix(dst.g6(), src.g6()),
                                               mix(dst.b5(), src.b5()));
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
    const ClipRect r = ClipToCanvas(canvas, x, y, w, h);
    if (r.x0 >= r.x1 || r.y0 >= r.y1)
    {
        return;
    }
    // Exact per-channel /255 rounding, amortized over large translucent surfaces.
    if ((r.x1 - r.x0) * (r.y1 - r.y0) >= 512)
    {
        std::uint16_t red[32], green[64], blue[32];
        const auto mix = [alpha](unsigned a, unsigned b)
        { return (a * (255U - alpha) + b * alpha + 127U) / 255U; };
        for (unsigned i = 0; i < 64; ++i)
        {
            green[i] = static_cast<std::uint16_t>(mix(i, color.g6()) << 5);
            if (i < 32)
            {
                red[i] = static_cast<std::uint16_t>(mix(i, color.r5()) << 11);
                blue[i] = static_cast<std::uint16_t>(mix(i, color.b5()));
            }
        }
        for (int py = r.y0; py < r.y1; ++py)
        {
            auto* row = canvas.MutableRowPixels(static_cast<std::uint16_t>(py)).data();
            for (int px = r.x0; px < r.x1; ++px)
            {
                const auto v = row[px];
                row[px] = static_cast<std::uint16_t>(red[v >> 11] | green[(v >> 5) & 63U] |
                                                     blue[v & 31U]);
            }
        }
        return;
    }
    for (std::int32_t py = r.y0; py < r.y1; ++py)
    {
        auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(py));
        for (std::int32_t px = r.x0; px < r.x1; ++px)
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
    Rounded(canvas, x, y, w, h, radius, alpha, false, [color](int) { return color; });
}

void E72Renderer::StrokeRoundRect(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                  std::int32_t w, std::int32_t h, std::int32_t radius,
                                  ColorRgb565 color, std::uint8_t alpha) noexcept
{
    Rounded(canvas, x, y, w, h, radius, alpha, true, [color](int) { return color; });
}

void E72Renderer::FillRoundGradV(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                 std::int32_t w, std::int32_t h, std::int32_t radius,
                                 ColorRgb565 top, ColorRgb565 bottom, std::uint8_t alpha) noexcept
{
    Rounded(canvas, x, y, w, h, radius, alpha, false,
            [=](int row) {
                return Blend(top, bottom,
                             static_cast<std::uint8_t>(row * 255 / std::max<int>(1, h - 1)));
            });
}

void E72Renderer::FillSheen(Rgb565Canvas& canvas, int x, int y, int w, int h, int radius,
                            const Stops& stops, std::uint8_t alpha) noexcept
{
    Rounded(canvas, x, y, w, h, radius, alpha, false,
            [&](int row)
            {
                const int den = std::max(h - 1, 1), i = std::min(3, row * 4 / den),
                          t = row * 4 - i * den;
                const auto channel = [&](int shift)
                {
                    const int a = (stops[i] >> shift) & 255U, b = (stops[i + 1] >> shift) & 255U;
                    return static_cast<std::uint8_t>((a * (den - t) + b * t + den / 2) / den);
                };
                return ColorRgb565::from_rgb888(channel(16), channel(8), channel(0));
            });
}

void E72Renderer::DrawLine(Rgb565Canvas& canvas, std::int32_t x0, std::int32_t y0, std::int32_t x1,
                           std::int32_t y1, ColorRgb565 color, std::int32_t thickness) noexcept
{
    DrawLineAA(canvas, x0, y0, x1, y1, color, std::clamp<int>(thickness, 0, 320) * 256);
}

void E72Renderer::DrawLineAA(Rgb565Canvas& canvas, int x0, int y0, int x1, int y1,
                             ColorRgb565 color, int widthQ8) noexcept
{
    if (widthQ8 <= 0)
    {
        return;
    }
    const bool steep = std::abs(y1 - y0) > std::abs(x1 - x0);
    if (steep)
    {
        std::swap(x0, y0);
        std::swap(x1, y1);
    }
    if (x1 < x0)
    {
        std::swap(x0, x1);
        std::swap(y0, y1);
    }
    const auto clip = canvas.ClipRect();
    const int first = std::max<int>(x0, steep ? clip.y : clip.x);
    const int last = std::min(x1, (steep ? clip.y + clip.height : clip.x + clip.width) - 1);
    const int dx = std::max(1, x1 - x0);
    const int slope = static_cast<int>((static_cast<std::int64_t>(y1 - y0) * 65536) / dx);
    // Round the magnitude before restoring direction to preserve mirrored coverage.
    const int rise = (std::abs(slope) + 128) >> 8;
    const int half = (std::min(widthQ8, 81920) * Isqrt(65536 + rise * rise) + 256) / 512;
    // Wu coverage of the two boundaries of a strip perpendicular to the line.
    for (int x = first; x <= last; ++x)
    {
        const auto step = (x - x0) * static_cast<std::int64_t>(std::abs(slope));
        const int offset = static_cast<int>((step + 128) >> 8);
        const int mid = y0 * 256 + (slope < 0 ? -offset : offset);
        for (int y = (mid - half + 128) >> 8; y <= (mid + half + 128) >> 8; ++y)
        {
            const int extent =
                std::min(mid + half, y * 256 + 128) - std::max(mid - half, y * 256 - 128);
            const auto a = static_cast<std::uint8_t>((extent * 255 + 128) >> 8);
            FillRectAlpha(canvas, steep ? y : x, steep ? x : y, 1, 1, color, a);
        }
    }
}

void E72Renderer::DrawIcon(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot, std::int32_t x,
                           std::int32_t y, std::uint8_t alpha) noexcept
{
    const int half = SelectSlice(id, sizeSlot).size / 2;
    DrawIconRotated(canvas, id, sizeSlot, x + half, y + half, 0, alpha);
}

void E72Renderer::DrawIconScaled(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot,
                                 std::int32_t cx, std::int32_t cy, std::uint16_t scaleQ8,
                                 std::uint8_t alpha) noexcept
{
    DrawIconRotated(canvas, id, sizeSlot, cx, cy, 0, alpha, scaleQ8);
}

void E72Renderer::DrawIconRotated(Rgb565Canvas& canvas, E72IconId id, E72IconSize sizeSlot,
                                  std::int32_t cx, std::int32_t cy, std::uint16_t angleDeg,
                                  std::uint8_t alpha, std::uint16_t scaleQ8) noexcept
{
    const auto& sl = SelectSlice(id, sizeSlot);
    const int side = (sl.size * scaleQ8 + 128) >> 8;
    if (!alpha || !side || !sl.dataLength)
    {
        return;
    }
    const int x = cx - side / 2, y = cy - side / 2;
    const auto clip = ClipToCanvas(canvas, x, y, side, side);
    if (clip.x0 >= clip.x1 || clip.y0 >= clip.y1)
    {
        return;
    }
    Sprite sprite{sl};
    DecodeSpriteIndices(sl, sprite.pixels);
    const unsigned step = angleDeg / 10U % 36U;
    const int du = (kSinDeg10Q8[(step + 9) % 36] * 256 * sl.size) / side;
    const int dv = (kSinDeg10Q8[step] * 256 * sl.size) / side;
    const int origin = (sl.size - 1) * 32768;
    const int dx = 2 * (clip.x0 - x) + 1 - side;
    for (int py = clip.y0; py < clip.y1; ++py)
    {
        auto row = canvas.MutableRowPixels(static_cast<std::uint16_t>(py));
        const int dy = 2 * (py - y) + 1 - side;
        int u = origin + (dx * du + dy * dv) / 2, v = origin + (dy * du - dx * dv) / 2;
        for (int px = clip.x0; px < clip.x1; ++px, u += du, v -= dv)
        {
            const auto pc =
                step == 0 && side == sl.size ? sprite.Sample(px - x, py - y) : sprite.Filter(u, v);
            if (!pc.alpha)
            {
                continue;
            }
            const auto a = static_cast<std::uint8_t>((pc.alpha * alpha + 127) / 255);
            auto& dst = row[static_cast<std::size_t>(px)];
            dst = a == 255 ? pc.rgb565 : Blend(C565(dst), C565(pc.rgb565), a).raw();
        }
    }
}
} // namespace gbx::api::graphics::e72
