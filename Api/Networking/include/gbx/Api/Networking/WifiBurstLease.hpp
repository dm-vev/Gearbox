/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   WifiBurstLease.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for wifi burst lease.
 * Primary types: WifiBurstLeaseIdTag, BurstPurpose, WifiBurstLeaseOptions, WifiBurstLeaseSnapshot.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Networking/Ipv4Address.hpp"
#include "gbx/Api/Networking/Ipv6Address.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

struct WifiBurstLeaseIdTag {};
using WifiBurstLeaseId = foundation::StrongId<WifiBurstLeaseIdTag, std::uint64_t>;

// Power-management intent classification for Gearbox6's On-Demand Burst Wi-Fi architecture
// (`PRODUCT_VISION.md` §5: Wi-Fi is NEVER held continuously on; LoRa SX1262 stays in microamp duty
// RX while ESP32-S3 Wi-Fi wakes strictly while at least one `WifiBurstLease` is alive!):
//   - `InteractiveAiOrSsh`: Immediate radio wake + DHCP association for user-driven AI chat, SSH
//     terminal, manual refresh, or map downloads.
//   - `BackgroundMailTelegramRssSync`: Coalesced background wakeup window! Multiple background
//     daemons (`Telegram` bridge sync, `IMAP/SMTP` outbox drain, `RSS` fetch, automatic backups)
//     coalesce into ONE shared Wi-Fi association burst instead of waking the 2.4 GHz radio 4
//     separate times, and are automatically vetoed under Nokia `Eco` or `Airplane` profiles!
//   - `LocalFileTransferServer`: Sustained high-throughput radio lease held while the user runs a
//     temporary local WebDAV / HTTP / SFTP PC file-transfer window.
enum class BurstPurpose : std::uint8_t {
  InteractiveAiOrSsh = 0,
  BackgroundMailTelegramRssSync = 1,
  LocalFileTransferServer = 2,
};

[[nodiscard]] constexpr std::string_view burst_purpose_name(BurstPurpose purpose) noexcept {
  switch (purpose) {
    case BurstPurpose::InteractiveAiOrSsh:
      return "InteractiveAiOrSsh";
    case BurstPurpose::BackgroundMailTelegramRssSync:
      return "BackgroundMailTelegramRssSync";
    case BurstPurpose::LocalFileTransferServer:
      return "LocalFileTransferServer";
  }
  return "Unknown";
}

struct WifiBurstLeaseOptions {
  static constexpr std::size_t kMaxRequesterTagBytes = 31U;
  static constexpr foundation::Duration kDefaultInteractiveWatchdogTtl =
      foundation::Duration::from_seconds(120);
  static constexpr foundation::Duration kDefaultBackgroundSyncWatchdogTtl =
      foundation::Duration::from_seconds(45);

  BurstPurpose purpose{BurstPurpose::InteractiveAiOrSsh};
  // Maximum time a `BackgroundMailTelegramRssSync` requester is willing to wait to coalesce with
  // other scheduled background sync tasks (`0` = wake radio immediately).
  foundation::Duration max_coalesce_delay{foundation::Duration::zero()};
  // Safety watchdog ceiling: if an application forgets to renew or hangs without crashing, the
  // daemon revokes the expired lease so a stuck task can never drain the 2000 mAh LiPo battery.
  foundation::Duration watchdog_ttl{kDefaultInteractiveWatchdogTtl};
  bool wait_for_routable_ip{true};
  foundation::StaticString<kMaxRequesterTagBytes> requester_tag{};

  [[nodiscard]] static WifiBurstLeaseOptions interactive(std::string_view tag,
                                                         foundation::Duration ttl =
                                                             kDefaultInteractiveWatchdogTtl) noexcept {
    WifiBurstLeaseOptions opts{};
    opts.purpose = BurstPurpose::InteractiveAiOrSsh;
    opts.max_coalesce_delay = foundation::Duration::zero();
    opts.watchdog_ttl = ttl;
    (void)opts.requester_tag.assign(tag);
    return opts;
  }

  [[nodiscard]] static WifiBurstLeaseOptions coalesced_background_sync(
      std::string_view tag,
      foundation::Duration coalesce_window = foundation::Duration::from_seconds(30),
      foundation::Duration ttl = kDefaultBackgroundSyncWatchdogTtl) noexcept {
    WifiBurstLeaseOptions opts{};
    opts.purpose = BurstPurpose::BackgroundMailTelegramRssSync;
    opts.max_coalesce_delay = coalesce_window;
    opts.watchdog_ttl = ttl;
    (void)opts.requester_tag.assign(tag);
    return opts;
  }
};

struct WifiBurstLeaseSnapshot {
  WifiBurstLeaseId lease_id{};
  BurstPurpose purpose{BurstPurpose::InteractiveAiOrSsh};
  bool coalesced_into_existing_window{false};
  std::uint32_t total_active_system_leases{0U};
  Ipv4Address assigned_ipv4{};
  std::int8_t rssi_dbm{-127};
  foundation::StaticString<32U> connected_ssid{};
  foundation::MonotonicTime expires_at_monotonic{};
  Ipv6Address assigned_ipv6_global{};
  Ipv6Address ipv6_gateway{};

  [[nodiscard]] constexpr bool has_routable_ipv4() const noexcept {
    return !assigned_ipv4.is_unspecified() && !assigned_ipv4.is_link_local();
  }

  [[nodiscard]] constexpr bool has_routable_ipv6() const noexcept {
    return assigned_ipv6_global.is_routable_unicast();
  }

  [[nodiscard]] constexpr bool is_routable() const noexcept {
    return has_routable_ipv4() || has_routable_ipv6();
  }
};

// Move-only RAII On-Demand Burst Wi-Fi Lease.
// Backed directly by a kernel `system::DescriptorHandle` watched by `WifiManager`:
//   1. While held, keeps the 2.4 GHz Wi-Fi station powered ON and associated.
//   2. On scope exit (or abnormal process crash, where the kernel automatically closes the process
//      handle table!), `WifiManager` observes `WaitSignal::PeerClosed` on the lease token; when the
//      system-wide lease reference count hits `0`, `WifiManager` flushes sockets and powers the
//      ESP32-S3 Wi-Fi radio completely OFF (`0 mA` draw) so Light/Deep Sleep resumes immediately!
class WifiBurstLease {
 public:
  WifiBurstLease() noexcept = default;

  WifiBurstLease(system::DescriptorHandle lease_token_handle,
                 const WifiBurstLeaseSnapshot& initial_snapshot) noexcept
      : lease_handle_(std::move(lease_token_handle)), snapshot_(initial_snapshot) {}

  WifiBurstLease(const WifiBurstLease&) = delete;
  WifiBurstLease& operator=(const WifiBurstLease&) = delete;

  WifiBurstLease(WifiBurstLease&& other) noexcept
      : lease_handle_(std::move(other.lease_handle_)),
        snapshot_(other.snapshot_) {
    other.snapshot_ = WifiBurstLeaseSnapshot{};
  }

  WifiBurstLease& operator=(WifiBurstLease&& other) noexcept {
    if (this != &other) {
      (void)release();
      lease_handle_ = std::move(other.lease_handle_);
      snapshot_ = other.snapshot_;
      other.snapshot_ = WifiBurstLeaseSnapshot{};
    }
    return *this;
  }

  ~WifiBurstLease() noexcept { (void)release(); }

  [[nodiscard]] bool is_active() const noexcept { return lease_handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }

  [[nodiscard]] WifiBurstLeaseId id() const noexcept { return snapshot_.lease_id; }
  [[nodiscard]] BurstPurpose purpose() const noexcept { return snapshot_.purpose; }
  [[nodiscard]] bool was_coalesced() const noexcept {
    return snapshot_.coalesced_into_existing_window;
  }
  [[nodiscard]] const WifiBurstLeaseSnapshot& initial_snapshot() const noexcept {
    return snapshot_;
  }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return lease_handle_.borrow(); }

  // Extends the lease's safety watchdog TTL during long interactive SSH sessions or large map/OTA
  // downloads.
  [[nodiscard]] foundation::Expected<WifiBurstLeaseSnapshot> renew(
      foundation::Duration additional_ttl = WifiBurstLeaseOptions::kDefaultInteractiveWatchdogTtl,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] foundation::Expected<WifiBurstLeaseSnapshot> query_snapshot(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Explicitly drops this lease right away; if no other process holds a lease, powers Wi-Fi down to
  // 0 mA immediately without waiting for destructor scope exit.
  foundation::Status release() noexcept {
    snapshot_ = WifiBurstLeaseSnapshot{};
    return lease_handle_.reset();
  }

 private:
  system::DescriptorHandle lease_handle_{};
  WifiBurstLeaseSnapshot snapshot_{};
};

}  // namespace gbx::api::networking
