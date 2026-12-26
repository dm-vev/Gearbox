/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellAppSeeds.hpp
 * Read-only static metadata and seed tables for DesktopShell app views.
 */

#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Graphics/E72IconsData.hpp"
#include "gbx/Applications/DesktopShell/ShellTypes.hpp"

namespace gbx::apps::desktop_shell::views::app_seeds
{

using api::graphics::e72::E72IconId;
using SV = std::string_view;

struct VaultMetaEntry
{
    SV service, username, notes, secretB32;
    E72IconId icon;
};

inline constexpr std::array<VaultMetaEntry, 4U> kVaultMeta{{
    {"GitHub", "ops@gearbox.local", "SSH key on SD", "JBSWY3DPEHPK3PXP", E72IconId::Terminal},
    {"Proton Mail", "ops@proton.me", "PGP hardware key", "KRSXG5CTMVRXEZLU", E72IconId::Email},
    {"Gearbox Bridge", "bridge@local", "TLS client cert", "MFRGGZDFMZTWQ2LK", E72IconId::Internet},
    {"Cloudflare", "dns@gearbox.local", "Zero Trust API", "NB2W45DFOIZA443U", E72IconId::Security},
}};
inline constexpr std::array<std::uint8_t, 16U> kVaultDemoSalt{
    0x11U, 0x22U, 0x33U, 0x44U, 0x55U, 0x66U, 0x77U, 0x88U,
    0x99U, 0xAAU, 0xBBU, 0xCCU, 0xDDU, 0xEEU, 0xFFU, 0x01U,
};
inline constexpr SV kDefaultPass{"gearbox"};
inline constexpr std::array<SV, 3U> kAutoLockOpts{"1 minute", "2 minutes", "5 minutes"};
inline constexpr std::array<SV, 3U> kClipOpts{"15 seconds", "30 seconds", "60 seconds"};
inline constexpr std::array<SV, 3U> kWipeOpts{"5 tries", "10 tries", "Off"};

inline constexpr std::array<SV, 5U> kRssFeedNames{
    "Gearbox6 OS", "Hackaday", "Embedded FM", "ESP32 News", "Linux Weekly",
};
inline constexpr std::array<std::uint8_t, 5U> kRssFeedExtra{2U, 7U, 1U, 3U, 1U};
inline constexpr std::array<SV, 7U> kRssOpts{
    "Read article", "Save offline",  "Open link", "Mark all read",
    "Add feed",     "Refresh feeds", "Remove",
};

struct RssArtSeed
{
    std::uint8_t feedIdx, flags;
    SV title, age, body;
};

inline constexpr std::array<RssArtSeed, 8U> kRssArts{{
    {0U, 0U, "Offline maps for the T-Deck", "2h ago",
     "The last cell tower is two miles\nbehind us. At the fork in the trail,\nthe T-Deck still "
     "shows both paths.\n\nBefore we left, we copied the map\ntiles to a microSD card. Now a "
     "turn\nof the trackball brings the next\nstretch of trail into view."},
    {1U, 0U, "A pocket radio from scrap", "3h ago", "SX1262 + 18650 relay:\n4.2 km LOS at 1.8 mA."},
    {2U, 0U, "Inside a tiny flight recorder", "4h ago", "SRAM ring logs 1 kHz\nIMU frames to SD."},
    {3U, 0U, "Deep sleep on the ESP32-S3", "6h ago", "PSRAM gating trims draw\nto 1.8 mA standby."},
    {1U, 3U, "Building a solar weather station", "25 Dec", "5W solar + LiFePO4\nLoRa node."},
    {0U, 3U, "Getting started with packet radio", "23 Dec", "EU868 presets for\nurban relays."},
    {4U, 3U, "A closer look at the Linux kernel", "20 Dec", "Capability IPC &\nstatic pools."},
    {3U, 3U, "Measuring current in sleep mode", "18 Dec", "Shunt probes catch\nSPI spikes."},
}};

inline constexpr std::array<std::pair<E72IconId, SV>, 6U> kAiPrompts{{
    {E72IconId::Messaging, "Summarize email"},
    {E72IconId::Notes, "Draft reply"},
    {E72IconId::Mesh, "Explain LoRa log"},
    {E72IconId::Internet, "Translate message"},
    {E72IconId::ControlPanel, "Check C++ diff"},
    {E72IconId::Clock, "Morning brief"},
}};

inline constexpr std::array<std::uint16_t, 4U> kDmgPal{0xD772U, 0x9DEAU, 0x4BC8U, 0x1165U};
inline constexpr std::array<std::uint16_t, 6U> kBrickTop{
    0xFB8BU, 0xFDA8U, 0xFFADU, 0xB7A9U, 0x577FU, 0xBC9FU,
};
inline constexpr std::array<std::uint16_t, 6U> kBrickBot{
    0xC084U, 0xE280U, 0xE4C0U, 0x24C3U, 0x03B9U, 0x59BAU,
};
inline constexpr std::array<std::uint8_t, 8U> kTorchCoords{3U, 0U, 17U, 5U, 8U, 7U, 22U, 7U};
inline constexpr std::array<std::int8_t, 4U> kEmuDx{0, 0, -1, 1};
inline constexpr std::array<std::int8_t, 4U> kEmuDy{-1, 1, 0, 0};
inline constexpr std::array<std::uint8_t, 4U> kHubCores{1U, 2U, 0U, 3U};
inline constexpr std::array<std::uint8_t, 4U> kChip8Arrows{2U, 8U, 4U, 6U};

inline constexpr std::array<char, 16U> kCalcPadKeys{
    '7', '8', '9', '/', '4', '5', '6', '*', '1', '2', '3', '-', '0', '.', 'n', '+',
};

inline constexpr std::array<SV, 5U> kPlayStates{"READY", "RUN", "PAUSED", "OVER", "WIN"};
inline constexpr std::array<SV, 5U> kCardLabels{
    "Telegram", "LoRa Mesh", "Email", "Mobile", "Group",
};
inline constexpr std::array<E72IconId, 5U> kCardIcons{
    E72IconId::Telegram, E72IconId::Mesh, E72IconId::Email, E72IconId::Log, E72IconId::Contacts,
};
inline constexpr std::array<SV, 6U> kEditLabels{
    "Name", "Telegram", "LoRa Mesh", "Email", "Mobile", "Group",
};
inline constexpr std::array<SV, 7U> kEventLabels{
    "Subject", "Start", "End", "Location", "Alarm", "Repeat", "Notes",
};
inline constexpr std::array<SV, 4U> kMemButtons{"MC", "MR", "M+", "M-"};
inline constexpr std::array<SV, 7U> kContactOpts{
    "Send Telegram", "Send LoRa Mesh", "Send Email", "Call",
    "Edit contact",  "Share vCard",    "Delete",
};

} // namespace gbx::apps::desktop_shell::views::app_seeds
