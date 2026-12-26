/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   ShellSecurityState.hpp
 *
 * Compact POD state for the Lock Screen (PIN + exponential backoff + Panic PIN
 * + Pocket-Guard), Long-Press Power Menu, and First-Boot OOBE Wizard.
 *
 * Invariants:
 *   - Fits in ~240 bytes inside DesktopShell's static storage budget.
 *   - Exponential backoff enforces 5s -> 15s -> 30s -> 60s -> 300s after 3 fails.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/StaticString.hpp"

namespace gbx::apps::desktop_shell
{

enum class LoraRegionId : std::uint8_t
{
    Eu868 = 0U,
    Us915 = 1U,
    As923 = 2U,
    Ru864 = 3U,
};

enum class TimezoneId : std::uint8_t
{
    UtcPlus3Moscow = 0U,
    Utc0London = 1U,
    UtcPlus1Berlin = 2U,
    UtcMinus5NewYork = 3U,
    UtcPlus9Tokyo = 4U,
    Utc0Universal = 5U,
};

enum class PowerMenuItem : std::uint8_t
{
    Sleep = 0U,
    Lock = 1U,
    Reboot = 2U,
    Recovery = 3U,
    Shutdown = 4U,
};

enum class OobeStep : std::uint8_t
{
    Language = 0U,
    Wifi = 1U,
    Bridge = 2U,
    Pin = 3U,
    LoraRegion = 4U,
    Timezone = 5U,
};

enum class PinAttemptOutcome : std::uint8_t
{
    Unlocked = 0U,
    WrongPin = 1U,
    BackoffActive = 2U,
    PanicTriggered = 3U,
};

struct LockScreenState
{
    foundation::StaticString<8U> m_unlockPin{"1234"};
    foundation::StaticString<8U> m_panicPin{"9119"};
    foundation::StaticString<8U> m_enteredPin{};
    std::uint8_t m_failedAttempts{0U};
    std::uint8_t m_keypadFocus{0U};
    std::uint64_t m_lockoutUntilMs{0ULL};
    bool m_pocketGuardEnabled{false};
    bool m_pocketGuardArmed{false};
    bool m_pocketFirstKeySeen{false};
    bool m_panicTriggered{false};
    bool m_lastErrorWrongPin{false};
};

struct OobeConfig
{
    bool m_completed{true};
    bool m_russianLocale{false};
    foundation::StaticString<31U> m_wifiSsid{"FieldNet-2.4G"};
    foundation::StaticString<31U> m_wifiPassword{};
    foundation::StaticString<31U> m_bridgeHost{"bridge.local:8443"};
    foundation::StaticString<15U> m_bridgeToken{};
    foundation::StaticString<8U> m_pin{"1234"};
    LoraRegionId m_loraRegion{LoraRegionId::Eu868};
    TimezoneId m_timezone{TimezoneId::UtcPlus3Moscow};
    std::uint8_t m_step{0U};
    std::uint8_t m_cursor{0U};
    bool m_editingText{false};
};

struct ShellSecurityBundle
{
    LockScreenState m_lock{};
    OobeConfig m_oobe{};
    std::uint8_t m_powerCursor{0U};
    bool m_powerHeld{false};
    bool m_powerMenuOpenedOnHold{false};
    std::uint64_t m_powerDownMs{0ULL};
    bool m_sleepRequested{false};
    bool m_rebootRequested{false};
};

/// @brief Computes exponential PIN lockout duration in milliseconds after `failedAttempts`.
[[nodiscard]] inline constexpr std::uint32_t
LockBackoffMsForAttempts(std::uint8_t failedAttempts) noexcept
{
    if (failedAttempts < 3U)
    {
        return 0U;
    }
    constexpr std::array<std::uint32_t, 5U> kBackoffMs{
        5000U, 15000U, 30000U, 60000U, 300000U,
    };
    const std::size_t idx = static_cast<std::size_t>(failedAttempts - 3U);
    return (idx < kBackoffMs.size()) ? kBackoffMs[idx] : kBackoffMs.back();
}

} // namespace gbx::apps::desktop_shell
