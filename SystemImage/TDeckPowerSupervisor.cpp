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
#include <algorithm>

#include "TDeckKernelRuntime.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"

namespace gbx::system_image
{
namespace
{

namespace esp = gbx::bootloader::esp32s3;
namespace pwr = environment::power_profile_service;
using api::power::WakeSource;
using api::power::WakeSourceBit;
constexpr auto kClick = 1ULL << esp::regs::kPinTrackballClick;
constexpr auto kTouch = 1ULL << esp::regs::kPinTouchIrq;
constexpr auto kRadio = 1ULL << esp::regs::kPinLoraDio1;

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

void TDeckPowerSupervisor::Initialize(Checkpoint save, void* ctx) noexcept
{
    m_checkpoint = save;
    m_checkpointContext = ctx;
    m_battery.SetPreCutoffSyncCallback(&TDeckPowerSupervisor::HookPreCutoffSync, this);
}

esp::BatteryReading TDeckPowerSupervisor::SampleBattery() noexcept
{
    const auto reading = m_battery.Sample();
    if (reading.valid)
    {
        const bool critical = reading.criticalWarning && !reading.charging;
        if (critical && !m_warned && !reading.criticalShutdown)
            Flush();
        m_warned = critical;
    }
    return reading;
}

void TDeckPowerSupervisor::Flush() noexcept
{
    // Always attempt the volume barrier, including after a failed application checkpoint.
    for (unsigned attempt = 0; attempt < 2; ++attempt)
    {
        const bool saved = !m_checkpoint || m_checkpoint(m_checkpointContext);
        m_flushOk = m_storageClock.SyncAllMounted().is_ok() && saved;
        if (m_flushOk)
            return;
    }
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

TDeckWakePlan TDeckPowerSupervisor::PlanWake(const pwr::PowerTargetState& target,
                                             bool touchAvailable) noexcept
{
    TDeckWakePlan plan{};
    if (!target.enterLightSleep || !target.lightSleepSliceMs)
        return plan;

    plan.sources = WakeSourceBit::Trackball | WakeSourceBit::ScheduledSyncTimer;
    plan.lowPins = kClick;
    // GPIO46 cannot reliably wake the S3. The keyboard is a logical timer-polled source.
    plan.sources.set(WakeSourceBit::PhysicalKeyboard);
    const auto interval = target.inputPollIntervalMs;
    plan.timeoutMs =
        std::min(target.lightSleepSliceMs, std::clamp<std::uint32_t>(interval, 8U, 250U));
    if (touchAvailable && target.tier != pwr::PowerTier::DeepStandby)
    {
        plan.sources.set(WakeSourceBit::TouchPanel);
        plan.lowPins |= kTouch;
    }
    if (target.loraMode != pwr::GovernorLoraMode::Off &&
        target.loraMode != pwr::GovernorLoraMode::WarmSleep)
    {
        plan.sources.set(WakeSourceBit::LoraPacketReceived);
        plan.highPins = kRadio;
    }
    return plan;
}

void TDeckPowerSupervisor::RecordWake(const TDeckWakePlan& plan, std::uint32_t cause,
                                      foundation::MonotonicTime started,
                                      foundation::MonotonicTime ended) noexcept
{
    const auto pins = m_power.Stats().lastWakePins;
    const auto source = (pins & kClick)                      ? WakeSource::Trackball
                        : (pins & kTouch)                    ? WakeSource::TouchPanel
                        : (pins & kRadio)                    ? WakeSource::LoraPacketReceived
                        : (cause & esp::regs::kRtcWakeTimer) ? WakeSource::ScheduledSyncTimer
                                                             : WakeSource::Unknown;
    m_report.armed_sources = plan.sources;
    m_report.primary_source = source;
    m_report.sleep_entered_at = started;
    m_report.woke_at = ended;
    m_report.last_sleep_duration = ended - started;
    ++m_report.cumulative_wake_count;
    ++m_report.wake_counts_by_source[static_cast<unsigned>(source)];
    m_wakePollPending = source == WakeSource::ScheduledSyncTimer || source == WakeSource::Unknown;
    if (!m_report.should_illuminate_display())
        ++m_report.silent_background_wake_count;
}

void TDeckPowerSupervisor::FinishWakePoll(WakeSource input) noexcept
{
    if (!m_wakePollPending)
        return;
    m_wakePollPending = false;
    if (!api::power::is_human_interactive_wake(input) ||
        !m_report.armed_sources.has(api::power::wake_source_to_bit(input)))
        return;
    --m_report.silent_background_wake_count;
    --m_report.wake_counts_by_source[static_cast<unsigned>(m_report.primary_source)];
    ++m_report.wake_counts_by_source[static_cast<unsigned>(input)];
    m_report.primary_source = input;
}

std::uint32_t TDeckPowerSupervisor::TryEnterLightSleep(const pwr::PowerTargetState& target,
                                                       TDeckKernelRuntime* runtime,
                                                       bool touchAvailable) noexcept
{
    const auto plan = PlanWake(target, touchAvailable);
    if (!plan.timeoutMs)
        return 0U;
    if (IsSleepInhibited())
    {
        ++m_lightSleepInhibited;
        return 0U;
    }
    // A scheduler deadline can precede even the next keyboard poll.
    const auto budget =
        runtime ? runtime->DualCore().SleepBudgetMs(plan.timeoutMs) : plan.timeoutMs;
    if (!budget)
        return 0U;
    if (!m_storageClock.SyncWakeTimer().is_ok() ||
        (runtime && !runtime->ParkCore1ForSleep().is_ok()))
    {
        ++m_lightSleepInhibited;
        return 0U;
    }
    ++m_lightSleepAttempts;
    const auto now = [&]() noexcept {
        return foundation::MonotonicTime{m_storageClock.RtcAdapter().ReadMonotonicRtcUs() *
                                         1000ULL};
    };
    const auto start = now();
    const auto before = esp::HardwareBringup::Instance().MonotonicMs();
    const auto wake = m_power.EnterLightSleep(budget, plan.lowPins, plan.highPins, true);
    if (wake)
    {
        RecordWake(plan, wake, start, now());
        esp::HardwareBringup::Instance().AccountSleep(
            before, static_cast<std::uint32_t>(m_report.last_sleep_duration.milliseconds()));
    }
    if (runtime)
        runtime->ResumeCore1AfterSleep();
    return wake;
}

void TDeckPowerSupervisor::HookPreCutoffSync(void* ctx) noexcept
{
    auto* self = static_cast<TDeckPowerSupervisor*>(ctx);
    ++self->m_preCutoffFlushes;
    self->Flush();
}

} // namespace gbx::system_image
