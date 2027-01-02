/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Visual Byte-Diff Harness
 * Module: GbxTests
 * File:   TestE72MediaClockDiff.cpp
 *
 * Deterministic 320x240 RGB888 PPM dumper for Nokia E72 Media Player,
 * Equaliser, Clock, Calculator, and Converter 1:1 byte-diff verification.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "gbx/Api/Graphics/E72Renderer.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

namespace
{

using gbx::api::graphics::e72::E72Renderer;
using gbx::api::graphics::e72::E72ThemeId;
using gbx::apps::desktop_shell::ActiveAppId;
using gbx::apps::desktop_shell::DesktopShell;
using gbx::apps::desktop_shell::LiveWallClockSnapshot;
using gbx::apps::desktop_shell::ShellKey;
using gbx::apps::launcher::Locale;

DesktopShell g_shell{};
std::array<std::uint16_t, DesktopShell::kFramebufferPixels> g_frame{};
std::uint64_t g_nowMs = 10000ULL;

void SetClock(std::uint8_t hour, std::uint8_t minute, std::int16_t tzMin = 0) noexcept
{
    LiveWallClockSnapshot clk{};
    clk.year = 2009U;
    clk.month = 11U;
    clk.day = 27U;
    clk.weekday = 5U;
    clk.hour = hour;
    clk.minute = minute;
    clk.second = 0U;
    clk.tzOffsetMinutes = tzMin;
    clk.synced = true;
    g_shell.SetLiveWallClock(clk);
}

void Press(ShellKey key, char ascii = '\0') noexcept
{
    g_nowMs += 80ULL;
    g_shell.HandleInput({key, ascii, true}, g_nowMs);
}

void DumpPpm(const char* outDir, const char* name) noexcept
{
    g_shell.Tick(g_nowMs + 16ULL);
    g_frame.fill(0U);
    g_shell.Render(g_frame);
    std::array<char, 512U> path{};
    const int n = std::snprintf(path.data(), path.size(), "%s/%s.ppm", outDir, name);
    if (n <= 0 || n >= static_cast<int>(path.size()))
    {
        std::exit(1);
    }
    std::FILE* fp = std::fopen(path.data(), "wb");
    if (fp == nullptr)
    {
        std::fprintf(stderr, "Failed to open %s\n", path.data());
        std::exit(1);
    }
    std::fprintf(fp, "P6\n320 240\n255\n");
    for (const std::uint16_t px : g_frame)
    {
        const auto c = E72Renderer::C565(px);
        const std::array<unsigned char, 3U> rgb{c.r8(), c.g8(), c.b8()};
        if (std::fwrite(rgb.data(), 1U, 3U, fp) != 3U)
        {
            std::exit(1);
        }
    }
    if (std::fclose(fp) != 0)
    {
        std::exit(1);
    }
}

void DumpMediaScreens(const char* outDir) noexcept
{
    g_shell.ReturnHome();
    g_shell.SetE72Theme(E72ThemeId::ZodiumGraphite);
    g_shell.SetLocale(Locale::English);
    g_shell.SetBatteryState(100U, false);
    SetClock(10U, 19U, 0);
    g_shell.OpenApp(ActiveAppId::MediaPlayer, g_nowMs);
    DumpPpm(outDir, "MusicLibrary");
    Press(ShellKey::Tab);
    DumpPpm(outDir, "MusicNowPlaying");
    SetClock(10U, 20U, 0);
    Press(ShellKey::Tab);
    DumpPpm(outDir, "MusicEQ");
}

void DumpClockCalcScreens(const char* outDir) noexcept
{
    g_shell.ReturnHome();
    SetClock(10U, 38U, 0);
    g_shell.OpenApp(ActiveAppId::Clock, g_nowMs);
    DumpPpm(outDir, "Clock");

    g_shell.ReturnHome();
    SetClock(10U, 36U, 0);
    g_shell.OpenApp(ActiveAppId::Calculator, g_nowMs);
    DumpPpm(outDir, "Calculator");

    Press(ShellKey::Tab); // Tape
    Press(ShellKey::Tab); // Converter
    DumpPpm(outDir, "Converter");
}

} // namespace

int main(int argc, char** argv)
{
    const char* outDir = (argc >= 2) ? argv[1] : "/tmp/e72_diff_media/after";
    DumpMediaScreens(outDir);
    DumpClockCalcScreens(outDir);
    std::fprintf(stdout, "Dumped 6 E72 Media/Clock/Calc PPMs to %s\n", outDir);
    return 0;
}
