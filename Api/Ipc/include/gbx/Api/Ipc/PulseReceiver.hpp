/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   PulseReceiver.hpp
 *
 * Layer 2 inter-process messaging, RPC, pulse, and event-bus API header for pulse receiver.
 * Primary types: PulseSender, PulseReceiver.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "gbx/Api/Ipc/Pulse.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/AsyncEvent.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ScopeGuard.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::ipc {

// Move-only send-only capability handle targeting a `PulseReceiver` queue.
class PulseSender {
 public:
  PulseSender() noexcept = default;
  explicit PulseSender(system::DescriptorHandle sender_handle) noexcept
      : handle_(std::move(sender_handle)) {}

  PulseSender(const PulseSender&) = delete;
  PulseSender& operator=(const PulseSender&) = delete;
  PulseSender(PulseSender&&) noexcept = default;
  PulseSender& operator=(PulseSender&&) noexcept = default;
  ~PulseSender() noexcept = default;

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] system::DescriptorHandle release_handle() noexcept { return std::move(handle_); }

  [[nodiscard]] foundation::Status send(const Pulse& pulse) const noexcept;

  [[nodiscard]] foundation::Status send_user(
      std::uint16_t user_code, std::uint64_t value64 = 0ULL,
      std::uint8_t pulse_priority = Pulse::kInheritCallerPriority,
      PulseFlags pulse_flags = {}) const noexcept {
    const auto built = Pulse::make_user(user_code, value64, pulse_priority, pulse_flags);
    if (!built.has_value()) {
      return built.error();
    }
    return send(built.value());
  }

  [[nodiscard]] foundation::Expected<PulseSender> duplicate() const noexcept {
    auto dup = handle_.duplicate(system::HandleRight::Signal | system::HandleRight::Transfer |
                                 system::HandleRight::Duplicate);
    if (!dup.has_value()) {
      return foundation::unexpected(dup.error());
    }
    return PulseSender{std::move(dup.value())};
  }

 private:
  system::DescriptorHandle handle_{};
};

// Move-only RAII non-blocking and `WaitSet` / `EventLoop`-integrated priority pulse queue consumer.
class PulseReceiver {
 public:
  static constexpr std::uint32_t kDefaultQueueCapacity = 64U;

  PulseReceiver() noexcept = default;
  explicit PulseReceiver(system::DescriptorHandle port_handle) noexcept
      : handle_(std::move(port_handle)) {}

  PulseReceiver(const PulseReceiver&) = delete;
  PulseReceiver& operator=(const PulseReceiver&) = delete;
  PulseReceiver(PulseReceiver&&) noexcept = default;
  PulseReceiver& operator=(PulseReceiver&&) noexcept = default;
  ~PulseReceiver() noexcept = default;

  // Allocates a bounded priority-sorted kernel pulse receiver queue.
  [[nodiscard]] static foundation::Expected<PulseReceiver> create(
      std::uint32_t capacity_pulses = kDefaultQueueCapacity) noexcept;

  [[nodiscard]] static PulseReceiver adopt(system::DescriptorHandle port_handle) noexcept {
    return PulseReceiver{std::move(port_handle)};
  }

  [[nodiscard]] bool is_valid() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] system::DescriptorHandle release_handle() noexcept { return std::move(handle_); }

  // Mints a transferable send-only capability attenuated strictly to `Signal | Transfer | Duplicate`.
  [[nodiscard]] foundation::Expected<PulseSender> create_sender() const noexcept {
    auto dup = handle_.duplicate(system::HandleRight::Signal | system::HandleRight::Transfer |
                                 system::HandleRight::Duplicate);
    if (!dup.has_value()) {
      return foundation::unexpected(dup.error());
    }
    return PulseSender{std::move(dup.value())};
  }

  // Non-blocking pop of the highest-priority pending pulse (`StatusCode::QueueEmpty` if empty).
  [[nodiscard]] foundation::Expected<Pulse> try_pop() const noexcept;

  // Drains up to `out_pulses.size()` pending pulses in priority/FIFO order without blocking.
  [[nodiscard]] foundation::Expected<std::size_t> drain_batch(
      std::span<Pulse> out_pulses) const noexcept {
    if (!is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    std::size_t count = 0U;
    while (count < out_pulses.size()) {
      const auto next = try_pop();
      if (!next.has_value()) {
        if (next.error().code() == foundation::StatusCode::QueueEmpty) {
          break;
        }
        if (count > 0U) {
          break;
        }
        return foundation::unexpected(next.error());
      }
      out_pulses[count++] = next.value();
    }
    return count;
  }

  // Synchronous wait until at least one pulse arrives or `deadline` expires.
  [[nodiscard]] foundation::Expected<Pulse> wait_next(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Attaches this pulse queue to an external `WaitSet` observing `Readable | PeerClosed | Error`.
  [[nodiscard]] foundation::Status attach_to_wait_set(
      const system::WaitSet& wait_set, std::uint64_t registration_key,
      system::WaitTriggerMode trigger_mode = system::WaitTriggerMode::Level) const noexcept {
    return wait_set.attach(handle_.borrow(), registration_key,
                           system::SignalMask::channel_readable_or_closed(), trigger_mode);
  }

  // C++20 stackless coroutine consumer integrated with `system::EventLoop`:
  // fast-paths any already-queued pulse via `try_pop()`, otherwise suspends on `WaitSet` readiness.
  [[nodiscard]] coroutines::Task<foundation::Expected<Pulse>> async_next_pulse(
      system::EventLoop& event_loop,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }

    for (;;) {
      const auto immediate = try_pop();
      if (immediate.has_value()) {
        co_return immediate.value();
      }
      if (immediate.error().code() != foundation::StatusCode::QueueEmpty) {
        co_return foundation::unexpected(immediate.error());
      }

      const auto wait_res = co_await system::async_wait_handle_once(
          handle_.borrow(), system::SignalMask::channel_readable_or_closed(), deadline,
          &event_loop);
      if (!wait_res.has_value()) {
        co_return foundation::unexpected(wait_res.error());
      }
      if (wait_res.value().is_peer_closed() && !wait_res.value().is_readable()) {
        co_return foundation::unexpected(foundation::Status{foundation::StatusCode::PeerClosed});
      }
    }
  }

  [[nodiscard]] foundation::Expected<PulseQueueStats> query_stats() const noexcept;

 private:
  system::DescriptorHandle handle_{};
};

}  // namespace gbx::api::ipc
