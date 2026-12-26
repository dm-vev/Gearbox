/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   Pulse.hpp
 *
 * Layer 2 inter-process messaging, RPC, pulse, and event-bus API header for pulse.
 * Primary types: SystemPulseCode, PulseFlag, PulseFlags, Pulse.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "gbx/Api/System/Process.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::ipc {

// Kernel-reserved system pulse codes (`0x8000..0xFFFF`), unforgeable by user-space processes.
enum class SystemPulseCode : std::uint16_t {
  ClientUnblock = 0x8001U,
  PeerDisconnect = 0x8002U,
  ProcessDeath = 0x8003U,
  TimerExpired = 0x8004U,
  InterruptEvent = 0x8005U,
  MemoryPressure = 0x8006U,
  SystemSleepTransition = 0x8007U,
};

enum class PulseFlag : std::uint32_t {
  None = 0U,
  FromKernel = (1U << 0),
  FromInterrupt = (1U << 1),
  CoalesceByCode = (1U << 2),
  WakeFromLightSleep = (1U << 3),
};

class PulseFlags : public foundation::Flags<PulseFlag> {
 public:
  using Base = foundation::Flags<PulseFlag>;
  using Base::Base;

  constexpr PulseFlags() noexcept = default;
  constexpr PulseFlags(Base base_flags) noexcept : Base(base_flags) {}

  static constexpr PulseFlag None = PulseFlag::None;
  static constexpr PulseFlag FromKernel = PulseFlag::FromKernel;
  static constexpr PulseFlag FromInterrupt = PulseFlag::FromInterrupt;
  static constexpr PulseFlag CoalesceByCode = PulseFlag::CoalesceByCode;
  static constexpr PulseFlag WakeFromLightSleep = PulseFlag::WakeFromLightSleep;

  // Strips kernel-stamped provenance flags so user-space constructors cannot spoof kernel origin.
  [[nodiscard]] constexpr PulseFlags sanitized_for_user() const noexcept {
    PulseFlags copy = *this;
    copy.clear(PulseFlag::FromKernel);
    copy.clear(PulseFlag::FromInterrupt);
    return copy;
  }

  [[nodiscard]] constexpr PulseFlags operator|(PulseFlags rhs) const noexcept {
    return PulseFlags{static_cast<Base>(*this) | static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr PulseFlags operator&(PulseFlags rhs) const noexcept {
    return PulseFlags{static_cast<Base>(*this) & static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr PulseFlags operator~() const noexcept {
    return PulseFlags{~static_cast<Base>(*this)};
  }

  [[nodiscard]] constexpr bool operator==(const PulseFlags&) const noexcept = default;
};

[[nodiscard]] constexpr PulseFlags operator|(PulseFlag lhs, PulseFlag rhs) noexcept {
  return PulseFlags{lhs} | PulseFlags{rhs};
}

// Fixed 16-byte priority out-of-band notification packet delivered without blocking the sender.
struct alignas(8) Pulse {
  static constexpr std::uint8_t kInheritCallerPriority = 0xFFU;
  static constexpr std::uint8_t kMaxExplicitPriority = 31U;
  static constexpr std::uint16_t kInvalidCode = 0x0000U;
  static constexpr std::uint16_t kUserCodeMin = 0x0001U;
  static constexpr std::uint16_t kUserCodeMax = 0x7FFFU;
  static constexpr std::uint16_t kSystemCodeBase = 0x8000U;
  static constexpr std::uint32_t kKernelSenderProcessId = 0U;

  std::uint8_t priority{kInheritCallerPriority};
  std::uint8_t flags{0U};
  std::uint16_t code{kInvalidCode};
  std::uint32_t sender_process_id{kKernelSenderProcessId};
  std::uint64_t value64{0ULL};

  [[nodiscard]] static constexpr bool is_valid_user_code(std::uint16_t pulse_code) noexcept {
    return pulse_code >= kUserCodeMin && pulse_code <= kUserCodeMax;
  }

  // Constructs a validated user-space pulse (`0x0001 <= user_code <= 0x7FFF`).
  [[nodiscard]] static foundation::Expected<Pulse> make_user(
      std::uint16_t user_code, std::uint64_t payload_value = 0ULL,
      std::uint8_t pulse_priority = kInheritCallerPriority,
      PulseFlags pulse_flags = {}) noexcept {
    if (!is_valid_user_code(user_code)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (pulse_priority != kInheritCallerPriority && pulse_priority > kMaxExplicitPriority) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    Pulse p{};
    p.priority = pulse_priority;
    p.flags = static_cast<std::uint8_t>(pulse_flags.sanitized_for_user().bits());
    p.code = user_code;
    p.sender_process_id = kKernelSenderProcessId;  // Stamped by kernel on send
    p.value64 = payload_value;
    return p;
  }

  [[nodiscard]] static foundation::Expected<Pulse> make_coalesced(
      std::uint16_t user_code, std::uint64_t payload_value = 0ULL,
      std::uint8_t pulse_priority = kInheritCallerPriority) noexcept {
    return make_user(user_code, payload_value, pulse_priority,
                     PulseFlags{PulseFlag::CoalesceByCode});
  }

  [[nodiscard]] constexpr bool is_valid() const noexcept { return code != kInvalidCode; }

  [[nodiscard]] constexpr PulseFlags flag_set() const noexcept {
    return PulseFlags{static_cast<std::uint32_t>(flags)};
  }

  [[nodiscard]] constexpr bool is_system_pulse() const noexcept {
    return code >= kSystemCodeBase;
  }

  [[nodiscard]] constexpr bool is_user_pulse() const noexcept {
    return code >= kUserCodeMin && code <= kUserCodeMax;
  }

  [[nodiscard]] constexpr bool is_from_kernel() const noexcept {
    return flag_set().has(PulseFlag::FromKernel);
  }

  [[nodiscard]] constexpr bool is_from_interrupt() const noexcept {
    return flag_set().has(PulseFlag::FromInterrupt);
  }

  [[nodiscard]] constexpr bool is_coalesced() const noexcept {
    return flag_set().has(PulseFlag::CoalesceByCode);
  }

  [[nodiscard]] constexpr bool wakes_from_light_sleep() const noexcept {
    return flag_set().has(PulseFlag::WakeFromLightSleep);
  }

  [[nodiscard]] constexpr system::ProcessId sender_process() const noexcept {
    return system::ProcessId{sender_process_id};
  }

  [[nodiscard]] constexpr foundation::Optional<SystemPulseCode> system_code() const noexcept {
    if (!is_system_pulse() || !is_from_kernel()) {
      return foundation::kNullOpt;
    }
    switch (static_cast<SystemPulseCode>(code)) {
      case SystemPulseCode::ClientUnblock:
      case SystemPulseCode::PeerDisconnect:
      case SystemPulseCode::ProcessDeath:
      case SystemPulseCode::TimerExpired:
      case SystemPulseCode::InterruptEvent:
      case SystemPulseCode::MemoryPressure:
      case SystemPulseCode::SystemSleepTransition:
        return static_cast<SystemPulseCode>(code);
    }
    return foundation::kNullOpt;
  }

  [[nodiscard]] constexpr bool operator==(const Pulse&) const noexcept = default;
};

// Bounded kernel pulse queue telemetry snapshot.
struct PulseQueueStats {
  std::uint32_t capacity_pulses{0};
  std::uint32_t queued_pulses{0};
  std::uint32_t peak_queued_pulses{0};
  std::uint64_t total_enqueued_pulses{0};
  std::uint64_t total_dequeued_pulses{0};
  std::uint64_t coalesced_pulses{0};
  std::uint64_t dropped_overflow_pulses{0};
};

static_assert(sizeof(Pulse) == 16U);
static_assert(alignof(Pulse) == 8U);
static_assert(std::is_trivially_copyable_v<Pulse>);
static_assert(std::is_standard_layout_v<Pulse>);
static_assert(offsetof(Pulse, priority) == 0U);
static_assert(offsetof(Pulse, flags) == 1U);
static_assert(offsetof(Pulse, code) == 2U);
static_assert(offsetof(Pulse, sender_process_id) == 4U);
static_assert(offsetof(Pulse, value64) == 8U);
static_assert(Pulse::is_valid_user_code(0x0042U));
static_assert(!Pulse::is_valid_user_code(0x0000U));
static_assert(!Pulse::is_valid_user_code(0x8001U));

}  // namespace gbx::api::ipc
