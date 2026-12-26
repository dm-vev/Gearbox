/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   WifiManagerClient.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for wifi manager client.
 * Primary types: WifiRadioState, WifiLinkTransitionKind, WifiConnectionStatus, WifiLinkEvent.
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
#include <utility>

#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/EventTopic.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Networking/Ipv4Address.hpp"
#include "gbx/Api/Networking/Ipv6Address.hpp"
#include "gbx/Api/Networking/NetworkInterface.hpp"
#include "gbx/Api/Networking/NetworkingError.hpp"
#include "gbx/Api/Networking/WifiBurstLease.hpp"
#include "gbx/Api/Networking/WifiProfile.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

enum class WifiRadioState : std::uint8_t {
  PoweredOffZeroMa = 0,
  WakingForScan = 1,
  AssociatingToAp = 2,
  AuthenticatingWpa = 3,
  AcquiringDhcpAddress = 4,
  ConnectedRoutable = 5,
  CoalescingCountdown = 6,
  TearingDownToZeroMa = 7,
  DisabledBySystemProfile = 8,  // e.g. Nokia `Airplane` profile (or `Eco` vetoing background sync)
};

enum class WifiLinkTransitionKind : std::uint8_t {
  RadioPoweredOffZeroMa = 0,
  RadioWaking = 1,
  AssociatedToAp = 2,
  RoutableAddressAssigned = 3,
  RoamingBssidChanged = 4,
  SignalStrengthChanged = 5,
  CoalescingBurstScheduled = 6,
  DisconnectedFromAp = 7,
  SuppressedByCommunicationProfile = 8,
};

// Telemetry & connection status snapshot published by `WifiManager` for the 320x240 status bar,
// Shell `wifi status` diagnostic tool, and Settings app.
struct WifiConnectionStatus {
  WifiRadioState radio_state{WifiRadioState::PoweredOffZeroMa};
  std::uint32_t active_burst_leases{0U};
  WifiProfileId connected_profile_id{};
  foundation::StaticString<WifiProfile::kMaxSsidBytes> connected_ssid{};
  MacAddress connected_bssid{};
  WifiSecurityMode negotiated_security{WifiSecurityMode::Open};
  std::int8_t rssi_dbm{-127};
  std::uint8_t channel{0U};
  Ipv4Address ipv4_address{};
  Ipv4Address ipv4_gateway{};
  Ipv4Address primary_dns{};
  std::uint64_t total_radio_awake_milliseconds{0ULL};
  std::uint32_t coalesced_burst_wakeups{0U};
  Ipv6Address ipv6_global{};
  Ipv6Address ipv6_gateway{};
  Ipv6Address primary_dns_v6{};

  [[nodiscard]] constexpr bool is_powered_off() const noexcept {
    return radio_state == WifiRadioState::PoweredOffZeroMa;
  }

  [[nodiscard]] constexpr bool has_routable_ipv4() const noexcept {
    return radio_state == WifiRadioState::ConnectedRoutable &&
           !ipv4_address.is_unspecified() && !ipv4_address.is_link_local();
  }

  [[nodiscard]] constexpr bool has_routable_ipv6() const noexcept {
    return radio_state == WifiRadioState::ConnectedRoutable &&
           ipv6_global.is_routable_unicast();
  }

  [[nodiscard]] constexpr bool is_routable() const noexcept {
    return has_routable_ipv4() || has_routable_ipv6();
  }
};

// Strongly-typed EventBus payload broadcast whenever the 2.4 GHz Wi-Fi station transitions across
// `0 mA` power-off, burst wakeups, AP association, IPv4/IPv6 routability, or Nokia profile vetoes.
struct WifiLinkEvent {
  WifiLinkTransitionKind transition{WifiLinkTransitionKind::RadioPoweredOffZeroMa};
  WifiRadioState radio_state{WifiRadioState::PoweredOffZeroMa};
  std::uint32_t active_burst_leases{0U};
  WifiProfileId profile_id{};
  foundation::StaticString<WifiProfile::kMaxSsidBytes> ssid{};
  std::int8_t rssi_dbm{-127};
  std::uint8_t channel{0U};
  Ipv4Address ipv4_address{};
  Ipv6Address ipv6_global{};
  foundation::Status last_status{foundation::Status::ok()};
  foundation::MonotonicTime timestamp{};

  [[nodiscard]] constexpr bool is_routable() const noexcept {
    return radio_state == WifiRadioState::ConnectedRoutable &&
           ((!ipv4_address.is_unspecified() && !ipv4_address.is_link_local()) ||
            ipv6_global.is_routable_unicast());
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    if (const auto st = writer.write_u8(static_cast<std::uint8_t>(transition)); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_u8(static_cast<std::uint8_t>(radio_state)); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_u32(active_burst_leases); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_u32(profile_id.raw()); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_string(ssid.view(), false); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_i8(rssi_dbm); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_u8(channel); !st.is_ok()) {
      return st;
    }
    if (const auto st = writer.write_u32(ipv4_address.to_host_u32()); !st.is_ok()) {
      return st;
    }
    for (const std::uint8_t byte_val : ipv6_global.bytes()) {
      if (const auto st = writer.write_u8(byte_val); !st.is_ok()) {
        return st;
      }
    }
    if (const auto st = writer.write_status(last_status); !st.is_ok()) {
      return st;
    }
    return writer.write_monotonic_time(timestamp);
  }

  [[nodiscard]] static foundation::Expected<WifiLinkEvent> decode(
      ipc::MessageReader& reader) noexcept {
    WifiLinkEvent ev{};
    const auto tr = reader.read_u8();
    const auto rs = reader.read_u8();
    const auto leases = reader.read_u32();
    const auto pid = reader.read_u32();
    const auto ssid_sv = reader.read_string(WifiProfile::kMaxSsidBytes, false);
    const auto rssi = reader.read_u8();
    const auto ch = reader.read_u8();
    const auto v4 = reader.read_u32();
    if (!tr.has_value()) return foundation::unexpected(tr.error());
    if (!rs.has_value()) return foundation::unexpected(rs.error());
    if (!leases.has_value()) return foundation::unexpected(leases.error());
    if (!pid.has_value()) return foundation::unexpected(pid.error());
    if (!ssid_sv.has_value()) return foundation::unexpected(ssid_sv.error());
    if (!rssi.has_value()) return foundation::unexpected(rssi.error());
    if (!ch.has_value()) return foundation::unexpected(ch.error());
    if (!v4.has_value()) return foundation::unexpected(v4.error());

    std::array<std::uint8_t, Ipv6Address::kByteCount> v6_bytes{};
    for (std::size_t idx = 0U; idx < Ipv6Address::kByteCount; ++idx) {
      const auto b = reader.read_u8();
      if (!b.has_value()) {
        return foundation::unexpected(b.error());
      }
      v6_bytes[idx] = b.value();
    }
    const auto st = reader.read_status();
    const auto ts = reader.read_monotonic_time();
    if (!st.has_value()) return foundation::unexpected(st.error());
    if (!ts.has_value()) return foundation::unexpected(ts.error());

    ev.transition = static_cast<WifiLinkTransitionKind>(tr.value());
    ev.radio_state = static_cast<WifiRadioState>(rs.value());
    ev.active_burst_leases = leases.value();
    ev.profile_id = WifiProfileId{pid.value()};
    if (!ev.ssid.assign(ssid_sv.value()) || ev.ssid.size() != ssid_sv.value().size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    ev.rssi_dbm = static_cast<std::int8_t>(rssi.value());
    ev.channel = ch.value();
    ev.ipv4_address = Ipv4Address{v4.value()};
    ev.ipv6_global = Ipv6Address{v6_bytes};
    ev.last_status = st.value();
    ev.timestamp = ts.value();
    return ev;
  }
};

static_assert(ipc::detail::WireSafeEventPayload<WifiLinkEvent>);

// Canonical retained EventBus topic for `WifiLinkEvent` transitions.
inline constexpr auto kWifiLinkEventTopic =
    ipc::TypedEventTopic<WifiLinkEvent, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::RetainLatestPerTopic>::
        from_name("gbx.networking.wifi_link_event");

// Move-only RAII typed EventBus subscription receiving live & retained `WifiLinkEvent` transitions.
class WifiLinkEventSubscription {
 public:
  WifiLinkEventSubscription() noexcept = default;
  explicit WifiLinkEventSubscription(ipc::TopicSubscription inner_subscription) noexcept
      : subscription_(std::move(inner_subscription)) {}

  WifiLinkEventSubscription(const WifiLinkEventSubscription&) = delete;
  WifiLinkEventSubscription& operator=(const WifiLinkEventSubscription&) = delete;
  WifiLinkEventSubscription(WifiLinkEventSubscription&&) noexcept = default;
  WifiLinkEventSubscription& operator=(WifiLinkEventSubscription&&) noexcept = default;
  ~WifiLinkEventSubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  [[nodiscard]] system::BorrowedHandle wait_handle() const noexcept {
    return subscription_.handle();
  }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return subscription_.handle(); }
  [[nodiscard]] std::uint64_t dropped_events_detected() const noexcept {
    return subscription_.dropped_events_detected();
  }

  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<foundation::Optional<WifiLinkEvent>> poll_event() noexcept {
    const auto raw_ev = subscription_.try_next_event();
    if (!raw_ev.has_value()) {
      if (raw_ev.error().code() == foundation::StatusCode::QueueEmpty) {
        return foundation::Optional<WifiLinkEvent>{foundation::kNullOpt};
      }
      return foundation::unexpected(raw_ev.error());
    }
    const auto decoded = raw_ev.value().decode_struct<WifiLinkEvent>();
    if (!decoded.has_value()) {
      return foundation::unexpected(decoded.error());
    }
    return foundation::Optional<WifiLinkEvent>{decoded.value()};
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<WifiLinkEvent>> async_next_event(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    const auto raw_ev = co_await subscription_.async_next_event(executor, deadline);
    if (!raw_ev.has_value()) {
      co_return foundation::unexpected(raw_ev.error());
    }
    co_return raw_ev.value().decode_struct<WifiLinkEvent>();
  }

  [[nodiscard]] ipc::TopicSubscription& underlying_subscription() noexcept {
    return subscription_;
  }

 private:
  ipc::TopicSubscription subscription_{};
};

// Client to the Gearbox6 Wi-Fi Radio & Burst-Lease Authority daemon (`gbx.env.network_manager`).
// Coordinates 2.4 GHz AP scans, KeyStore-backed saved profiles, RAII `WifiBurstLease` acquisition
// and coalescing, and typed `WifiLinkEvent` notifications.
class WifiManagerClient {
 public:
  static constexpr std::string_view kServiceName = kNetworkManagerServiceName;

  WifiManagerClient() noexcept = default;
  explicit WifiManagerClient(system::DescriptorHandle manager_endpoint) noexcept
      : endpoint_(std::move(manager_endpoint)) {}

  WifiManagerClient(const WifiManagerClient&) = delete;
  WifiManagerClient& operator=(const WifiManagerClient&) = delete;
  WifiManagerClient(WifiManagerClient&&) noexcept = default;
  WifiManagerClient& operator=(WifiManagerClient&&) noexcept = default;
  ~WifiManagerClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<WifiManagerClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static WifiManagerClient adopt(system::DescriptorHandle manager_endpoint) noexcept {
    return WifiManagerClient{std::move(manager_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return endpoint_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return endpoint_.borrow(); }

  // --- On-Demand Burst Wi-Fi Lease Acquisition ---

  // Powers ON Wi-Fi (or joins/coalesces an active wakeup window), associates to the highest-priority
  // saved `WifiProfile` in range, waits for IPv4/IPv6 routability (if `options.wait_for_routable_ip`),
  // and returns a move-only RAII `WifiBurstLease`.
  // Fails with `StatusCode::DeviceOffline` / `NetworkingError::WifiAirplaneModeActive` when
  // `Airplane` profile is active (or `Eco` profile blocks `BackgroundMailTelegramRssSync`).
  [[nodiscard]] foundation::Expected<WifiBurstLease> acquire_burst_lease(
      const WifiBurstLeaseOptions& options,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<WifiBurstLease> acquire_burst_lease(
      BurstPurpose purpose,
      std::string_view requester_tag = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (purpose == BurstPurpose::BackgroundMailTelegramRssSync) {
      return acquire_burst_lease(
          WifiBurstLeaseOptions::coalesced_background_sync(requester_tag), deadline);
    }
    WifiBurstLeaseOptions opts = WifiBurstLeaseOptions::interactive(requester_tag);
    opts.purpose = purpose;
    return acquire_burst_lease(opts, deadline);
  }

  // Takes `WifiBurstLeaseOptions` by owning value (~56 B) so temporary options never dangle if the
  // lazy `Task` is stored, moved, or spawned via `DetachedTask::spawn` before resumption.
  [[nodiscard]] coroutines::Task<foundation::Expected<WifiBurstLease>> async_acquire_burst_lease(
      WifiBurstLeaseOptions options,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<WifiBurstLease>> async_acquire_burst_lease(
      BurstPurpose purpose,
      std::string_view requester_tag = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (purpose == BurstPurpose::BackgroundMailTelegramRssSync) {
      return async_acquire_burst_lease(
          WifiBurstLeaseOptions::coalesced_background_sync(requester_tag), executor, deadline);
    }
    WifiBurstLeaseOptions opts = WifiBurstLeaseOptions::interactive(requester_tag);
    opts.purpose = purpose;
    return async_acquire_burst_lease(opts, executor, deadline);
  }

  // --- 2.4 GHz Network Scanning (briefly wakes RX if currently at 0 mA, then powers back off if no
  //     burst lease is held) ---

  [[nodiscard]] foundation::Expected<std::size_t> scan_networks(
      std::span<WifiScanEntry> out_entries,
      bool include_passive_channels = true,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_scan_networks(
      std::span<WifiScanEntry> out_entries,
      bool include_passive_channels = true,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // --- Saved Profile Management (credentials sealed in `Api/Security/KeyStoreClient`) ---

  [[nodiscard]] foundation::Expected<WifiProfileId> save_profile(
      const WifiProfile& profile,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status remove_profile(
      WifiProfileId profile_id,
      bool delete_keystore_credential_slot = true,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> list_profiles(
      std::span<WifiProfile> out_profiles,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // --- Live Status & Typed Link Event Subscriptions ---

  [[nodiscard]] foundation::Expected<WifiConnectionStatus> query_status(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<WifiLinkEventSubscription> subscribe_link_events(
      const ipc::EventBusClient& event_bus,
      std::uint16_t queue_depth = 8U,
      bool receive_retained_snapshot = true) const noexcept;

 private:
  system::DescriptorHandle endpoint_{};
};

static_assert([]() constexpr {
  WifiConnectionStatus st{};
  st.radio_state = WifiRadioState::ConnectedRoutable;
  st.ipv6_global = Ipv6Address::from_hextets(0xFD00U, 0x1234U, 0U, 0U, 0U, 0U, 0U, 0x42U);
  return !st.has_routable_ipv4() && st.has_routable_ipv6() && st.is_routable();
}());

}  // namespace gbx::api::networking
