/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiPower
 * File:   WakeReasonReport.hpp
 *
 * Layer 2 battery, charger, communication profile, and wake-lock API header for wake reason report.
 * Primary types: WakeSource, WakeSourceBit, WakeReasonReport.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Power/SleepState.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::power {

// Hardware interrupt and RTC timer wakeup triggers supported on LilyGO T-Deck Plus.
enum class WakeSource : std::uint8_t {
  Unknown = 0U,
  PhysicalKeyboard = 1U,     // I2C QWERTY matrix interrupt
  Trackball = 2U,            // Optical trackball pulse or center click GPIO
  TouchPanel = 3U,           // GT911 capacitive touch INT pin
  LoraPacketReceived = 4U,   // Semtech SX1262 DIO1 RX-done / CAD-detected interrupt
  ScheduledSyncTimer = 5U,   // Periodic RTC burst-sync / alarm timer
  UsbCableEvent = 6U,        // USB-C VBUS insertion or removal edge
  PowerSwitch = 7U,          // Chassis side / boot wake button
};

inline constexpr std::size_t kWakeSourceCount = 8U;

enum class WakeSourceBit : std::uint32_t {
  None = 0U,
  PhysicalKeyboard = (1U << static_cast<std::uint8_t>(WakeSource::PhysicalKeyboard)),
  Trackball = (1U << static_cast<std::uint8_t>(WakeSource::Trackball)),
  TouchPanel = (1U << static_cast<std::uint8_t>(WakeSource::TouchPanel)),
  LoraPacketReceived = (1U << static_cast<std::uint8_t>(WakeSource::LoraPacketReceived)),
  ScheduledSyncTimer = (1U << static_cast<std::uint8_t>(WakeSource::ScheduledSyncTimer)),
  UsbCableEvent = (1U << static_cast<std::uint8_t>(WakeSource::UsbCableEvent)),
  PowerSwitch = (1U << static_cast<std::uint8_t>(WakeSource::PowerSwitch)),
};

using WakeSourceMask = foundation::Flags<WakeSourceBit>;

[[nodiscard]] constexpr WakeSourceMask operator|(WakeSourceBit lhs, WakeSourceBit rhs) noexcept {
  return WakeSourceMask{lhs} | WakeSourceMask{rhs};
}

[[nodiscard]] constexpr WakeSourceBit wake_source_to_bit(WakeSource source) noexcept {
  if (source == WakeSource::Unknown ||
      static_cast<std::uint8_t>(source) >= kWakeSourceCount) {
    return WakeSourceBit::None;
  }
  return static_cast<WakeSourceBit>(1U << static_cast<std::uint8_t>(source));
}

// Human-driven wakes illuminate the ST7789 display; radio/timer wakes execute silently with the
// panel powered off so background LoRa packets and periodic sync bursts save maximum battery.
[[nodiscard]] constexpr bool is_human_interactive_wake(WakeSource source) noexcept {
  switch (source) {
    case WakeSource::PhysicalKeyboard:
    case WakeSource::Trackball:
    case WakeSource::TouchPanel:
    case WakeSource::UsbCableEvent:
    case WakeSource::PowerSwitch:
      return true;
    case WakeSource::Unknown:
    case WakeSource::LoraPacketReceived:
    case WakeSource::ScheduledSyncTimer:
      return false;
  }
  return false;
}

[[nodiscard]] constexpr std::string_view wake_source_name(WakeSource source) noexcept {
  switch (source) {
    case WakeSource::Unknown:
      return "Unknown";
    case WakeSource::PhysicalKeyboard:
      return "PhysicalKeyboard";
    case WakeSource::Trackball:
      return "Trackball";
    case WakeSource::TouchPanel:
      return "TouchPanel";
    case WakeSource::LoraPacketReceived:
      return "LoraPacketReceived";
    case WakeSource::ScheduledSyncTimer:
      return "ScheduledSyncTimer";
    case WakeSource::UsbCableEvent:
      return "UsbCableEvent";
    case WakeSource::PowerSwitch:
      return "PowerSwitch";
  }
  return "Unknown";
}

// Attribution and residency telemetry recorded upon resuming from Light or Deep Sleep.
struct WakeReasonReport {
  WakeSource primary_source{WakeSource::Unknown};
  WakeSourceMask armed_sources{};
  SystemPowerState resumed_from_state{SystemPowerState::LightSleepPsramRetained};
  foundation::MonotonicTime sleep_entered_at{};
  foundation::MonotonicTime woke_at{};
  foundation::Duration last_sleep_duration{foundation::Duration::zero()};
  std::uint64_t cumulative_wake_count{0ULL};
  std::uint64_t silent_background_wake_count{0ULL};
  std::array<std::uint32_t, kWakeSourceCount> wake_counts_by_source{};

  [[nodiscard]] constexpr bool should_illuminate_display() const noexcept {
    return is_human_interactive_wake(primary_source);
  }

  [[nodiscard]] constexpr std::uint32_t wake_count_for(WakeSource source) const noexcept {
    const auto idx = static_cast<std::size_t>(source);
    return (idx < kWakeSourceCount) ? wake_counts_by_source[idx] : 0U;
  }

  [[nodiscard]] constexpr bool operator==(const WakeReasonReport&) const noexcept = default;
};

static_assert(is_human_interactive_wake(WakeSource::PhysicalKeyboard));
static_assert(!is_human_interactive_wake(WakeSource::LoraPacketReceived));
static_assert(!is_human_interactive_wake(WakeSource::ScheduledSyncTimer));

}  // namespace gbx::api::power
