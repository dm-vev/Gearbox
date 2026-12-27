/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellArcadeGfx.hpp
 * Live arcade and dungeon viewport painters.
 */
#pragma once

#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellEmulatorGfx.hpp"
#include "gbx/Applications/NativeGames/ArcadeGameEngine.hpp"
#include "gbx/Applications/Roguelike/DungeonEngine.hpp"

#include <algorithm>
#include <array>

namespace gbx::apps::desktop_shell::views::arcade_gfx
{
using namespace emu_gfx;
using api::graphics::Rectangle;
using native_games::ArcadeGameEngine;
using native_games::PlayState;
using roguelike::DungeonEngine;

inline void Glow(Cv& c, int x, int y, int radius, u16 color, int strength) noexcept
{
    const auto area = c.ClipRect().intersection(
        Rectangle::from_ltrb(x - radius, y - radius, x + radius + 1, y + radius + 1));
    const int rr = radius * radius;
    for (int j = area.top(); j < area.bottom(); ++j)
    {
        auto row = c.MutableRowPixels(u16(j));
        for (int i = area.left(); i < area.right(); ++i)
        {
            const int d = rr - (i - x) * (i - x) - (j - y) * (j - y);
            if (d > 0)
            {
                auto& px = row[std::size_t(i)];
                const auto alpha = u8(strength * d * d / (rr * rr));
                px = E72Renderer::Blend(E72Renderer::C565(px), E72Renderer::C565(color), alpha)
                         .raw();
            }
        }
    }
}

inline void DrawEyes(Cv& c, int x, int y, const ArcadeGameEngine& g) noexcept
{
    // The engine exposes the last completed move through the head and neck, including wraps.
    const auto head = g.SnakeHead(), neck = g.SnakeSegment(1U);
    const int mx = g.SnakeLength() > 1U ? head.x - neck.x : 1;
    const int my = g.SnakeLength() > 1U ? head.y - neck.y : 0;
    const int dx = mx > 1 ? -1 : (mx < -1 ? 1 : mx);
    const int dy = my > 1 ? -1 : (my < -1 ? 1 : my);
    for (int side : {-1, 1})
    {
        const int ex = x + 3 * dx + side * 3 * dy;
        const int ey = y + dy + side * 2 * dx;
        Box(c, ex - 1, ey - 1, 3, 3, 0xFFFFU);
        Box(c, ex + dx - (dx > 0), ey + dy - (dy > 0), 2, 2, 0x0022U);
    }
}

inline void DrawSnake(Cv& c, const ArcadeGameEngine& g, const Rectangle& field) noexcept
{
    const int cw = field.width / ArcadeGameEngine::kGridWidth;
    const auto cy = [field](int row) noexcept
    { return field.y + (2 * row + 1) * field.height / (2 * ArcadeGameEngine::kGridHeight); };
    const auto food = g.FoodPosition();
    const int ax = field.x + food.x * cw + cw / 2, ay = cy(food.y);
    Rnd(c, ax - 5, ay - 2, 11, 7, 3, 0x0001U, 172U);
    Grd(c, ax - 5, ay - 3, 10, 7, 3, 0xFC0DU, 0x9005U);
    Rnd(c, ax - 4, ay - 2, 7, 5, 2, 0xF808U, 164U);
    Box(c, ax - 3, ay - 2, 2, 1, 0xFFFFU);
    Box(c, ax - 4, ay - 1, 1, 1, 0xFE59U);
    Box(c, ax, ay - 5, 1, 3, 0xA303U);
    Box(c, ax + 2, ay - 5, 3, 1, 0xA7EDU);
    Box(c, ax + 1, ay - 4, 3, 1, 0x05E9U);
    for (std::size_t i = g.SnakeLength(); i > 0U; --i)
    {
        const auto p = g.SnakeSegment(i - 1U);
        const int sx = field.x + p.x * cw, sy = cy(p.y);
        Rnd(c, sx, sy - 4, cw, 9, 3, 0x0125U);
        Grd(c, sx + 1, sy - 3, cw - 2, 7, 3, i == 1U ? 0xBFE9U : 0x47F1U, 0x0409U);
        Box(c, sx + 3, sy - 3, cw - 6, 1, 0xE7FFU, 170U);
        if (i == 1U)
        {
            DrawEyes(c, sx + cw / 2, sy, g);
        }
    }
}

inline void DrawBreakout(Cv& c, const ArcadeGameEngine& g, const Rectangle& field) noexcept
{
    constexpr int cols = ArcadeGameEngine::kGridWidth, rows = ArcadeGameEngine::kGridHeight;
    // At one pixel per cell the engine exposes the live brick mask and paddle span.
    std::array<u16, cols * rows> cells{};
    if (!g.DrawToBuffer(cells, cols, rows).is_ok())
    {
        return;
    }
    const int cw = field.width / cols;
    const u16 background = cells[g.BallX() == 0 ? 1 : 0];
    if (g.BallX() >= 0 && g.BallX() < cols && g.BallY() >= 0 && g.BallY() < rows)
    {
        cells[g.BallY() * cols + g.BallX()] = background;
    }
    for (std::size_t i = 0; i < ArcadeGameEngine::kBrickCount; ++i)
    {
        const auto r = i / ArcadeGameEngine::kBrickCols;
        const int col = int(i % ArcadeGameEngine::kBrickCols) * 2;
        if (cells[(r + 1) * cols + col] == background)
        {
            continue;
        }
        const int x = field.x + col * cw + 1, y = field.y + (int(r) + 1) * field.height / rows;
        const int w = 2 * cw - 2, h = field.height / rows - 1;
        Box(c, x, y + 1, w, h, 0x0021U);
        Grd(c, x, y, w, h, 1, app_seeds::kBrickTop[r], app_seeds::kBrickBot[r]);
        Box(c, x + 1, y, w - 2, 1, 0xFFFFU, 192U);
        Box(c, x + 1, y + 1, w - 2, 2, 0xFFFFU, 42U);
    }
    const int px = field.x + g.PaddleX() * cw, py = field.bottom() - 9;
    int width = 0;
    for (int i = g.PaddleX(); i >= 0 && i < cols && cells[(rows - 1) * cols + i] != background; ++i)
    {
        width += cw;
    }
    Grd(c, px, py, width, 9, 4, 0xF7FFU, 0x02D7U);
    Grd(c, px + 8, py, width - 16, 9, 1, 0xFFFFU, 0x5B30U);
    Box(c, px + 4, py + 1, width - 8, 1, 0xFFFFU);
    for (int i = -4; i <= 4; i += 4)
    {
        Box(c, px + width / 2 + i, py + 3, 1, 4, 0x21C9U, 134U);
        Box(c, px + width / 2 + i + 1, py + 3, 1, 4, 0xFFFFU, 176U);
    }
    const int bx = field.x + g.BallX() * cw + cw / 2;
    const int by = field.y + (2 * g.BallY() + 1) * field.height / (2 * rows);
    Glow(c, bx, by, 14, 0x361FU, 140);
    Grd(c, bx - 4, by - 4, 9, 9, 4, 0xFFFFU, 0x471FU);
    Rnd(c, bx - 3, by - 3, 6, 6, 3, 0xFFFFU);
}

inline void DrawArcadeViewport(const void* ctx, Cv& c, std::int32_t x, std::int32_t y,
                               std::int32_t w, std::int32_t h) noexcept
{
    const auto* g = static_cast<const ArcadeGameEngine*>(ctx);
    if (!g || w < 220 || h < 135)
    {
        return;
    }
    const int cw = (w - 20) / ArcadeGameEngine::kGridWidth;
    const int width = cw * ArcadeGameEngine::kGridWidth;
    const int left = x + (w - width) / 2, top = y + 7;
    const auto field = Rectangle::from_ltrb(left, top, left + width, y + h - 8);
    DrawBezel(c, left, top, width, field.height);
    const auto clip = c.ClipRect();
    c.SetClipRect(clip.intersection(field));
    Grd(c, left, top, width, field.height, 0, 0x0863U, 0x1107U);
    for (int i = 1; i < ArcadeGameEngine::kGridWidth; ++i)
    {
        Box(c, left + i * cw, top, 1, field.height, 0x8DDFU, 18U);
    }
    for (int i = 1; i < ArcadeGameEngine::kGridHeight; ++i)
    {
        Box(c, left, top + i * field.height / ArcadeGameEngine::kGridHeight, width, 1, 0x8DDFU,
            18U);
    }
    if (g->Mode() == native_games::ArcadeMode::Snake)
    {
        DrawSnake(c, *g, field);
    }
    else
    {
        DrawBreakout(c, *g, field);
    }
    const auto state = g->State();
    if (state == PlayState::Paused || state == PlayState::GameOver || state == PlayState::Won)
    {
        const int cx = field.center().x, cy = field.center().y;
        const bool won = state == PlayState::Won;
        const auto title = won ? "YOU WIN" : (state == PlayState::Paused ? "PAUSED" : "GAME OVER");
        const u16 accent = won ? 0x87F2U : (state == PlayState::Paused ? 0x867FU : 0xFBAEU);
        Rnd(c, cx - 72, cy - 23, 144, 50, 6, 0x0000U, 120U);
        Rnd(c, cx - 72, cy - 25, 144, 50, 6, 0x08A5U, 226U);
        E72Renderer::StrokeRoundRect(c, cx - 72, cy - 25, 144, 50, 6, E72Renderer::C565(accent));
        Txt(c, cx, cy - 21, 21, title, accent, 136);
        Txt(c, cx, cy, 19, "Enter: Restart", 0xFFFFU, 136);
    }
    c.SetClipRect(clip);
}

inline void DrawTile(Cv& c, int x, int y, char tile, bool light, bool ledge) noexcept
{
    if (tile == '#')
    {
        Grd(c, x, y, 14, 12, 1, 0x8411U, light ? 0x52ADU : 0x424BU);
        Box(c, x + 1, y, 12, 1, 0xB575U);
        Box(c, x, y + 1, 1, 9, 0x94B2U);
        Box(c, x + 1, y + 10, 12, 1, 0x3149U);
        if (ledge)
        {
            Box(c, x, y + 10, 14, 3, 0x18C5U);
            Box(c, x + 1, y + 10, 12, 1, 0x318AU);
        }
        return;
    }
    if (tile == ' ')
    {
        Box(c, x + 7, y + 6, 1, 1, 0x1905U);
        return;
    }
    Box(c, x, y, 15, 13, light ? 0x2947U : 0x2126U);
    if (tile == '.')
    {
        Box(c, x + 7, y + 6, 2, 2, 0x52ABU);
    }
}

inline void DrawEntity(Cv& c, int x, int y, char tile) noexcept
{
    if (tile == '+')
    {
        Box(c, x - 1, y - 5, 3, 4, 0xFFFFU);
        Box(c, x - 2, y - 5, 5, 1, 0xFE68U);
        Grd(c, x - 4, y - 2, 9, 8, 3, 0xFF3FU, 0xB813U);
        Rnd(c, x - 3, y, 7, 5, 2, 0xF892U);
        Box(c, x - 1, y + 2, 3, 1, 0xFFFFU);
        Box(c, x, y + 1, 1, 3, 0xFFFFU);
        return;
    }
    const u16 color = tile == '@'   ? 0xFFFFU
                      : tile == '$' ? 0xFF06U
                      : tile == '>' ? 0x5FFFU
                                    : 0xA7EDU;
    Rnd(c, x - 6, y - 6, 13, 13, 5, color, 40U);
    Txt(c, x, y - 6, 13, {&tile, 1U}, 0x0001U, 15, 1);
    Txt(c, x, y - 7, 13, {&tile, 1U}, color, 15, 1);
}

inline void DrawRoguelikeViewport(const void* ctx, Cv& c, std::int32_t x, std::int32_t y,
                                  std::int32_t w, std::int32_t h) noexcept
{
    const auto* d = static_cast<const DungeonEngine*>(ctx);
    constexpr int mw = DungeonEngine::kMapWidth, mh = DungeonEngine::kMapHeight;
    std::array<char, DungeonEngine::kMapCells> map{};
    if (!d || w < 35 || h < 28 || !d->RenderAscii(map, mw).is_ok())
    {
        return;
    }
    const auto field = Rectangle::from_ltrb(x + 10, y + 7, x + w - 10, y + h - 8);
    DrawBezel(c, field.x, field.y, field.width, field.height);
    const auto clip = c.ClipRect();
    c.SetClipRect(clip.intersection(field));
    Box(c, field.x, field.y, field.width, field.height, 0x0862U);
    constexpr int tw = 15, th = 13;
    const int cols = std::min(mw, field.width / tw), rows = std::min(mh, field.height / th);
    const int sx = std::clamp(d->PlayerX() - cols / 2, 0, mw - cols);
    const int sy = std::clamp(d->PlayerY() - rows / 2, 0, mh - rows);
    const int ox = field.x + (field.width - cols * tw) / 2 - sx * tw;
    const int oy = field.y + (field.height - rows * th) / 2 - sy * th;
    for (int row = sy; row < sy + rows; ++row)
    {
        for (int col = sx; col < sx + cols; ++col)
        {
            const auto idx = row * mw + col;
            const char below = row + 1 < mh ? map[idx + mw] : ' ';
            const int tx = ox + col * tw, ty = oy + row * th;
            DrawTile(c, tx, ty, map[idx], (row + col) % 2, below != '#' && below != ' ');
            if (map[idx] != ' ' && !d->IsVisible(u8(col), u8(row)))
            {
                Box(c, tx, ty, tw, th, 0x0862U, 120U);
            }
        }
    }
    Glow(c, ox + d->PlayerX() * tw + tw / 2, oy + d->PlayerY() * th + th / 2, 38, 0xFDA5U, 96);
    if (d->IsExplored(d->StairsX(), d->StairsY()))
    {
        Glow(c, ox + d->StairsX() * tw + tw / 2, oy + d->StairsY() * th + th / 2, 22, 0x17FFU, 88);
    }
    for (int row = sy; row < sy + rows; ++row)
    {
        for (int col = sx; col < sx + cols; ++col)
        {
            const char tile = map[row * mw + col];
            if (tile != ' ' && tile != '#' && tile != '.')
            {
                DrawEntity(c, ox + col * tw + tw / 2, oy + row * th + th / 2, tile);
            }
        }
    }
    c.SetClipRect(clip);
}
} // namespace gbx::apps::desktop_shell::views::arcade_gfx
