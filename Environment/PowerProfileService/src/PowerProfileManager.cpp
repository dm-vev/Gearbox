/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   PowerProfileManager.cpp
 *
 * Implementation of profile policy tables, RF enable gating, critical battery
 * fallback, and timed override expiration for PowerProfileManager.
 */
#include "gbx/Environment/PowerProfileService/PowerProfileManager.hpp"

namespace gbx::environment::power_profile_service
{

PowerProfileManager::PowerProfileManager() noexcept
{
    m_lastEvent.previous = PowerProfileKind::Normal;
    m_lastEvent.current = PowerProfileKind::Normal;
}

PowerProfilePolicy PowerProfileManager::ActivePolicy() const noexcept
{
    return DefaultPolicyFor(m_active);
}

PowerProfilePolicy PowerProfileManager::DefaultPolicyFor(PowerProfileKind kind) noexcept
{
    switch (kind)
    {
    case PowerProfileKind::Normal:
        return PowerProfilePolicy{
            PowerProfileKind::Normal, "normal", true, true, true, true, 650U, 60U, 240U};
    case PowerProfileKind::Silent:
        return PowerProfilePolicy{
            PowerProfileKind::Silent, "silent", true, true, true, false, 500U, 60U, 240U};
    case PowerProfileKind::Meeting:
        return PowerProfilePolicy{
            PowerProfileKind::Meeting, "meeting", true, false, true, false, 350U, 30U, 160U};
    case PowerProfileKind::FieldMesh:
        return PowerProfilePolicy{
            PowerProfileKind::FieldMesh, "field_mesh", true, false, true, true, 900U, 90U, 240U};
    case PowerProfileKind::Airplane:
        return PowerProfilePolicy{
            PowerProfileKind::Airplane, "airplane", false, false, false, false, 500U, 45U, 160U};
    case PowerProfileKind::BatterySaver:
        return PowerProfilePolicy{PowerProfileKind::BatterySaver,
                                  "battery_saver",
                                  true,
                                  false,
                                  true,
                                  false,
                                  200U,
                                  20U,
                                  80U};
    }
    return PowerProfilePolicy{
        PowerProfileKind::Airplane, "airplane", false, false, false, false, 500U, 45U, 160U};
}

bool PowerProfileManager::IsValidProfile(std::uint8_t rawValue) noexcept
{
    return rawValue < static_cast<std::uint8_t>(kProfileCount);
}

api::power::CommunicationProfile
PowerProfileManager::ToCommunicationProfile(PowerProfileKind kind) noexcept
{
    switch (kind)
    {
    case PowerProfileKind::Normal:
        return api::power::CommunicationProfile::Normal;
    case PowerProfileKind::Silent:
    case PowerProfileKind::Meeting:
        return api::power::CommunicationProfile::Silent;
    case PowerProfileKind::FieldMesh:
        return api::power::CommunicationProfile::Outdoor;
    case PowerProfileKind::Airplane:
        return api::power::CommunicationProfile::Airplane;
    case PowerProfileKind::BatterySaver:
        return api::power::CommunicationProfile::Eco;
    }
    return api::power::CommunicationProfile::Normal;
}

bool PowerProfileManager::CanTransmitRf() const noexcept
{
    return ActivePolicy().allowsRfTransmit;
}

bool PowerProfileManager::CanEnableWifi() const noexcept
{
    const PowerProfilePolicy policy = ActivePolicy();
    return policy.allowsRfTransmit && policy.allowsWifi;
}

bool PowerProfileManager::CanEnableLoRa() const noexcept
{
    const PowerProfilePolicy policy = ActivePolicy();
    return policy.allowsRfTransmit && policy.allowsLoRa;
}

bool PowerProfileManager::AllowsAudibleAlerts() const noexcept
{
    return ActivePolicy().allowsAudibleAlerts;
}

foundation::Status PowerProfileManager::RequestRfEnable(bool wifi, bool lora) const noexcept
{
    if (m_active == PowerProfileKind::Airplane || !CanTransmitRf())
    {
        return foundation::StatusCode::AccessDenied;
    }
    if (wifi && !CanEnableWifi())
    {
        return foundation::StatusCode::AccessDenied;
    }
    if (lora && !CanEnableLoRa())
    {
        return foundation::StatusCode::AccessDenied;
    }
    return foundation::Status::ok();
}

foundation::Expected<ProfileChangeEvent>
PowerProfileManager::SwitchProfile(PowerProfileKind target, std::uint64_t nowMs) noexcept
{
    if (!IsValidProfile(static_cast<std::uint8_t>(target)))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const PowerProfileKind prev = m_active;
    m_active = target;
    m_overrideActive = false;
    m_overrideExpiresAtMs = 0ULL;
    m_sequence += 1U;
    m_lastEvent = ProfileChangeEvent{prev, target, nowMs, m_sequence, false};
    return m_lastEvent;
}

foundation::Expected<ProfileChangeEvent>
PowerProfileManager::ActivateTimedOverride(PowerProfileKind target, std::uint64_t durationMs,
                                           std::uint64_t nowMs) noexcept
{
    if (!IsValidProfile(static_cast<std::uint8_t>(target)) || durationMs == 0ULL)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    // Preserve the original baseline when stacking consecutive timed overrides.
    if (!m_overrideActive)
    {
        m_baselineBeforeOverride = m_active;
    }
    const PowerProfileKind prev = m_active;
    m_active = target;
    m_overrideActive = true;
    m_overrideExpiresAtMs = (nowMs > (UINT64_MAX - durationMs)) ? UINT64_MAX : (nowMs + durationMs);
    m_sequence += 1U;
    m_lastEvent = ProfileChangeEvent{prev, target, nowMs, m_sequence, false};
    return m_lastEvent;
}

foundation::Expected<ProfileChangeEvent>
PowerProfileManager::ApplyCriticalBatteryPolicy(bool dischargingCriticalLow,
                                                std::uint64_t nowMs) noexcept
{
    // Never downgrade out of Airplane mode since it is strictly quieter than BatterySaver.
    if (!dischargingCriticalLow || m_active == PowerProfileKind::Airplane ||
        m_active == PowerProfileKind::BatterySaver)
    {
        return m_lastEvent;
    }
    return SwitchProfile(PowerProfileKind::BatterySaver, nowMs);
}

foundation::Expected<bool> PowerProfileManager::Tick(std::uint64_t nowMs) noexcept
{
    if (!m_overrideActive || nowMs < m_overrideExpiresAtMs)
    {
        return false;
    }
    const PowerProfileKind prev = m_active;
    m_active = m_baselineBeforeOverride;
    m_overrideActive = false;
    m_overrideExpiresAtMs = 0ULL;
    m_sequence += 1U;
    m_lastEvent = ProfileChangeEvent{prev, m_active, nowMs, m_sequence, true};
    return true;
}

} // namespace gbx::environment::power_profile_service
