/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   Clock.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for clock.
 * Primary types: ClockKind, TimeSyncSource, UtcTimestamp, SystemClock.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstdint>
#include <limits>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::system {

// Hardware and kernel timebases exposed through the SystemClock Call Gate.
enum class ClockKind : std::uint8_t {
  Monotonic = 0,               // Active CPU execution uptime (pauses across deep sleep)
  BootTimeIncludingSleep = 1,  // Continuous monotonic time since cold boot including sleep
  WallUtc = 2,                 // Unix epoch UTC wall-clock time
  ProcessCpu = 3,              // Cumulative CPU execution time consumed by the calling process
  ThreadCpu = 4,               // Cumulative CPU execution time consumed by the calling thread
};

// Provenance and synchronization confidence of the kernel UTC wall clock.
enum class TimeSyncSource : std::uint8_t {
  Unsynced = 0,
  RtcBackup = 1,
  Manual = 2,
  ExternalRadio = 3,
  Network = 4,
  GnssPps = 5,
};

// Normalized Unix epoch UTC timestamp (`0 <= nanoseconds < 1'000'000'000`) paired with
// synchronization provenance and estimated clock drift in milliseconds.
struct UtcTimestamp {
  static constexpr std::int64_t kNanosecondsPerSecond = 1'000'000'000LL;
  static constexpr std::int64_t kNanosecondsPerMillisecond = 1'000'000LL;
  static constexpr std::int64_t kMillisecondsPerSecond = 1'000LL;

  std::int64_t unix_seconds{0};
  std::uint32_t nanoseconds{0};
  TimeSyncSource sync_source{TimeSyncSource::Unsynced};
  std::uint32_t drift_ms{0};

  [[nodiscard]] static constexpr UtcTimestamp epoch(
      TimeSyncSource source = TimeSyncSource::Unsynced) noexcept {
    return UtcTimestamp{0, 0U, source, 0U};
  }

  [[nodiscard]] static constexpr UtcTimestamp from_unix_seconds(
      std::int64_t seconds, TimeSyncSource source = TimeSyncSource::Manual,
      std::uint32_t estimated_drift_ms = 0U) noexcept {
    return UtcTimestamp{seconds, 0U, source, estimated_drift_ms};
  }

  [[nodiscard]] static constexpr UtcTimestamp from_unix_milliseconds(
      std::int64_t total_milliseconds, TimeSyncSource source = TimeSyncSource::Manual,
      std::uint32_t estimated_drift_ms = 0U) noexcept {
    std::int64_t sec = total_milliseconds / kMillisecondsPerSecond;
    std::int64_t rem_ms = total_milliseconds % kMillisecondsPerSecond;
    if (rem_ms < 0) {
      --sec;
      rem_ms += kMillisecondsPerSecond;
    }
    return UtcTimestamp{
        sec,
        static_cast<std::uint32_t>(rem_ms * kNanosecondsPerMillisecond),
        source,
        estimated_drift_ms,
    };
  }

  [[nodiscard]] static constexpr UtcTimestamp from_components_normalized(
      std::int64_t raw_seconds, std::int64_t raw_nanoseconds,
      TimeSyncSource source = TimeSyncSource::Manual,
      std::uint32_t estimated_drift_ms = 0U) noexcept {
    std::int64_t carry_sec = raw_nanoseconds / kNanosecondsPerSecond;
    std::int64_t rem_ns = raw_nanoseconds % kNanosecondsPerSecond;
    if (rem_ns < 0) {
      --carry_sec;
      rem_ns += kNanosecondsPerSecond;
    }
    std::int64_t final_sec = raw_seconds;
    if (carry_sec > 0 &&
        final_sec > std::numeric_limits<std::int64_t>::max() - carry_sec) {
      final_sec = std::numeric_limits<std::int64_t>::max();
      rem_ns = kNanosecondsPerSecond - 1;
    } else if (carry_sec < 0 &&
               final_sec < std::numeric_limits<std::int64_t>::min() - carry_sec) {
      final_sec = std::numeric_limits<std::int64_t>::min();
      rem_ns = 0;
    } else {
      final_sec += carry_sec;
    }
    return UtcTimestamp{
        final_sec,
        static_cast<std::uint32_t>(rem_ns),
        source,
        estimated_drift_ms,
    };
  }

  [[nodiscard]] constexpr bool is_normalized() const noexcept {
    return nanoseconds < static_cast<std::uint32_t>(kNanosecondsPerSecond);
  }

  [[nodiscard]] constexpr bool is_synchronized() const noexcept {
    return sync_source != TimeSyncSource::Unsynced;
  }

  [[nodiscard]] constexpr std::int64_t to_unix_milliseconds() const noexcept {
    const std::int64_t ms_part =
        static_cast<std::int64_t>(nanoseconds) / kNanosecondsPerMillisecond;
    if (unix_seconds >= 0 &&
        unix_seconds > (std::numeric_limits<std::int64_t>::max() - ms_part) /
                           kMillisecondsPerSecond) {
      return std::numeric_limits<std::int64_t>::max();
    }
    if (unix_seconds < 0 &&
        unix_seconds < std::numeric_limits<std::int64_t>::min() / kMillisecondsPerSecond) {
      return std::numeric_limits<std::int64_t>::min();
    }
    return (unix_seconds * kMillisecondsPerSecond) + ms_part;
  }

  [[nodiscard]] constexpr UtcTimestamp add(foundation::Duration delta) const noexcept {
    if (delta.is_infinite()) {
      return UtcTimestamp{
          std::numeric_limits<std::int64_t>::max(),
          static_cast<std::uint32_t>(kNanosecondsPerSecond - 1),
          sync_source,
          drift_ms,
      };
    }
    const std::int64_t delta_ns = delta.nanoseconds();
    const std::int64_t delta_sec = delta_ns / kNanosecondsPerSecond;
    const std::int64_t rem_ns = delta_ns % kNanosecondsPerSecond;
    std::int64_t base_sec = unix_seconds;
    if (delta_sec > 0 && base_sec > std::numeric_limits<std::int64_t>::max() - delta_sec) {
      return UtcTimestamp{
          std::numeric_limits<std::int64_t>::max(),
          static_cast<std::uint32_t>(kNanosecondsPerSecond - 1),
          sync_source,
          drift_ms,
      };
    }
    if (delta_sec < 0 && base_sec < std::numeric_limits<std::int64_t>::min() - delta_sec) {
      return UtcTimestamp{std::numeric_limits<std::int64_t>::min(), 0U, sync_source, drift_ms};
    }
    base_sec += delta_sec;
    return from_components_normalized(base_sec,
                                      static_cast<std::int64_t>(nanoseconds) + rem_ns,
                                      sync_source, drift_ms);
  }

  [[nodiscard]] constexpr UtcTimestamp subtract(foundation::Duration delta) const noexcept {
    if (delta.is_infinite()) {
      return UtcTimestamp{std::numeric_limits<std::int64_t>::min(), 0U, sync_source, drift_ms};
    }
    if (delta.nanoseconds() == std::numeric_limits<std::int64_t>::min()) {
      return UtcTimestamp{
          std::numeric_limits<std::int64_t>::max(),
          static_cast<std::uint32_t>(kNanosecondsPerSecond - 1),
          sync_source,
          drift_ms,
      };
    }
    return add(foundation::Duration::from_nanoseconds(-delta.nanoseconds()));
  }

  // Saturating duration `(this - earlier)` safe against 64-bit nanosecond overflow (~292 years).
  [[nodiscard]] constexpr foundation::Duration difference(
      const UtcTimestamp& earlier) const noexcept {
    constexpr std::int64_t kMaxSafeSeconds =
        (std::numeric_limits<std::int64_t>::max() / kNanosecondsPerSecond) - 2LL;
    if (unix_seconds >= earlier.unix_seconds) {
      const std::uint64_t sec_diff =
          static_cast<std::uint64_t>(unix_seconds) -
          static_cast<std::uint64_t>(earlier.unix_seconds);
      if (sec_diff > static_cast<std::uint64_t>(kMaxSafeSeconds)) {
        return foundation::Duration::infinite();
      }
      const std::int64_t ns_diff =
          (static_cast<std::int64_t>(sec_diff) * kNanosecondsPerSecond) +
          (static_cast<std::int64_t>(nanoseconds) -
           static_cast<std::int64_t>(earlier.nanoseconds));
      return foundation::Duration::from_nanoseconds(ns_diff);
    }

    const std::uint64_t sec_diff =
        static_cast<std::uint64_t>(earlier.unix_seconds) -
        static_cast<std::uint64_t>(unix_seconds);
    if (sec_diff > static_cast<std::uint64_t>(kMaxSafeSeconds)) {
      return foundation::Duration::from_nanoseconds(
          std::numeric_limits<std::int64_t>::min() + 1LL);
    }
    const std::int64_t ns_diff =
        -(static_cast<std::int64_t>(sec_diff) * kNanosecondsPerSecond) +
        (static_cast<std::int64_t>(nanoseconds) -
         static_cast<std::int64_t>(earlier.nanoseconds));
    return foundation::Duration::from_nanoseconds(ns_diff);
  }

  [[nodiscard]] constexpr UtcTimestamp operator+(foundation::Duration delta) const noexcept {
    return add(delta);
  }

  [[nodiscard]] constexpr UtcTimestamp operator-(foundation::Duration delta) const noexcept {
    return subtract(delta);
  }

  [[nodiscard]] constexpr foundation::Duration operator-(
      const UtcTimestamp& earlier) const noexcept {
    return difference(earlier);
  }

  [[nodiscard]] constexpr std::strong_ordering operator<=>(
      const UtcTimestamp& other) const noexcept {
    if (const auto sec_cmp = (unix_seconds <=> other.unix_seconds); sec_cmp != 0) {
      return sec_cmp;
    }
    return nanoseconds <=> other.nanoseconds;
  }

  [[nodiscard]] constexpr bool operator==(const UtcTimestamp& other) const noexcept {
    return unix_seconds == other.unix_seconds && nanoseconds == other.nanoseconds;
  }

  [[nodiscard]] constexpr bool equals_with_metadata(const UtcTimestamp& other) const noexcept {
    return (*this == other) && sync_source == other.sync_source && drift_ms == other.drift_ms;
  }
};

// Static interface to World0 hardware and kernel clocks via the System Call Gate.
class SystemClock {
 public:
  SystemClock() = delete;

  [[nodiscard]] static foundation::MonotonicTime now_monotonic() noexcept;
  [[nodiscard]] static foundation::MonotonicTime now_boottime() noexcept;
  [[nodiscard]] static foundation::Expected<UtcTimestamp> now_utc() noexcept;

  [[nodiscard]] static foundation::Expected<foundation::Duration> now_process_cpu() noexcept;
  [[nodiscard]] static foundation::Expected<foundation::Duration> now_thread_cpu() noexcept;
  [[nodiscard]] static foundation::Expected<foundation::Duration> read_clock(
      ClockKind kind) noexcept;

  // Requires `ClockSet` capability in the calling process's security profile.
  [[nodiscard]] static foundation::Status set_utc(const UtcTimestamp& timestamp) noexcept;

  [[nodiscard]] static foundation::Deadline deadline_after(
      foundation::Duration relative_delay) noexcept {
    return foundation::Deadline::after(now_monotonic(), relative_delay);
  }

  [[nodiscard]] static foundation::Deadline boottime_deadline_after(
      foundation::Duration relative_delay) noexcept {
    return foundation::Deadline::after(now_boottime(), relative_delay);
  }

  // Computes an absolute `Deadline` relative to the specified `ClockKind` timebase
  // (e.g. `BootTimeIncludingSleep` for `WakeFromSleep` RTC wakeup timers).
  [[nodiscard]] static foundation::Expected<foundation::Deadline> deadline_after_for_clock(
      ClockKind kind, foundation::Duration relative_delay) noexcept {
    if (relative_delay.nanoseconds() < 0) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (relative_delay.is_infinite()) {
      return foundation::Deadline::infinite();
    }
    if (kind == ClockKind::Monotonic) {
      return foundation::Deadline::after(now_monotonic(), relative_delay);
    }
    if (kind == ClockKind::BootTimeIncludingSleep) {
      return foundation::Deadline::after(now_boottime(), relative_delay);
    }
    const auto current = read_clock(kind);
    if (!current.has_value()) {
      return foundation::unexpected(current.error());
    }
    if (current.value().nanoseconds() < 0) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    const foundation::MonotonicTime base_ticks{
        static_cast<std::uint64_t>(current.value().nanoseconds())};
    return foundation::Deadline::after(base_ticks, relative_delay);
  }
};

static_assert(UtcTimestamp::from_unix_milliseconds(-1).unix_seconds == -1);
static_assert(UtcTimestamp::from_unix_milliseconds(-1).nanoseconds == 999'000'000U);
static_assert((UtcTimestamp::from_unix_seconds(10) +
               foundation::Duration::from_milliseconds(1500))
                  .unix_seconds == 11);

}  // namespace gbx::api::system
