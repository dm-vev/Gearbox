/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Architecture Interfaces)
 * Module: GbxKernelArchitecture
 * File:   ArchitectureClock.hpp
 *
 * Portable interface for monotonic/boottime clocks, UTC RTC wall time,
 * tickless one-shot timer comparators, dynamic CPU frequency scaling, and
 * Light/Deep Sleep RTC wakeup configuration. Zero heap allocation.
 */

#pragma once

#include <cstdint>

#include "gbx/Kernel/Abi/Core/Clock.h"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::kernel::architecture {

/// Bit flags identifying hardware wakeup sources supported by the RTC sleep domain.
enum class RtcWakeSourceBit : std::uint32_t {
  None = 0U,
  RtcTimer = 1U << 0,
  Ext0SingleGpio = 1U << 1,
  Ext1GpioMask = 1U << 2,
  GlitchlessDigitalGpio = 1U << 3,
  UartRxEdge = 1U << 4,
  UsbVbusOrResume = 1U << 5,
  TouchSensor = 1U << 6,
  UlpCoprocessor = 1U << 7,
};
using RtcWakeSourceMask = foundation::Flags<RtcWakeSourceBit>;

/// Sleep wakeup policy and retention flags applied before entering RTC sleep.
struct RtcWakeupConfiguration {
  RtcWakeSourceMask enabled_sources{};
  foundation::Duration timer_sleep_duration{foundation::Duration::infinite()};
  std::uint8_t ext0_gpio_pin{0};
  bool ext0_wake_on_high{true};
  std::uint64_t ext1_gpio_bitmask{0};
  bool ext1_wake_on_any_high{true};
  bool retain_external_psram{true};
  bool retain_peripheral_power_domain{true};
};

/// Diagnostic report describing the trigger cause and duration of the last sleep cycle.
struct RtcWakeupReport {
  RtcWakeSourceMask triggered_sources{};
  std::uint64_t ext1_triggered_gpio_bitmask{0};
  foundation::Duration elapsed_sleep_duration{foundation::Duration::zero()};
  std::uint32_t calibrated_rtc_slow_clock_hz{136'000U};
  std::uint32_t cumulative_sleep_entries{0};
};

/// Hardware-dependent high-resolution clock, CPU frequency governor, RTC wall-clock persistence,
/// tickless comparator, and Light/Deep Sleep RTC wakeup controller.
class IArchitectureClock {
 public:
  virtual ~IArchitectureClock() = default;

  [[nodiscard]] virtual foundation::MonotonicTime monotonic_now() const noexcept = 0;
  [[nodiscard]] virtual foundation::MonotonicTime boottime_now() const noexcept = 0;
  [[nodiscard]] virtual GbxWallTime wall_clock_utc() const noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_wall_clock_utc(
      const GbxWallTime& new_time) noexcept = 0;

  /// Arms hardware one-shot timer interrupt (and optional RTC Light Sleep wakeup).
  virtual void arm_tickless_timer(foundation::Deadline next_deadline,
                                  bool allow_sleep_wakeup) noexcept = 0;
  virtual void cancel_tickless_timer() noexcept = 0;

  /// Dynamic CPU PLL frequency scaling (e.g. high-performance <-> low-power idle).
  [[nodiscard]] virtual std::uint32_t cpu_frequency_hz() const noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_cpu_frequency_hz(
      std::uint32_t target_hz) noexcept = 0;

  /// Sub-millisecond deterministic hardware spin delay for peripheral reset/strapping sequences.
  virtual void busy_delay_microseconds(std::uint32_t microseconds) const noexcept = 0;

  /// RTC sleep wakeup domain configuration and slow oscillator calibration.
  [[nodiscard]] virtual foundation::Status configure_rtc_wakeup(
      const RtcWakeupConfiguration& wakeup_config) noexcept = 0;
  [[nodiscard]] virtual RtcWakeupReport last_wakeup_report() const noexcept = 0;
  [[nodiscard]] virtual foundation::Expected<std::uint32_t>
  calibrate_rtc_slow_oscillator() noexcept = 0;
};

}  // namespace gbx::kernel::architecture
