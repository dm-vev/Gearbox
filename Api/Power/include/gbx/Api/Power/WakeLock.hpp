/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiPower
 * File:   WakeLock.hpp
 *
 * Layer 2 battery, charger, communication profile, and wake-lock API header for wake lock.
 * Primary types: WakeLockIdTag, WakeLockDomain, WakeLockConfig, WakeLockLeaseInfo.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::power {

inline constexpr std::string_view kWakeLockServiceName = "gbx.power.wake_lock";
inline constexpr ipc::ProtocolId kWakeLockProtocol =
    ipc::protocol_id_from_name(kWakeLockServiceName);

struct WakeLockIdTag {};
using WakeLockId = foundation::StrongId<WakeLockIdTag, std::uint64_t>;

// Fine-grained hardware power rail & sleep inhibitor domains on the LilyGO T-Deck Plus.
enum class WakeLockDomain : std::uint8_t {
  CpuCompute = 0U,      // Inhibits tickless Light Sleep while completing bounded CPU work
  DisplayActive = 1U,   // Keeps ST7789 IPS TFT panel illuminated at active profile brightness
  DisplayDim = 2U,      // Permits dimming while preventing full display blanking (e.g. HUD/clock)
  WifiRadioHold = 3U,   // Holds 2.4 GHz Wi-Fi station up during active SSH, sync, or download
  HighSpeedSpi = 4U,    // Locks APB/SPI DMA clock during burst microSD, SX1262, or display transfers
  AudioPlayback = 5U,   // Sustains I2S DMA + audio codec rail while screen is dark for music/voice
};

inline constexpr std::size_t kWakeLockDomainCount = 6U;

[[nodiscard]] constexpr std::string_view wake_lock_domain_name(WakeLockDomain target_domain) noexcept {
  switch (target_domain) {
    case WakeLockDomain::CpuCompute:
      return "CpuCompute";
    case WakeLockDomain::DisplayActive:
      return "DisplayActive";
    case WakeLockDomain::DisplayDim:
      return "DisplayDim";
    case WakeLockDomain::WifiRadioHold:
      return "WifiRadioHold";
    case WakeLockDomain::HighSpeedSpi:
      return "HighSpeedSpi";
    case WakeLockDomain::AudioPlayback:
      return "AudioPlayback";
  }
  return "Unknown";
}

// Mandatory lease TTL bounds protecting the 2000 mAh LiPo battery against runaway or wedged tasks.
// Infinite wake locks are architecturally impossible: every lease must specify a finite TTL in
// `[kMinWakeLockLeaseTtl, kMaxWakeLockLeaseTtl]` and explicitly call `renew()` for sustained work.
inline constexpr foundation::Duration kMinWakeLockLeaseTtl =
    foundation::Duration::from_milliseconds(100);
inline constexpr foundation::Duration kDefaultWakeLockLeaseTtl =
    foundation::Duration::from_seconds(30);
inline constexpr foundation::Duration kMaxWakeLockLeaseTtl =
    foundation::Duration::from_seconds(300);

// Fluent configuration builder validating wake-lock domain, diagnostic attribution tag, and TTL.
class WakeLockConfig {
 public:
  static constexpr std::size_t kMaxReasonTagBytes = 31U;

  constexpr WakeLockConfig() noexcept = default;

  WakeLockConfig(WakeLockDomain target_domain, std::string_view reason_label,
                 foundation::Duration requested_ttl = kDefaultWakeLockLeaseTtl) noexcept
      : domain_(target_domain), lease_ttl_(requested_ttl) {
    reason_fits_ = reason_tag_.assign(reason_label);
  }

  constexpr WakeLockConfig& with_domain(WakeLockDomain target_domain) noexcept {
    domain_ = target_domain;
    return *this;
  }

  WakeLockConfig& with_reason(std::string_view reason_label) noexcept {
    reason_fits_ = reason_tag_.assign(reason_label);
    return *this;
  }

  constexpr WakeLockConfig& with_lease_ttl(foundation::Duration requested_ttl) noexcept {
    lease_ttl_ = requested_ttl;
    return *this;
  }

  [[nodiscard]] constexpr WakeLockDomain domain() const noexcept { return domain_; }
  [[nodiscard]] std::string_view reason() const noexcept { return reason_tag_.view(); }
  [[nodiscard]] constexpr foundation::Duration lease_ttl() const noexcept { return lease_ttl_; }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (static_cast<std::uint8_t>(domain_) >= kWakeLockDomainCount) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (!reason_fits_ || reason_tag_.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (lease_ttl_.is_infinite() || lease_ttl_ < kMinWakeLockLeaseTtl ||
        lease_ttl_ > kMaxWakeLockLeaseTtl) {
      return foundation::StatusCode::OutOfRange;
    }
    return foundation::Status::ok();
  }

 private:
  WakeLockDomain domain_{WakeLockDomain::CpuCompute};
  foundation::Duration lease_ttl_{kDefaultWakeLockLeaseTtl};
  foundation::StaticString<kMaxReasonTagBytes> reason_tag_{};
  bool reason_fits_{false};
};

// Snapshot of an active bounded wake-lock lease.
struct WakeLockLeaseInfo {
  WakeLockId lock_id{};
  WakeLockDomain domain{WakeLockDomain::CpuCompute};
  foundation::MonotonicTime acquired_at{};
  foundation::MonotonicTime expires_at{};
  std::uint32_t renewal_count{0U};
  foundation::StaticString<WakeLockConfig::kMaxReasonTagBytes> reason_tag{};

  [[nodiscard]] constexpr bool is_expired_at(foundation::MonotonicTime current_time) const noexcept {
    return current_time >= expires_at;
  }

  [[nodiscard]] constexpr foundation::Duration remaining_at(
      foundation::MonotonicTime current_time) const noexcept {
    if (current_time >= expires_at) {
      return foundation::Duration::zero();
    }
    return expires_at - current_time;
  }
};

// Move-only RAII wake-lock lease backed by a process-owned `system::DescriptorHandle`.
//
// Two independent battery-protection invariants apply simultaneously:
//   1. Bounded Lease TTL: If an application hangs without calling `renew()`, the power arbiter
//      reclaims the wake lock automatically once `expires_at()` is reached (`<= 300 s`).
//   2. Kernel Handle Ownership: If an application exits or faults, closing its process handle table
//      destroys `lease_handle_` immediately in O(1), releasing the wake lock with zero delay.
class WakeLock {
 public:
  static constexpr ipc::MethodOrdinal kMethodAcquireLease = 1U;

  WakeLock() noexcept = default;

  WakeLock(system::DescriptorHandle owned_lease_handle, const WakeLockLeaseInfo& initial_info) noexcept
      : lease_handle_(std::move(owned_lease_handle)), info_(initial_info) {}

  WakeLock(const WakeLock&) = delete;
  WakeLock& operator=(const WakeLock&) = delete;

  WakeLock(WakeLock&& other) noexcept
      : lease_handle_(std::move(other.lease_handle_)), info_(other.info_) {
    other.info_.lock_id = WakeLockId::invalid();
  }

  WakeLock& operator=(WakeLock&& other) noexcept {
    if (this != &other) {
      (void)release();
      lease_handle_ = std::move(other.lease_handle_);
      info_ = other.info_;
      other.info_.lock_id = WakeLockId::invalid();
    }
    return *this;
  }

  ~WakeLock() noexcept { (void)release(); }

  // Requires `ServiceCapability::PowerWakeLock` in the calling process's security profile.
  [[nodiscard]] static foundation::Expected<WakeLock> acquire(
      const WakeLockConfig& config) noexcept;

  [[nodiscard]] static foundation::Expected<WakeLock> acquire(
      WakeLockDomain target_domain, std::string_view reason_label,
      foundation::Duration requested_ttl = kDefaultWakeLockLeaseTtl) noexcept {
    return acquire(WakeLockConfig{target_domain, reason_label, requested_ttl});
  }

  // Non-blocking WaitSet-driven C++20 coroutine wake-lock lease acquisition.
  [[nodiscard]] static coroutines::Task<foundation::Expected<WakeLock>> async_acquire(
      WakeLockConfig config, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    const foundation::Status valid_st = config.validate();
    if (!valid_st.is_ok()) {
      co_return foundation::unexpected(valid_st);
    }

    auto dir = ipc::ServiceDirectory::connect(foundation::Deadline::immediate());
    if (!dir.has_value()) {
      co_return foundation::unexpected(dir.error());
    }
    auto endpoint_res = co_await dir.value().async_connect_service(
        kWakeLockServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!endpoint_res.has_value()) {
      co_return foundation::unexpected(endpoint_res.error());
    }

    ipc::RpcClient rpc{std::move(endpoint_res).value(), kWakeLockProtocol};
    ipc::InlineMessageWriter<96U> req{};
    (void)req.write_u8(static_cast<std::uint8_t>(config.domain()));
    (void)req.write_duration(config.lease_ttl());
    (void)req.write_string(config.reason());

    ipc::InlineMessageReceiveBuffer<96U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status call_st =
        co_await rpc.async_call(kMethodAcquireLease, req, rep, deadline, executor);
    if (!call_st.is_ok()) {
      co_return foundation::unexpected(call_st);
    }

    const auto raw_id = rep.read_u64();
    const auto acq_at = rep.read_monotonic_time();
    const auto exp_at = rep.read_monotonic_time();
    const auto h_slot = rep.read_u16();
    if (!raw_id.has_value() || !acq_at.has_value() || !exp_at.has_value() || !h_slot.has_value() ||
        raw_id.value() == 0ULL) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    auto lease_h = rep.take_handle(h_slot.value());
    if (!lease_h.has_value()) {
      co_return foundation::unexpected(lease_h.error());
    }

    WakeLockLeaseInfo lease_info{};
    lease_info.lock_id = WakeLockId{raw_id.value()};
    lease_info.domain = config.domain();
    lease_info.acquired_at = acq_at.value();
    lease_info.expires_at = exp_at.value();
    lease_info.renewal_count = 0U;
    (void)lease_info.reason_tag.assign(config.reason());
    co_return WakeLock{std::move(lease_h).value(), lease_info};
  }

  [[nodiscard]] bool is_held() const noexcept {
    return lease_handle_.is_valid() && info_.lock_id.is_valid();
  }

  [[nodiscard]] explicit operator bool() const noexcept { return is_held(); }

  [[nodiscard]] bool is_active_now() const noexcept {
    return is_held() && !info_.is_expired_at(system::SystemClock::now_monotonic());
  }

  [[nodiscard]] WakeLockId id() const noexcept { return info_.lock_id; }
  [[nodiscard]] WakeLockDomain domain() const noexcept { return info_.domain; }
  [[nodiscard]] std::string_view reason() const noexcept { return info_.reason_tag.view(); }
  [[nodiscard]] foundation::MonotonicTime acquired_at() const noexcept { return info_.acquired_at; }
  [[nodiscard]] foundation::MonotonicTime expires_at() const noexcept { return info_.expires_at; }
  [[nodiscard]] std::uint32_t renewal_count() const noexcept { return info_.renewal_count; }
  [[nodiscard]] const WakeLockLeaseInfo& lease_info() const noexcept { return info_; }
  [[nodiscard]] system::BorrowedHandle lease_handle() const noexcept {
    return lease_handle_.borrow();
  }

  [[nodiscard]] foundation::Duration remaining_ttl(
      foundation::MonotonicTime reference_now) const noexcept {
    if (!is_held()) {
      return foundation::Duration::zero();
    }
    return info_.remaining_at(reference_now);
  }

  // Extends the active wake-lock lease by `extension_ttl` from current monotonic time.
  // Rejects infinite or out-of-range durations (`[100 ms, 300 s]`).
  [[nodiscard]] foundation::Status renew(
      foundation::Duration extension_ttl = kDefaultWakeLockLeaseTtl) noexcept;

  // Non-blocking WaitSet-driven coroutine renewal suspending on `WaitSignal::Writable | User0`
  // if the lease control channel is momentarily backpressured.
  [[nodiscard]] coroutines::Task<foundation::Status> async_renew(
      foundation::Duration extension_ttl = kDefaultWakeLockLeaseTtl,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    if (!is_held()) {
      co_return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    if (extension_ttl.is_infinite() || extension_ttl < kMinWakeLockLeaseTtl ||
        extension_ttl > kMaxWakeLockLeaseTtl) {
      co_return foundation::Status{foundation::StatusCode::OutOfRange};
    }

    const system::SignalMask ready_mask = system::WaitSignal::Writable | system::WaitSignal::User0 |
                                          system::WaitSignal::PeerClosed |
                                          system::WaitSignal::Error;
    for (;;) {
      foundation::MonotonicTime updated_expiry{};
      const foundation::Status st = try_renew_nonblocking_raw(
          lease_handle_.borrow(), info_.lock_id, extension_ttl, updated_expiry);
      if (st.is_ok()) {
        info_.expires_at = updated_expiry;
        ++info_.renewal_count;
        co_return foundation::Status::ok();
      }
      if (st.code() != foundation::StatusCode::WouldBlock &&
          st.code() != foundation::StatusCode::QueueFull &&
          st.code() != foundation::StatusCode::Busy) {
        co_return st;
      }

      const auto ready = co_await system::async_wait_handle_once(
          lease_handle_.borrow(), ready_mask, deadline, executor);
      if (!ready.has_value()) {
        co_return ready.error();
      }
      if (ready.value().is_peer_closed()) {
        co_return foundation::Status{foundation::StatusCode::PeerClosed};
      }
    }
  }

  // Explicitly drops the wake-lock lease immediately without waiting for TTL expiration.
  foundation::Status release() noexcept {
    info_.lock_id = WakeLockId::invalid();
    info_.expires_at = foundation::MonotonicTime{};
    return lease_handle_.reset();
  }

 private:
  [[nodiscard]] static foundation::Status try_renew_nonblocking_raw(
      system::BorrowedHandle active_lease_handle, WakeLockId lock_id,
      foundation::Duration extension_ttl, foundation::MonotonicTime& out_updated_expiry) noexcept;

  system::DescriptorHandle lease_handle_{};
  WakeLockLeaseInfo info_{};
};

static_assert(kMinWakeLockLeaseTtl.milliseconds() == 100);
static_assert(kDefaultWakeLockLeaseTtl.milliseconds() == 30'000);
static_assert(kMaxWakeLockLeaseTtl.milliseconds() == 300'000);

}  // namespace gbx::api::power
