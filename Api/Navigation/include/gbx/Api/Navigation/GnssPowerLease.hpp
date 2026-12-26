/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   GnssPowerLease.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for gnss power lease.
 * Primary types: TrackingMode, GnssLeaseIdTag, GnssHardwarePowerReport, GnssPowerLease.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::navigation {

// Per `PRODUCT_VISION.md` §5: the u-blox GNSS receiver is NEVER kept powered in the background
// unless an application explicitly holds an active `GnssPowerLease` (Maps view or active GPX track
// recorder). When the last lease drops, hardware load-switch cuts GNSS rail to **0 mA**.
enum class TrackingMode : std::uint8_t {
  Continuous1Hz = 0,     // Standard 1 Hz walking/city navigation (~22 mA)
  HighRate5Hz = 1,       // Fast 5 Hz vehicle/cycling heading responsiveness (~28 mA)
  OutdoorCyclicEco = 2,  // u-blox Super-E cyclic tracking for all-day expedition logging (~7 mA)
};

struct GnssLeaseIdTag {};
using GnssLeaseId = foundation::StrongId<GnssLeaseIdTag, std::uint64_t>;

struct GnssHardwarePowerReport {
  bool rail_powered_on{false};
  std::uint8_t active_lease_holders{0U};
  TrackingMode effective_tracking_mode{TrackingMode::Continuous1Hz};
  std::uint32_t cumulative_on_time_seconds{0U};
};

// Move-only RAII power lease backed by a kernel-tracked `system::DescriptorHandle`.
// Even if the holding `.gbx` application faults or exits abruptly, kernel handle teardown notifies
// the GNSS service immediately so the u-blox module never leaks battery current.
class GnssPowerLease {
 public:
  static constexpr std::size_t kMaxConsumerLabelBytes = 31U;

  GnssPowerLease() noexcept = default;

  GnssPowerLease(GnssLeaseId id, TrackingMode mode, system::DescriptorHandle kernel_lease_token,
                 std::string_view consumer_label = {}) noexcept
      : lease_id_(id),
        mode_(mode),
        lease_token_(std::move(kernel_lease_token)) {
    (void)consumer_label_.assign(consumer_label);
  }

  GnssPowerLease(const GnssPowerLease&) = delete;
  GnssPowerLease& operator=(const GnssPowerLease&) = delete;

  GnssPowerLease(GnssPowerLease&& other) noexcept
      : lease_id_(std::exchange(other.lease_id_, GnssLeaseId::invalid())),
        mode_(other.mode_),
        lease_token_(std::move(other.lease_token_)),
        consumer_label_(other.consumer_label_) {
    other.consumer_label_.clear();
  }

  GnssPowerLease& operator=(GnssPowerLease&& other) noexcept {
    if (this != &other) {
      (void)release();
      lease_id_ = std::exchange(other.lease_id_, GnssLeaseId::invalid());
      mode_ = other.mode_;
      lease_token_ = std::move(other.lease_token_);
      consumer_label_ = other.consumer_label_;
      other.consumer_label_.clear();
    }
    return *this;
  }

  ~GnssPowerLease() noexcept { (void)release(); }

  [[nodiscard]] bool is_active() const noexcept {
    return lease_id_.is_valid() && lease_token_.is_valid();
  }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }

  [[nodiscard]] GnssLeaseId lease_id() const noexcept { return lease_id_; }
  [[nodiscard]] TrackingMode tracking_mode() const noexcept { return mode_; }
  [[nodiscard]] std::string_view consumer_label() const noexcept { return consumer_label_.view(); }
  [[nodiscard]] system::BorrowedHandle token_handle() const noexcept {
    return lease_token_.borrow();
  }

  // Updates the requested `TrackingMode` on an already-held power lease without power-glitching.
  [[nodiscard]] foundation::Status set_tracking_mode(TrackingMode new_mode) noexcept;

  // Explicitly drops the lease; powers off u-blox GNSS to 0 mA if no sibling leases remain.
  foundation::Status release() noexcept {
    lease_id_ = GnssLeaseId::invalid();
    consumer_label_.clear();
    return lease_token_.reset();
  }

 private:
  GnssLeaseId lease_id_{};
  TrackingMode mode_{TrackingMode::Continuous1Hz};
  system::DescriptorHandle lease_token_{};
  foundation::StaticString<kMaxConsumerLabelBytes> consumer_label_{};
};

}  // namespace gbx::api::navigation
