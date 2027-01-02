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
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::apps::desktop_shell
{

enum class LoraRegionId : std::uint8_t
{
    Eu868 = 0U,
    Us915 = 1U,
    As923 = 2U,
    Ru864 = 3U, // Legacy, unsupported.
    Anz915 = 4U,
    Ru868 = 5U,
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
    LoraRegion = 2U,
    Timezone = 3U,
    Pin = 4U,
    Bridge = 5U,
};

enum class PinAttemptOutcome : std::uint8_t
{
    Unlocked = 0U,
    WrongPin = 1U,
    BackoffActive = 2U,
    PanicTriggered = 3U,
};

/// @brief Fixed 8-digit PIN buffer whose full backing array is volatile-zeroed on Scrub().
struct SecurePinBuffer
{
    static constexpr std::size_t kCapacity = 8U;

    std::array<char, kCapacity + 1U> m_bytes{};
    std::uint8_t m_length{0U};

    void Scrub() noexcept
    {
        volatile char* p = m_bytes.data();
        for (std::size_t i = 0U; i < m_bytes.size(); ++i)
        {
            p[i] = '\0';
        }
        m_length = 0U;
        std::atomic_signal_fence(std::memory_order_seq_cst);
    }

    bool assign(std::string_view text) noexcept
    {
        Scrub();
        for (const char ch : text)
        {
            if (!append_char(ch))
            {
                return false;
            }
        }
        return true;
    }

    bool append_char(char ch) noexcept
    {
        const std::size_t idx = m_length;
        if (idx + 1U >= m_bytes.size())
        {
            return false;
        }
        m_bytes[idx] = ch;
        m_bytes[idx + 1U] = '\0';
        m_length = static_cast<std::uint8_t>(idx + 1U);
        return true;
    }

    [[nodiscard]] std::string_view view() const noexcept { return {m_bytes.data(), m_length}; }
    [[nodiscard]] std::size_t size() const noexcept { return m_length; }
    [[nodiscard]] bool empty() const noexcept { return m_length == 0U; }
    [[nodiscard]] const std::array<char, kCapacity + 1U>& RawBytes() const noexcept
    {
        return m_bytes;
    }
};

struct LockScreenState
{
    foundation::StaticString<8U> m_unlockPin{};
    foundation::StaticString<8U> m_panicPin{};
    SecurePinBuffer m_enteredPin{};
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
    foundation::StaticString<32U> m_wifiSsid{};
    foundation::StaticString<64U> m_wifiPassword{};
    foundation::StaticString<47U> m_bridgeHost{kDefaultBridgeHost};
    foundation::StaticString<47U> m_bridgeSpkiPin{kDefaultBridgeSpkiPin};
    foundation::StaticString<79U> m_bridgeToken{};
    foundation::StaticString<8U> m_pin{};
    foundation::StaticString<8U> m_panicDraft{};
    bool m_wifiOnly{};
    bool m_invalid{};
    LoraRegionId m_loraRegion{LoraRegionId::Eu868};
    TimezoneId m_timezone{TimezoneId::UtcPlus3Moscow};
    std::uint8_t m_step{0U};
    std::uint8_t m_cursor{0U};

    foundation::StaticString<32U> m_ssidDraft{};
    foundation::StaticString<64U> m_keyDraft{};
    bool m_wifiInvalid{false};
};

struct ShellSecurityBundle
{
    SecurityPolicy policy{};
    DevicePins pins{};
    VaultAttempts vaultAttempts{};
    std::uint64_t lastActivityMs{}, localExpiryMs{};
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
