/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellDemoRoms.hpp
 *
 * Embedded minimal demo ROM byte arrays for built-in emulator smoke launch.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace gbx::apps::desktop_shell::views::demo_roms
{

inline constexpr std::array<std::uint8_t, 38U> kChip8DemoRom{{
    0x60U, 0x08U, 0x61U, 0x06U, 0x62U, 0x02U, 0x63U, 0x01U, 0xA2U, 0x20U, 0x00U, 0xE0U, 0xD0U,
    0x16U, 0x80U, 0x24U, 0x30U, 0x38U, 0x12U, 0x16U, 0x60U, 0x04U, 0x81U, 0x34U, 0x31U, 0x18U,
    0x12U, 0x1EU, 0x61U, 0x04U, 0x12U, 0x0AU, 0x3CU, 0x7EU, 0xDBU, 0xFFU, 0x66U, 0x3CU,
}};

constexpr std::array<std::uint8_t, 0x0134U> MakeGameBoyDemoRom() noexcept
{
    std::array<std::uint8_t, 0x0134U> rom{};
    constexpr std::array<std::uint8_t, 51U> kCode{{
        0x21U, 0x10U, 0x80U, 0x06U, 0x08U, 0x3EU, 0xAAU, 0x22U, 0x3EU, 0xCCU, 0x22U, 0x05U, 0x20U,
        0xF7U, 0x06U, 0x08U, 0x3EU, 0xF0U, 0x22U, 0x3EU, 0x0FU, 0x22U, 0x05U, 0x20U, 0xF7U, 0x21U,
        0x00U, 0x98U, 0x0EU, 0x04U, 0x06U, 0x80U, 0x3EU, 0x01U, 0x22U, 0x3EU, 0x02U, 0x22U, 0x05U,
        0x20U, 0xF7U, 0x0DU, 0x20U, 0xF2U, 0xF0U, 0x43U, 0x3CU, 0xE0U, 0x43U, 0x18U, 0xF9U,
    }};
    for (std::size_t i = 0U; i < kCode.size(); ++i)
    {
        rom[0x0100U + i] = kCode[i];
    }
    return rom;
}

inline constexpr auto kGameBoyDemoRom = MakeGameBoyDemoRom();

inline constexpr std::array<std::uint8_t, 65U> kNesDemoPrg{{
    0xA9U, 0x3FU, 0x8DU, 0x06U, 0x20U, 0xA9U, 0x00U, 0x8DU, 0x06U, 0x20U, 0xA9U, 0x0FU, 0x8DU,
    0x07U, 0x20U, 0xA9U, 0x21U, 0x8DU, 0x07U, 0x20U, 0xA9U, 0x16U, 0x8DU, 0x07U, 0x20U, 0xA9U,
    0x30U, 0x8DU, 0x07U, 0x20U, 0xA9U, 0x20U, 0x8DU, 0x06U, 0x20U, 0xA9U, 0x00U, 0x8DU, 0x06U,
    0x20U, 0xA2U, 0x04U, 0xA0U, 0x78U, 0xA9U, 0x01U, 0x8DU, 0x07U, 0x20U, 0xA9U, 0x02U, 0x8DU,
    0x07U, 0x20U, 0x88U, 0xD0U, 0xF3U, 0xCAU, 0xD0U, 0xEEU, 0xE6U, 0x10U, 0x4CU, 0x3CU, 0x80U,
}};

inline constexpr std::array<std::uint8_t, 48U> kNesDemoChr{{
    0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x00U, 0x00U, 0x00U, 0xAAU, 0x55U, 0xAAU, 0x55U, 0xAAU, 0x55U, 0xAAU, 0x55U,
    0x33U, 0xCCU, 0x33U, 0xCCU, 0x33U, 0xCCU, 0x33U, 0xCCU, 0xFFU, 0x81U, 0xBDU, 0xA5U,
    0xA5U, 0xBDU, 0x81U, 0xFFU, 0x00U, 0x7EU, 0x42U, 0x5AU, 0x5AU, 0x42U, 0x7EU, 0x00U,
}};

constexpr std::uint16_t ZWord(std::uint8_t a, std::uint8_t b, std::uint8_t c, bool end = false)
{
    return static_cast<std::uint16_t>((end ? 0x8000U : 0U) | ((a & 0x1FU) << 10U) |
                                      ((b & 0x1FU) << 5U) | (c & 0x1FU));
}

constexpr std::array<std::uint8_t, 128U> MakeZMachineDemoStory() noexcept
{
    std::array<std::uint8_t, 128U> s{};
    s[0U] = 3U;
    s[5U] = 0xC0U;
    s[7U] = 0x40U;
    s[9U] = 0x78U;
    s[13U] = 0x68U;
    s[15U] = 0x70U;
    constexpr std::array<std::uint16_t, 5U> kLine1{{ZWord(4U, 12U, 10U), ZWord(6U, 23U, 7U),
                                                    ZWord(20U, 29U, 0U), ZWord(4U, 31U, 5U),
                                                    ZWord(11U, 5U, 20U, true)}};
    constexpr std::array<std::uint16_t, 2U> kLine2{{ZWord(4U, 23U, 10U), ZWord(6U, 9U, 30U, true)}};
    auto put = [&](std::uint16_t w, std::size_t& p) noexcept
    {
        s[p++] = static_cast<std::uint8_t>(w >> 8U);
        s[p++] = static_cast<std::uint8_t>(w & 0xFFU);
    };
    std::size_t p = 0x40U;
    s[p++] = 0xB2U;
    for (const std::uint16_t w : kLine1)
    {
        put(w, p);
    }
    s[p++] = 0xBBU;
    s[p++] = 0xB2U;
    for (const std::uint16_t w : kLine2)
    {
        put(w, p);
    }
    s[p++] = 0xBAU;
    return s;
}

inline constexpr auto kZMachineDemoStory = MakeZMachineDemoStory();

inline constexpr const char* kHub[6]{"Arcade (Snake / Breakout)", "Roguelike Dungeon",
                                     "Game Boy (12 ROMs)",        "NES (8 ROMs)",
                                     "CHIP-8 (24 ROMs)",          "Z-Machine (3 stories)"};
inline constexpr const char* kRom[4]{"ROM: demo.ch8", "ROM: demo.gb", "ROM: demo.nes",
                                     "ROM: demo.z3"};
inline constexpr const char* kLv[4]{"", "•", "• •", "• • •"};
inline constexpr std::string_view kDgTpl =
    "##########################......##########.......##....$.##########....>..##......###"
    "#...g.........##...........#####.......##......####.#######.################.#######."
    "########.....#.....#####.########..g..#..@..###.......####...........###....$..####.."
    "...#...............####.....#.....###.......##########################";

} // namespace gbx::apps::desktop_shell::views::demo_roms
