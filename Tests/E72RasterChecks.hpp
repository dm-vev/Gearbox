/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   E72RasterChecks.hpp
 * Pixel-level tests of clipped E72 primitives and assets.
 */
#pragma once
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>

namespace e72_raster
{
using namespace gbx::api::graphics;
using namespace gbx::api::graphics::e72;
using R = E72Renderer;

inline void Check(bool condition, const char* what)
{
    if (!condition)
    {
        std::fprintf(stderr, "E72 raster check failed: %s\n", what);
        std::exit(1);
    }
}

inline void CheckCircle(Rgb565Canvas& canvas, int r)
{
    canvas.Clear(R::C565(0));
    R::FillRoundRect(canvas, 0, 0, 2 * r, 2 * r, r, R::C565(0xFFFF));
    int area = 0;
    for (int y = 0; y < 2 * r; ++y)
    {
        for (int x = 0; x < 2 * r; ++x)
        {
            const int dx = 2 * x + 1 - 2 * r, dy = 2 * y + 1 - 2 * r;
            const int d2 = dx * dx + dy * dy;
            const auto px = canvas.GetPixel(x, y);
            area += px.g6();
            Check(px.raw() == canvas.GetPixel(2 * r - 1 - x, 2 * r - 1 - y).raw(),
                  "circle symmetry");
            if (d2 < (2 * r - 2) * (2 * r - 2))
            {
                Check(px.raw() == 0xFFFF, "solid interior");
            }
            if (d2 > (2 * r + 2) * (2 * r + 2))
            {
                Check(px.raw() == 0, "clear exterior");
            }
        }
    }
    Check(std::abs(area * 100 - 314 * 63 * r * r) < 63 * 100 * 2 + 12 * r * r, "circle area");
    canvas.Clear(R::C565(0));
    R::StrokeRoundRect(canvas, 0, 0, 2 * r, 2 * r, r, R::C565(0xFFFF));
    // The left arc must share a covered column with every preceding row.
    int previous = r - 1;
    for (int y = 0; y < r; ++y)
    {
        int first = 0;
        while (first < r && !canvas.GetPixel(first, y).raw())
        {
            ++first;
        }
        Check(first < r && first <= previous, "monotone arc");
        for (int x = first; x <= previous; ++x)
        {
            const auto c = canvas.GetPixel(x, y).raw();
            Check(c && c == canvas.GetPixel(2 * r - 1 - x, y).raw() &&
                      c == canvas.GetPixel(x, 2 * r - 1 - y).raw(),
                  "continuous mirrored stroke");
        }
        previous = first;
    }
    Check(previous == 0 && canvas.GetPixel(r, r).raw() == 0, "hollow outline");
}

inline void CheckEmail(Rgb565Canvas& canvas)
{
    for (auto size : {E72IconSize::S16, E72IconSize::S24, E72IconSize::S32, E72IconSize::S44})
    {
        for (const auto bg : {0x39E7U, 0xFFFFU})
        {
            canvas.Clear(R::C565(bg));
            R::DrawIcon(canvas, E72IconId::Email, size, 0, 0);
            int blue = 0;
            for (int y = 0; y < 44; ++y)
            {
                for (int x = 0; x < 44; ++x)
                {
                    const auto px = canvas.GetPixel(x, y);
                    blue += px.b8() > px.r8() + 55;
                }
            }
            Check(blue >= 12 && canvas.GetPixel(0, 0).raw() == bg, "email @ on light and dark");
        }
    }
}

inline void CheckSprites(Rgb565Canvas& canvas)
{
    Check(kE72Icons[static_cast<unsigned>(E72IconId::VoicemailPill)].s22.size == 22 &&
              kE72Icons[static_cast<unsigned>(E72IconId::VoicemailPill)].s22.dataLength != 0,
          "native pill");
    for (const auto bg : {0x39E7U, 0xFFFFU})
    {
        canvas.Clear(R::C565(bg));
        R::DrawIcon(canvas, E72IconId::Calendar, E72IconSize::S44, 0, 0);
        R::DrawIconScaled(canvas, E72IconId::Calendar, E72IconSize::S44, 82, 22, 256);
        for (int y = 0; y < 44; ++y)
        {
            for (int x = 0; x < 44; ++x)
            {
                Check(canvas.GetPixel(x, y).raw() == canvas.GetPixel(x + 60, y).raw(),
                      "native icon identity");
            }
        }
        R::DrawIconScaled(canvas, E72IconId::Calendar, E72IconSize::S44, 158, 30, 192);
        Check(canvas.GetPixel(142, 14).raw() == bg && canvas.GetPixel(158, 30).raw() != bg,
              "scaled alpha");
    }
}

inline void Run(Rgb565Canvas& canvas)
{
    for (int radius : {4, 6, 14, 23, 54})
    {
        CheckCircle(canvas, radius);
    }
    canvas.Clear(R::C565(0));
    canvas.SetClipRect({5, 0, 16, 20});
    R::DrawLineAA(canvas, 0, 0, 24, 12, R::C565(0xFFFF), 358);
    Check(!canvas.GetPixel(4, 2).raw() && !canvas.GetPixel(21, 10).raw(), "AA clip");
    const auto a = canvas.GetPixel(7, 3).g6();
    Check(a > 0 && a < 63 && canvas.GetPixel(7, 4).g6() == a, "Wu fractional neighbors");
    canvas.ResetClip();
    R::DrawLineAA(canvas, 31, 50, 31, 66, R::C565(0xFFFF), 717);
    Check(canvas.GetPixel(31, 54).raw() == 0xFFFF && canvas.GetPixel(30, 54).g6() > 50 &&
              canvas.GetPixel(32, 54).g6() == canvas.GetPixel(30, 54).g6(),
          "2.8px hour hand");
    for (unsigned i = 0; i < 256; ++i)
    {
        const auto c = R::Blend(R::C565(0), R::C565(0xFFFF), static_cast<std::uint8_t>(i));
        Check(c.g6() == (63 * i + 127) / 255 && c.r5() == (31 * i + 127) / 255, "8 bit alpha");
    }
    const auto& theme = kE72Themes[0];
    gbx::api::user_interface::tree::detail::DrawSelectionCard(canvas, 0, 0, 60, 45, theme);
    constexpr R::Stops stops{0xFFFFFF, 0xF9F6FC, 0xFFFCFF, 0xF2EEF5, 0xECE8EE};
    for (int i = 0; i < 5; ++i)
    {
        Check(canvas.GetPixel(30, 2 + 10 * i).raw() == ColorRgb565::from_hex(stops[i]).raw(),
              "pearl stop");
    }
    Check(canvas.GetPixel(0, 22).raw() == theme.rim && canvas.GetPixel(1, 22).raw() == theme.inner,
          "rim");
    for (auto face : {E72FontFace::Standby16Light, E72FontFace::Date16Light})
    {
        canvas.Clear(R::C565(0));
        R::DrawText(canvas, 0, 20, "Ёжик Day 0123456789", R::C565(0xFFFF), face);
        std::array<bool, 64> seen{};
        for (int y = 0; y < 24; ++y)
        {
            for (auto c : canvas.RowPixels(y))
            {
                seen[R::C565(c).g6()] = true;
            }
        }
        Check(std::count(seen.begin(), seen.end(), true) == 16, "EN/RU nibble coverage");
    }
    // A reflected compass needle must cover the same subpixels on both sides.
    canvas.Clear(R::C565(0));
    R::DrawLineAA(canvas, 8, 2, 14, 17, R::C565(0xFFFF), 512);
    R::DrawLineAA(canvas, 32, 2, 26, 17, R::C565(0xFFFF), 512);
    for (int y = 2; y <= 17; ++y)
    {
        for (int x = 6; x <= 16; ++x)
        {
            Check(canvas.GetPixel(x, y).raw() == canvas.GetPixel(40 - x, y).raw(),
                  "needle symmetry");
        }
    }
    CheckSprites(canvas);
    CheckEmail(canvas);
    canvas.Clear(R::C565(0));
    gbx::api::user_interface::tree::detail::DrawScrollbar(canvas, theme, 311, 27, 183, 5, 12, 7);
    Check(canvas.GetPixel(314, 133).raw() != 0xFFFF && canvas.GetPixel(314, 134).g6() >= 60 &&
              canvas.GetPixel(314, 209).g6() >= 60 && !canvas.GetPixel(314, 210).raw(),
          "last list thumb ends on track");
}
} // namespace e72_raster
