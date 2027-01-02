/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellEmulatorGfx.hpp
 * Retro bezel, speaker-grille chrome, and compact canvas helpers for emulators.
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Api/Graphics/E72Renderer.hpp"

namespace gbx::apps::desktop_shell::views::emu_gfx
{

using Cv = api::graphics::Rgb565Canvas;
using api::graphics::e72::E72FontFace;
using api::graphics::e72::E72Renderer;
using api::graphics::e72::E72TextAlign;
using u8 = std::uint8_t;
using u16 = std::uint16_t;

inline void Box(Cv& c, int x, int y, int w, int h, u16 k, u8 a = 255U) noexcept
{
    E72Renderer::FillRectAlpha(c, x, y, w, h, E72Renderer::C565(k), a);
}

inline void Rnd(Cv& c, int x, int y, int w, int h, int r, u16 k, u8 a = 255U) noexcept
{
    E72Renderer::FillRoundRect(c, x, y, w, h, r, E72Renderer::C565(k), a);
}

inline void Grd(Cv& c, int x, int y, int w, int h, int r, u16 t, u16 b) noexcept
{
    E72Renderer::FillRoundGradV(c, x, y, w, h, r, E72Renderer::C565(t), E72Renderer::C565(b));
}

inline void Txt(Cv& c, int x, int y, int h, std::string_view s, u16 k, int mw, int fm = 0) noexcept
{
    E72Renderer::DrawTextVertCentered(c, x, y, h, s, E72Renderer::C565(k),
                                      fm ? E72FontFace::Mono14 : E72FontFace::Time14, mw,
                                      fm == 2 ? E72TextAlign::Start : E72TextAlign::Center);
}

inline void DrawBezel(Cv& c, int x, int y, int w, int h) noexcept
{
    Rnd(c, x - 7, y - 7, w + 14, h + 15, 6, 0x18E4U);
    Grd(c, x - 6, y - 6, w + 12, h + 12, 5, 0xF7DFU, 0x738FU);
    Grd(c, x - 5, y - 5, w + 10, h + 10, 4, 0xAD76U, 0x52ABU);
    Grd(c, x - 3, y - 3, w + 6, h + 6, 3, 0x1082U, 0xE73DU);
    Box(c, x - 1, y - 1, w + 2, h + 2, 0x10A2U);
}

inline void DrawChrome(Cv& c, int x, int y, int w, int h, std::string_view rom, bool paused,
                       std::string_view sound) noexcept
{
    const int my = y + h / 2 - 2;
    for (int s = 0; s < 12; ++s)
    {
        const int cx = s < 6 ? x + 37 : x + w - 37, j = (s % 6) - 3 + (s % 6 >= 3 ? 1 : 0);
        const int gw = 25 - 4 * (j < 0 ? -j : j), gy = my + (j < 0 ? -13 : 13) + j * 5;
        Box(c, cx - gw / 2, gy, gw, 1, 0x2125U), Box(c, cx - gw / 2, gy + 1, gw, 1, 0xAD55U);
    }
    Txt(c, x + 37, my - 7, 16, paused ? "Paused" : "P Pause", 0xFFFFU, 62);
    if (!sound.empty())
    {
        Txt(c, x + 37, my + 40, 15, "S Save", 0xFFFFU, 62);
        Txt(c, x + w - 37, my + 40, 15, "L Load", 0xFFFFU, 62);
    }
    Txt(c, x + w - 37, my - 7, 16, sound, 0xFFFFU, 59);
    Txt(c, x + w / 2, y + h - 16, 15, rom, 0xFFFFU, 180);
}

} // namespace gbx::apps::desktop_shell::views::emu_gfx
