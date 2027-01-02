/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   ShellTypes.hpp
 *
 * Core POD input events, system actions, view modes, and power telemetry shared
 * across DesktopShell view, input, security, and simulator translation units.
 */

#pragma once

#include <cstddef>
#include <cstdint>

namespace gbx::apps::desktop_shell
{

enum class ShellKey : std::uint8_t
{
    None = 0U,
    Up = 1U,
    Down = 2U,
    Left = 3U,
    Right = 4U,
    Enter = 5U,
    Back = 6U,
    Backspace = 7U,
    Tab = 8U,
    Char = 9U,
    Menu = 10U,
    Power = 11U,
    Edit = 12U,
};

// Optional synchronous edit on a focused field. The caller owns the context
// for this dispatch only. No service or hardware types cross into the app.
struct ShellEdit
{
    void* context{};
    bool (*apply)(void*, char*, std::size_t, std::size_t&, const char*, std::size_t*) noexcept {};
};

struct ShellInputEvent
{
    ShellKey key{ShellKey::None};
    char ascii{'\0'};
    bool pressed{false};
    ShellEdit edit{};
};

enum class SystemAction : std::uint8_t
{
    RebootFastboot = 0U,
    RebootRecovery = 1U,
    PowerOff = 2U,
    EnterSleep = 3U,
    RebootNormal = 4U,
    PanicWipe = 5U,
};

enum class ShellViewMode : std::uint8_t
{
    HomeGrid = 0U,
    UniversalSearch = 1U,
    ActiveApp = 2U,
    TaskSwitcher = 3U,
    MainMenu = 4U,
    LockScreen = 5U,
    OobeWizard = 6U,
};

enum class MenuModalKind : std::uint8_t
{
    None = 0U,
    MainMenu = 1U,
    MoreApps = 2U,
    PowerMenu = 3U,
};

enum class ActiveAppId : std::uint8_t
{
    None = 0U,
    Shell = 1U,
    FileManager = 2U,
    Profiles = 3U,
    MailClient = 4U,
    RssReader = 5U,
    AiAssistant = 6U,
    NativeGames = 7U,
    Roguelike = 8U,
    Terminal = 9U,
    PocketPim = 10U,
    BookReader = 11U,
    SecurityVault = 12U,
    OfflineMaps = 13U,
    MediaPlayer = 14U,
    Emulators = 15U,
    MeshCommunicator = 16U,
    TelegramCommunicator = 17U,
    Calculator = 18U,
    Clock = 19U,
};

using SystemActionFn = void (*)(void* ctx, SystemAction action) noexcept;
using ActiveDestroyFn = void (*)(void* storage) noexcept;

struct ShellBatteryState
{
    std::uint8_t percent{};
    bool charging{};
    bool valid{};
    bool low{};
    bool critical{};
    [[nodiscard]] bool operator==(const ShellBatteryState&) const noexcept = default;
};

struct ShellPowerTelemetry
{
    std::uint16_t batteryMv{};
    std::uint16_t cpuFreqMhz{240U};
    std::uint16_t estimatedDrawMa{42U};
    std::uint16_t remainingHoursTenths{};
    std::uint8_t powerTier{0U};
    std::uint8_t backlightPercent{65U};
    std::uint8_t loraMode{2U};
    // Share the final byte to retain the 12-byte telemetry contract.
    bool gpsSleeping : 1 {true};
    bool usbPresent : 1 {};
    std::uint8_t wakeReason : 4 {};
    [[nodiscard]] bool operator==(const ShellPowerTelemetry&) const noexcept = default;
};

} // namespace gbx::apps::desktop_shell
