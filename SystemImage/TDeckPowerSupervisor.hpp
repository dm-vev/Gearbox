/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckPowerSupervisor.hpp
 *
 * Coordinates `PowerGovernor`, `PowerControlEsp32S3` (DFS + RTC Light Sleep
 * with WakeLock gating), `BatteryAdcEsp32S3` (3.30 V pre-cutoff `SyncAllMounted()`
 * flush), and delayed `ConfirmActiveOtaSlot()` committing the active OTA slot
 * ONLY after Core 1 is running, `/flash` is mounted, the first ST7789 GDMA
 * frame succeeded with zero timeouts, and >= 5,000 ms healthy uptime elapsed.
 *
 * Invariants:
 *   - Light Sleep is strictly inhibited whenever any `WakeLock` bit is held.
 *   - `ConfirmActiveOtaSlot()` executes at most once per boot and never before
 *     every health gate is satisfied.
 */

#pragma once

#include <cstdint>

#include "TDeckStorageClock.hpp"
#include "gbx/Api/Power/WakeReasonReport.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/Esp32S3/BatteryAdcEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Environment/PowerProfileService/PowerGovernor.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::system_image
{

class TDeckKernelRuntime;

/// @brief WakeLock reasons that inhibit RTC Light Sleep entry while active.
enum class WakeLockFlag : std::uint32_t
{
    None = 0U,
    WifiBurst = 1U << 0U,
    AudioStream = 1U << 1U,
    UsbMsc = 1U << 2U,
    OtaUpdate = 1U << 3U,
    FlashOperation = 1U << 4U,
};

/// @brief Cumulative health gates required before confirming an unconfirmed OTA slot.
struct OtaHealthGates
{
    bool core1Running{false};
    bool flashMounted{false};
    bool firstFrameOk{false};
    std::uint32_t frameTimeouts{0U};
    std::uint64_t uptimeMs{0ULL};

    /// @brief Returns true iff every delayed-OTA-confirmation safety gate holds.
    [[nodiscard]] constexpr bool ReadyToConfirm(std::uint64_t minUptimeMs) const noexcept
    {
        return core1Running && flashMounted && firstFrameOk && frameTimeouts == 0U &&
               uptimeMs >= minUptimeMs;
    }
};

struct TDeckWakePlan
{
    api::power::WakeSourceMask sources{};
    std::uint64_t lowPins{};
    std::uint64_t highPins{};
    std::uint32_t timeoutMs{};
};

/// @brief Supervises DFS, WakeLock-gated RTC Light Sleep, 3.30 V flush, and delayed OTA confirm.
class TDeckPowerSupervisor
{
public:
    static constexpr std::uint64_t kOtaConfirmMinUptimeMs = 5000ULL;

    TDeckPowerSupervisor(bootloader::esp32s3::PowerControlEsp32S3& power,
                         bootloader::esp32s3::BatteryAdcEsp32S3& battery,
                         bootloader::BootMetadataStore& bootStore,
                         TDeckStorageClock& storageClock) noexcept;
    TDeckPowerSupervisor(const TDeckPowerSupervisor&) = delete;
    TDeckPowerSupervisor& operator=(const TDeckPowerSupervisor&) = delete;

    /// @brief Registers the 3.30 V battery pre-cutoff `SyncAllMounted()` flush callback.
    using Checkpoint = bool (*)(void*) noexcept;
    void Initialize(Checkpoint save = nullptr, void* ctx = nullptr) noexcept;
    [[nodiscard]] bootloader::esp32s3::BatteryReading SampleBattery() noexcept;
    [[nodiscard]] bool LastFlushSucceeded() const noexcept { return m_flushOk; }

    [[nodiscard]] static TDeckWakePlan
    PlanWake(const environment::power_profile_service::PowerTargetState& target,
             bool touchAvailable) noexcept;
    [[nodiscard]] const api::power::WakeReasonReport& LastWakeReport() const noexcept
    {
        return m_report;
    }
    // Attribute a timer poll that found a key to the keyboard, without counting a second wake.
    void FinishWakePoll(api::power::WakeSource input) noexcept;

    /// @brief Updates active `WakeLockFlag` bits (true sets, false clears).
    void SetWakeLock(WakeLockFlag flag, bool held) noexcept;

    /// @brief Returns true if any WakeLock currently inhibits Light Sleep.
    [[nodiscard]] bool IsSleepInhibited() const noexcept { return m_wakeLockMask != 0U; }

    /// @brief Returns the raw active WakeLock bitmask.
    [[nodiscard]] std::uint32_t WakeLockMask() const noexcept { return m_wakeLockMask; }

    /// @brief Evaluates delayed A/B OTA confirmation; commits slot strictly once all gates pass.
    /// @return True on the transition that committed the active OTA slot as healthy.
    [[nodiscard]] bool TryConfirmActiveOtaSlot(const OtaHealthGates& gates) noexcept;

    /// @brief Evaluates `PowerGovernor` policy for the current frame/loop tick.
    [[nodiscard]] environment::power_profile_service::PowerTargetState
    Evaluate(const environment::power_profile_service::PowerGovernorInputs& inputs) noexcept;

    /// @brief Arms `WallClockManager` wake timer, parks Core 1 if given, and enters Light Sleep.
    /// @return Wake cause bitmask (0 if sleep was skipped, inhibited, or Core 1 park timed out).
    [[nodiscard]] std::uint32_t
    TryEnterLightSleep(const environment::power_profile_service::PowerTargetState& target,
                       TDeckKernelRuntime* runtime = nullptr, bool touchAvailable = false) noexcept;

    [[nodiscard]] bool IsOtaConfirmed() const noexcept { return m_otaConfirmed; }
    [[nodiscard]] std::uint32_t PreCutoffFlushCount() const noexcept { return m_preCutoffFlushes; }
    [[nodiscard]] std::uint32_t LightSleepAttempts() const noexcept { return m_lightSleepAttempts; }
    [[nodiscard]] std::uint32_t LightSleepInhibitedCount() const noexcept
    {
        return m_lightSleepInhibited;
    }

private:
    void Flush() noexcept;
    void RecordWake(const TDeckWakePlan& plan, std::uint32_t cause,
                    foundation::MonotonicTime started, foundation::MonotonicTime ended) noexcept;
    static void HookPreCutoffSync(void* ctx) noexcept;

    bootloader::esp32s3::PowerControlEsp32S3& m_power;
    bootloader::esp32s3::BatteryAdcEsp32S3& m_battery;
    bootloader::BootMetadataStore& m_bootStore;
    TDeckStorageClock& m_storageClock;
    environment::power_profile_service::PowerGovernor m_governor{};
    std::uint32_t m_wakeLockMask{0U};
    std::uint32_t m_preCutoffFlushes{0U};
    std::uint32_t m_lightSleepAttempts{0U};
    std::uint32_t m_lightSleepInhibited{0U};
    bool m_otaConfirmed{false};
    api::power::WakeReasonReport m_report{};
    Checkpoint m_checkpoint{};
    void* m_checkpointContext{};
    bool m_flushOk{true};
    bool m_warned{};
    bool m_wakePollPending{};
};

} // namespace gbx::system_image
