/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckPowerSupervisor.cpp
 *
 * Implementation of WakeLock-gated RTC Light Sleep, 3.30 V battery pre-cutoff
 * filesystem sync, and delayed A/B OTA slot confirmation.
 */

#include "TDeckPowerSupervisor.hpp"

#include "TDeckKernelRuntime.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"

namespace gbx::system_image
{
namespace
{

namespace esp = gbx::bootloader::esp32s3;

} // namespace

TDeckPowerSupervisor::TDeckPowerSupervisor(esp::PowerControlEsp32S3& power,
                                           esp::BatteryAdcEsp32S3& battery,
                                           bootloader::BootMetadataStore& bootStore,
                                           TDeckStorageClock& storageClock) noexcept
    : m_power(power)
    , m_battery(battery)
    , m_bootStore(bootStore)
    , m_storageClock(storageClock)
{
}

void TDeckPowerSupervisor::Initialize() noexcept
{
    m_battery.SetPreCutoffSyncCallback(&TDeckPowerSupervisor::HookPreCutoffSync, this);
}

void TDeckPowerSupervisor::SetWakeLock(WakeLockFlag flag, bool held) noexcept
{
    const auto bit = static_cast<std::uint32_t>(flag);
    if (held)
    {
        m_wakeLockMask |= bit;
    }
    else
    {
        m_wakeLockMask &= ~bit;
    }
}

bool TDeckPowerSupervisor::TryConfirmActiveOtaSlot(const OtaHealthGates& gates) noexcept
{
    if (m_otaConfirmed || !gates.ReadyToConfirm(kOtaConfirmMinUptimeMs))
    {
        return false;
    }
    const hardware::realizations::ScopedFlashPeerCorePark guard(
        m_storageClock.FlashDevice().CoreParkHooks());
    if (!guard.ParkStatus().is_ok())
        return false;
    bootloader::BootOtaMetadata ota{};
    if (!m_bootStore.LoadOta(ota))
    {
        return false;
    }
    const auto& active = ota.slots[static_cast<unsigned>(ota.active_slot)];
    if (active.health_state == bootloader::BootSlotHealthState::ConfirmedHealthy &&
        active.is_bootable())
    {
        m_otaConfirmed = true;
        return false;
    }
    if (!ota.confirm_active_slot().is_ok() || !m_bootStore.CommitOta(ota).is_ok())
    {
        return false;
    }
    m_otaConfirmed = true;
    return true;
}

environment::power_profile_service::PowerTargetState TDeckPowerSupervisor::Evaluate(
    const environment::power_profile_service::PowerGovernorInputs& inputs) noexcept
{
    return m_governor.Evaluate(inputs);
}

std::uint32_t TDeckPowerSupervisor::TryEnterLightSleep(
    const environment::power_profile_service::PowerTargetState& target,
    TDeckKernelRuntime* runtime) noexcept
{
    if (!target.enterLightSleep || target.lightSleepSliceMs == 0U)
    {
        return 0U;
    }
    if (IsSleepInhibited())
    {
        ++m_lightSleepInhibited;
        return 0U;
    }
    // Keep RTC wake timer aligned with the earliest alarm or calendar reminder deadline.
    const auto budget = runtime ? runtime->DualCore().SleepBudgetMs(target.lightSleepSliceMs)
                                : target.lightSleepSliceMs;
    if (!budget)
        return 0U;
    (void)m_storageClock.SyncWakeTimer();
    if (runtime != nullptr && !runtime->ParkCore1ForSleep().is_ok())
    {
        ++m_lightSleepInhibited;
        return 0U;
    }

    const std::uint64_t lowMask =
        (1ULL << esp::regs::kPinTrackballClick) | (1ULL << esp::regs::kPinTouchIrq);
    const std::uint64_t highMask = 1ULL << esp::regs::kPinLoraDio1;
    const bool holdRail =
        (target.tier != environment::power_profile_service::PowerTier::DeepStandby);
    ++m_lightSleepAttempts;
    const std::uint32_t wake = m_power.EnterLightSleep(budget, lowMask, highMask, holdRail);
    if (runtime != nullptr)
    {
        runtime->ResumeCore1AfterSleep();
    }
    return wake;
}

void TDeckPowerSupervisor::HookPreCutoffSync(void* ctx) noexcept
{
    auto* self = static_cast<TDeckPowerSupervisor*>(ctx);
    ++self->m_preCutoffFlushes;
    (void)self->m_storageClock.SyncAllMounted();
}

} // namespace gbx::system_image
