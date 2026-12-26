/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   PowerProfileManager.hpp
 *
 * Manages the 6 system power profiles (Normal, Silent, Meeting, FieldMesh,
 * Airplane, BatterySaver), RF silence enforcement, and timed overrides.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::power_profile_service
{

/// Named system-wide communication and power policy profile.
enum class PowerProfileKind : std::uint8_t
{
    Normal = 0U,
    Silent = 1U,
    Meeting = 2U,
    FieldMesh = 3U,
    Airplane = 4U,
    BatterySaver = 5U,
};

/// Static RF, alert, display, and CPU ceiling parameters for a power profile.
struct PowerProfilePolicy
{
    PowerProfileKind kind{PowerProfileKind::Normal};
    std::string_view slug{"normal"};
    bool allowsRfTransmit{true};
    bool allowsWifi{true};
    bool allowsLoRa{true};
    bool allowsAudibleAlerts{true};
    std::uint16_t brightnessPermille{650U};
    std::uint16_t idleTimeoutSec{60U};
    std::uint16_t cpuMaxMhz{240U};
};

/// Audit record emitted whenever the active power profile changes.
struct ProfileChangeEvent
{
    PowerProfileKind previous{PowerProfileKind::Normal};
    PowerProfileKind current{PowerProfileKind::Normal};
    std::uint64_t timestampMs{0ULL};
    std::uint32_t sequence{0U};
    bool revertedFromOverride{false};
};

/// Manages the 6 system power profiles (Normal, Silent, Meeting, FieldMesh, Airplane,
/// BatterySaver), enforces Airplane RF silence, and reverts timed overrides automatically.
class PowerProfileManager
{
public:
    static constexpr std::size_t kProfileCount = 6U;

    PowerProfileManager() noexcept;

    [[nodiscard]] PowerProfileKind ActiveProfile() const noexcept { return m_active; }
    [[nodiscard]] PowerProfilePolicy ActivePolicy() const noexcept;
    [[nodiscard]] static PowerProfilePolicy DefaultPolicyFor(PowerProfileKind kind) noexcept;
    [[nodiscard]] static bool IsValidProfile(std::uint8_t rawValue) noexcept;
    [[nodiscard]] static api::power::CommunicationProfile
    ToCommunicationProfile(PowerProfileKind kind) noexcept;

    [[nodiscard]] bool IsTimedOverrideActive() const noexcept { return m_overrideActive; }
    [[nodiscard]] std::uint64_t OverrideExpiresAtMs() const noexcept
    {
        return m_overrideExpiresAtMs;
    }
    [[nodiscard]] std::uint32_t TransitionSequence() const noexcept { return m_sequence; }

    [[nodiscard]] bool CanTransmitRf() const noexcept;
    [[nodiscard]] bool CanEnableWifi() const noexcept;
    [[nodiscard]] bool CanEnableLoRa() const noexcept;
    [[nodiscard]] bool AllowsAudibleAlerts() const noexcept;
    [[nodiscard]] foundation::Status RequestRfEnable(bool wifi, bool lora) const noexcept;

    [[nodiscard]] foundation::Expected<ProfileChangeEvent>
    SwitchProfile(PowerProfileKind target, std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Expected<ProfileChangeEvent>
    ActivateTimedOverride(PowerProfileKind target, std::uint64_t durationMs,
                          std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Expected<ProfileChangeEvent>
    ApplyCriticalBatteryPolicy(bool dischargingCriticalLow, std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Expected<bool> Tick(std::uint64_t nowMs) noexcept;
    [[nodiscard]] ProfileChangeEvent LastEvent() const noexcept { return m_lastEvent; }

private:
    PowerProfileKind m_active{PowerProfileKind::Normal};
    PowerProfileKind m_baselineBeforeOverride{PowerProfileKind::Normal};
    bool m_overrideActive{false};
    std::uint64_t m_overrideExpiresAtMs{0ULL};
    std::uint32_t m_sequence{0U};
    ProfileChangeEvent m_lastEvent{};
};

} // namespace gbx::environment::power_profile_service
