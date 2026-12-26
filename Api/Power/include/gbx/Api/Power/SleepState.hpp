/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiPower
 * File:   SleepState.hpp
 *
 * Layer 2 battery, charger, communication profile, and wake-lock API header for sleep state.
 * Primary types: SystemPowerState, SleepInhibitorRecord, SleepInhibitorSummary.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Power/WakeLock.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::power {

// Whole-device power and low-power residency tiers on the ESP32-S3 T-Deck Plus communicator.
enum class SystemPowerState : std::uint8_t {
  Active = 0U,                  // Display illuminated, Core 0/1 executing interactive workloads
  DisplayDimmed = 1U,           // Idle warning stage: TFT backlight reduced prior to panel off
  TicklessIdle = 2U,            // Panel dark, cores clock-gated between interrupts, peripherals on
  LightSleepPsramRetained = 3U, // 8 MB Octal PSRAM self-refreshing, SX1262 DIO1 + keypad IRQ armed
  DeepSleepRtcOnly = 4U,        // PSRAM powered down (apps checkpointed to SD), RTC wakeup only
  CriticalBatteryShutdown = 5U, // LiPo brownout threshold reached; safe filesystem sync + poweroff
};

[[nodiscard]] constexpr bool retains_psram_contents(SystemPowerState power_state) noexcept {
  switch (power_state) {
    case SystemPowerState::Active:
    case SystemPowerState::DisplayDimmed:
    case SystemPowerState::TicklessIdle:
    case SystemPowerState::LightSleepPsramRetained:
      return true;
    case SystemPowerState::DeepSleepRtcOnly:
    case SystemPowerState::CriticalBatteryShutdown:
      return false;
  }
  return false;
}

[[nodiscard]] constexpr bool is_display_illuminated(SystemPowerState power_state) noexcept {
  return power_state == SystemPowerState::Active ||
         power_state == SystemPowerState::DisplayDimmed;
}

[[nodiscard]] constexpr bool is_hardware_sleep_state(SystemPowerState power_state) noexcept {
  return power_state == SystemPowerState::LightSleepPsramRetained ||
         power_state == SystemPowerState::DeepSleepRtcOnly;
}

[[nodiscard]] constexpr std::string_view system_power_state_name(
    SystemPowerState power_state) noexcept {
  switch (power_state) {
    case SystemPowerState::Active:
      return "Active";
    case SystemPowerState::DisplayDimmed:
      return "DisplayDimmed";
    case SystemPowerState::TicklessIdle:
      return "TicklessIdle";
    case SystemPowerState::LightSleepPsramRetained:
      return "LightSleepPsramRetained";
    case SystemPowerState::DeepSleepRtcOnly:
      return "DeepSleepRtcOnly";
    case SystemPowerState::CriticalBatteryShutdown:
      return "CriticalBatteryShutdown";
  }
  return "Unknown";
}

// Attribution record identifying a single live WakeLock currently inhibiting deeper sleep.
struct SleepInhibitorRecord {
  WakeLockId lock_id{};
  system::ProcessId holder_process_id{};
  WakeLockDomain domain{WakeLockDomain::CpuCompute};
  foundation::MonotonicTime expires_at{};
  foundation::StaticString<31U> holder_name{};
  foundation::StaticString<WakeLockConfig::kMaxReasonTagBytes> reason_tag{};
};

// Diagnostic summary of the current power tier, active WakeLock counts per domain, and top
// inhibitors preventing entry into `LightSleepPsramRetained` or `DeepSleepRtcOnly`.
struct SleepInhibitorSummary {
  static constexpr std::size_t kMaxSampledInhibitors = 8U;

  SystemPowerState current_state{SystemPowerState::Active};
  SystemPowerState deepest_permitted_state{SystemPowerState::LightSleepPsramRetained};
  std::uint16_t total_active_wake_locks{0U};
  std::array<std::uint16_t, kWakeLockDomainCount> active_locks_by_domain{};
  bool usb_power_inhibiting_sleep{false};
  bool lora_continuous_rx_holding_light_sleep{true};
  foundation::MonotonicTime next_scheduled_timer_wake{};
  std::uint8_t sampled_inhibitor_count{0U};
  std::array<SleepInhibitorRecord, kMaxSampledInhibitors> sampled_inhibitors{};

  [[nodiscard]] constexpr std::uint16_t active_locks_for(
      WakeLockDomain target_domain) const noexcept {
    const auto idx = static_cast<std::size_t>(target_domain);
    return (idx < kWakeLockDomainCount) ? active_locks_by_domain[idx] : 0U;
  }

  [[nodiscard]] constexpr bool can_enter_light_sleep() const noexcept {
    return static_cast<std::uint8_t>(deepest_permitted_state) >=
           static_cast<std::uint8_t>(SystemPowerState::LightSleepPsramRetained);
  }

  [[nodiscard]] constexpr bool can_enter_deep_sleep() const noexcept {
    return static_cast<std::uint8_t>(deepest_permitted_state) >=
           static_cast<std::uint8_t>(SystemPowerState::DeepSleepRtcOnly);
  }

  [[nodiscard]] std::span<const SleepInhibitorRecord> top_inhibitors() const noexcept {
    const std::size_t bounded = (sampled_inhibitor_count <= kMaxSampledInhibitors)
                                    ? sampled_inhibitor_count
                                    : kMaxSampledInhibitors;
    return std::span<const SleepInhibitorRecord>{sampled_inhibitors.data(), bounded};
  }
};

static_assert(retains_psram_contents(SystemPowerState::LightSleepPsramRetained));
static_assert(!retains_psram_contents(SystemPowerState::DeepSleepRtcOnly));
static_assert(is_display_illuminated(SystemPowerState::Active));
static_assert(!is_display_illuminated(SystemPowerState::TicklessIdle));

}  // namespace gbx::api::power
