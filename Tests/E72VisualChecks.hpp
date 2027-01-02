/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   E72VisualChecks.hpp
 * Deterministic shell scenes with optional RGB888 PPM export.
 */
#pragma once
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
namespace e72_visual
{
using namespace gbx::api::user_interface::tree;
using namespace gbx::apps::desktop_shell;
using gbx::api::graphics::Rgb565Canvas;
using R = gbx::api::graphics::e72::E72Renderer;
using K = UiNodeKind;
inline DesktopShell shell;
inline std::array<std::uint16_t, 320 * 240> frame{}, wallpaper{};
inline std::uint64_t now = 1000;

inline void Check(bool ok, const char* what)
{
    if (!ok)
    {
        std::fprintf(stderr, "E72 shell check failed: %s\n", what);
        std::exit(1);
    }
}

inline void Key(ShellKey key)
{
    now += 200;
    shell.HandleInput({key, '\0', true}, now);
}

inline void Render(int delta = 200)
{
    shell.Tick(now + delta);
    shell.Render(frame);
}

inline int Count(K kind)
{
    const auto& tree = shell.LastUiTree();
    int count = 0;
    for (NodeId id = 0; id < tree.NodeCount(); ++id)
    {
        count += tree.Node(id).kind == kind;
    }
    return count;
}

inline const UiNode& At(K kind, int occurrence = 0)
{
    const auto& tree = shell.LastUiTree();
    for (NodeId id = 0; id < tree.NodeCount(); ++id)
    {
        const auto& n = tree.Node(id);
        if (n.kind == kind && occurrence-- == 0)
        {
            return n;
        }
    }
    std::fprintf(stderr, "Missing node %d\n", static_cast<int>(kind));
    std::exit(1);
}

inline void Rect(K kind, int x, int y, int w, int h, int index = 0)
{
    const auto& n = At(kind, index);
    if (n.x != x || n.y != y || n.w != w || n.h != h)
    {
        std::fprintf(stderr, "Node %d[%d] at %d,%d %dx%d\n", static_cast<int>(kind), index, n.x,
                     n.y, n.w, n.h);
        std::exit(1);
    }
}

inline std::uint16_t Pixel(int x, int y)
{
    return frame[320 * y + x];
}

inline void Dump(const char* folder, const char* name,
                 const std::array<std::uint16_t, 320 * 240>& pixels = frame)
{
    if (!folder)
    {
        return;
    }
    std::array<char, 512> path{};
    const int n = std::snprintf(path.data(), path.size(), "%s/%s.ppm", folder, name);
    Check(n > 0 && n < static_cast<int>(path.size()), "dump path");
    auto* file = std::fopen(path.data(), "wb");
    Check(file != nullptr, "open PPM");
    std::fprintf(file, "P6\n320 240\n255\n");
    for (const auto word : pixels)
    {
        const auto c = R::C565(word);
        const std::array<unsigned char, 3> rgb{c.r8(), c.g8(), c.b8()};
        Check(std::fwrite(rgb.data(), 1, 3, file) == 3, "write PPM");
    }
    Check(std::fclose(file) == 0, "finish PPM");
}

// Keep classic E72 content separate from the real shell captures used for metrics.
inline void DumpClassic(const char* folder, const char* name)
{
    if (!folder)
    {
        return;
    }
    using Icon = gbx::api::graphics::e72::E72IconId;
    auto tree = shell.LastUiTree();
    const bool settings = Count(K::SettingRow) != 0;
    int row = 0;
    for (NodeId id = 0; id < tree.NodeCount(); ++id)
    {
        auto& n = tree.Node(id);
        if (n.kind == K::ListRow || n.kind == K::MenuGridItem)
        {
            struct Entry
            {
                Icon source, target;
                std::string_view label;
            };
            constexpr Entry classic[]{{Icon::Mesh, Icon::Log, "Log"},
                                      {Icon::Telegram, Icon::Internet, "Internet"},
                                      {Icon::Aichat, Icon::Store, "Store"},
                                      {Icon::Terminal, Icon::Help, "Help"}};
            for (const auto& entry : classic)
            {
                if (n.icon == entry.source)
                {
                    n.icon = entry.target;
                    n.text0 = tree.InternText(entry.label);
                }
            }
        }
        else if (n.kind == K::StandbyRow && n.icon == Icon::ChatIcon)
        {
            n.text0 = tree.InternText("Set up Chat");
        }
        else if (n.kind == K::SettingRow)
        {
            constexpr std::array labels{"Contacts to display", "Default saving memory",
                                        "Name display"};
            Check(row < 3, "settings fixture bounds");
            n.text0 = tree.InternText(labels[row]);
            n.text1 = tree.InternText(row++ == 2 ? "First name last name" : "Phone memory");
        }
        else if (settings && n.kind == K::Scrollbar)
        {
            n.i1 = 4;
        }
        else if (settings && n.kind == K::StatusHeader)
        {
            n.text0 = tree.InternText("Settings");
        }
        else if (settings && n.kind == K::SoftKeyBar)
        {
            n.text2 = tree.InternText("Back");
            n.i0 = 0;
        }
    }
    decltype(frame) pixels{};
    Rgb565Canvas canvas{pixels, 320, 240};
    UiRenderPipeline::RenderRegion(tree, canvas, {0, 0, 320, 240});
    Dump(folder, name, pixels);
}

inline void Clock(unsigned hour, unsigned minute)
{
    LiveWallClockSnapshot time{};
    time.year = 2009;
    time.month = 11;
    time.day = 27;
    time.weekday = 5;
    time.hour = static_cast<std::uint8_t>(hour);
    time.minute = static_cast<std::uint8_t>(minute);
    time.synced = true;
    shell.SetLiveWallClock(time);
}

inline void Chrome()
{
    Rect(K::StatusHeader, 0, 0, 320, 23);
    Rect(K::SoftKeyBar, 0, 216, 320, 24);
    Check(Count(K::SoftKeyBar) == 1, "single softkey bar");
    for (int y = 0; y < 23; ++y)
    {
        const auto bg = R::C565(wallpaper[320 * y + 285]);
        Check(Pixel(285, y) == R::Blend(bg, R::C565(0xFFFF), y < 21 ? 8 : 0).raw(), "status veil");
    }
    for (int y = 216; y < 240; ++y)
    {
        Check(Pixel(145, y) == wallpaper[320 * y + 145], "floating softkeys");
    }
    for (int i = 0; i < 7; ++i)
    {
        for (int dx = 0; dx < 5; ++dx)
        {
            Check(Pixel(313 + dx, 1 + i * 3) == 0xFFFF && Pixel(313 + dx, 2 + i * 3) == 0xFFFF,
                  "battery ticks");
        }
    }
    Check(Pixel(302, 8) == 0xFFFF && Pixel(301, 10) == 0xFFFF && Pixel(303, 11) != 0xFFFF,
          "vertical battery");
}

inline void Home(const char* path)
{
    shell.SetBatteryState(100, false);
    shell.SetThemeEffectsEnabled(true);
    Clock(18, 3);
    Render();
    Chrome();
    for (int i = 0; i < 7; ++i)
    {
        Check(Pixel(2, 1 + i * 3) == 0xFFFF && Pixel(6, 2 + i * 3) == 0xFFFF &&
                  Pixel(4, i * 3) != 0xFFFF,
              "signal ticks");
    }
    shell.MutableProfiles().SetProfile(gbx::apps::profiles::ProfileId::Airplane);
    Render();
    Dump(path, "Home");
    DumpClassic(path, "HomeClassic");
    Rect(K::AnalogClock, 3, 26, 58, 57);
    Rect(K::Panel, 65, 63, 254, 112);
    Rect(K::SelectionCard, 76, 24, 39, 35);
    Rect(K::VoicemailPill, 234, 196, 76, 23);
    Check(Pixel(20, 26) == 0xFFFF && Pixel(39, 30) != 0, "clock rim");
    for (int i = 0; i < 6; ++i)
    {
        Rect(K::StandbyShortcut, 76 + 39 * i, 24, 39, 35, i);
        Check(Pixel(65, 61 + 23 * i) == 0xE71C && Pixel(66, 61 + 23 * i) != 0xE71C, "dotted row");
        if (i < 5)
        {
            Rect(K::StandbyRow, 65, 62 + 23 * i, 254, 23, i);
        }
    }
    Key(ShellKey::Down);
    Render(40);
    Check(At(K::SelectionCard).y > 24 && At(K::SelectionCard).y < 62, "focus in flight");
    Render();
    Rect(K::SelectionCard, 65, 62, 254, 23);
}

inline void Menu(const char* path)
{
    Clock(18, 4);
    Key(ShellKey::Menu);
    Render(0);
    Check(At(K::MenuGridItem).scaleQ8 == 82 && !At(K::MenuGridItem).alpha, "Kastor start");
    Render(45);
    Check(At(K::MenuGridItem).scaleQ8 > 82 && At(K::MenuGridItem).scaleQ8 < 240,
          "Kastor interpolation");
    shell.Tick(now + 200);
    Check(!shell.IsAnimating() && shell.NeedsRender(now + 200), "final zoom requests paint");
    shell.Render(frame);
    Chrome();
    decltype(frame) expected{};
    Rgb565Canvas full{expected, 320, 240};
    UiRenderPipeline::RenderRegion(shell.LastUiTree(), full, {0, 0, 320, 240});
    Check(frame == expected, "settled grid matches full repaint");
    Dump(path, "Grid");
    DumpClassic(path, "GridClassic");
    Rect(K::SelectionCard, 1, 87, 78, 64);
    Check(Count(K::MenuGridItem) == 12 && At(K::MenuGridItem).scaleQ8 == 256, "settled grid");
    for (int i = 0; i < 12; ++i)
    {
        Rect(K::MenuGridItem, 80 * (i % 4), 24 + 62 * (i / 4), 80, 62, i);
    }
    for (int x = 0; x < 320; ++x)
    {
        Check(Pixel(x, 216) == wallpaper[216 * 320 + x], "label clearance");
    }
    Key(ShellKey::Menu);
    Render();
    Dump(path, "Popup");
    Rect(K::PopupMenu, 76, 55, 197, 155);
    Check(Count(K::SoftKeyBar) == 1 && Pixel(263, 72) == 0xFFFF && Pixel(263, 193) != 0xFFFF,
          "popup thumb");
    Check(shell.LastUiTree().TextOf(At(K::SoftKeyBar).text0) == "Select", "modal softkeys");
    Key(ShellKey::Back);
    Key(ShellKey::Tab);
    for (int i = 0; i < 4; ++i)
    {
        Key(ShellKey::Up);
    }
    Clock(18, 6);
    Render();
    Chrome();
    Dump(path, "List");
    DumpClassic(path, "ListClassic");
    for (int i = 0; i < 5; ++i)
    {
        Rect(K::ListRow, 2, 27 + 36 * i, 307, 36, i);
    }
    Rect(K::Scrollbar, 311, 27, 6, 183);
    Check(Pixel(314, 100) == 0xFFFF && Pixel(314, 105) != 0xFFFF, "list thumb");
}

inline void Settings(const char* path)
{
    Key(ShellKey::Tab);
    for (int i = 0; i < 9; ++i)
    {
        Key(ShellKey::Right);
    }
    Key(ShellKey::Enter);
    Clock(10, 8);
    shell.MutableProfiles().SetProfile(gbx::apps::profiles::ProfileId::Normal);
    shell.SetBatteryState(25, false);
    Render();
    Dump(path, "Settings");
    DumpClassic(path, "SettingsClassic");
    Check(Count(K::SettingRow) == 3 && !Count(K::MenuGridItem), "control panel list");
    for (int i = 0; i < 3; ++i)
    {
        Rect(K::SettingRow, 2, 27 + 61 * i, 307, 60, i);
    }
    Check(Pixel(139, 62) == 0x734E && Pixel(129, 62) != 0x734E && Pixel(305, 62) != 0x734E,
          "setting value bounds");
    Key(ShellKey::Down);
    Key(ShellKey::Enter);
    Render();
    Check(shell.E72Theme() == E72ThemeId::TopazBrown, "inline theme");
    Key(ShellKey::Down);
    Key(ShellKey::Down);
    Key(ShellKey::Enter);
    Render();
    Check(shell.IsRussian() && (At(K::SettingRow, 2).flags & kFlagSelected),
          "settings scroll and locale");
}

inline void Run(const char* path)
{
    Rgb565Canvas canvas{wallpaper, 320, 240};
    detail::DrawWallpaper(canvas, E72ThemeId::ZodiumGraphite);
    Home(path);
    Menu(path);
    Settings(path);
}
} // namespace e72_visual
