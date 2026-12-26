/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   NetworkManagerService.hpp
 *
 * World1 network manager daemon controlling burst-window radio leases,
 * interface profiles, DNS/NTP coordination, and link-state events.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Radios remain disabled outside explicit burst-lease windows.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/RpcServer.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Networking/DnsResolver.hpp"
#include "gbx/Api/Networking/FileTransferServerClient.hpp"
#include "gbx/Api/Networking/Ipv4Address.hpp"
#include "gbx/Api/Networking/SocketEndpoint.hpp"
#include "gbx/Api/Networking/WifiBurstLease.hpp"
#include "gbx/Api/Networking/WifiManagerClient.hpp"
#include "gbx/Api/Networking/WifiProfile.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/Security/KeyStoreClient.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::environment::network_manager {

enum class LeaseArbitrationDecision : std::uint8_t {
  WakeRadioImmediately = 0U,
  JoinedActiveRadioWindow = 1U,
  DeferredCoalescingCountdown = 2U,
  VetoedByCommunicationProfile = 3U,
};

struct ActiveBurstLeaseRecord {
  api::networking::WifiBurstLeaseId lease_id{};
  api::system::ProcessId holder_process_id{};
  api::networking::BurstPurpose purpose{api::networking::BurstPurpose::InteractiveAiOrSsh};
  foundation::MonotonicTime acquired_at{};
  foundation::MonotonicTime watchdog_expires_at{};
  foundation::StaticString<api::networking::WifiBurstLeaseOptions::kMaxRequesterTagBytes>
      requester_tag{};
};

struct LeaseGrantReceipt {
  LeaseArbitrationDecision decision{LeaseArbitrationDecision::WakeRadioImmediately};
  api::networking::WifiBurstLeaseSnapshot snapshot{};
  foundation::MonotonicTime coalesced_wake_scheduled_at{};
};

// World1 On-Demand Burst Wi-Fi, WPA2/WPA3 Profile, DNS Cache, and LAN File-Transfer Service:
//   - Arbitrates `WifiBurstLease` acquisition and coalesces background sync clients
//     (`Telegram`, `Mail`, `RSS`, `Backup`) into a single shared 2.4 GHz radio wakeup window
//   - Enforces Nokia `CommunicationProfile` rules (`Airplane` vetoes all Wi-Fi; `Eco` vetoes
//     `BackgroundMailTelegramRssSync` while still permitting user-initiated `InteractiveAiOrSsh`)
//   - Reaps hung client leases via watchdog TTL and drops Wi-Fi strictly to `0 mA` when lease
//     count reaches zero (unless desk-dock always-connected override is active)
//   - Serves shared 32-entry `DnsTtlCache` (flushed automatically on SSID roam)
//   - Controls temporary WebDAV / HTTP Browser / SFTP local file-transfer windows with 15-min idle shutoff
class NetworkManagerService {
 public:
  static constexpr std::size_t kMaxActiveBurstLeases = 16U;
  static constexpr std::size_t kMaxSavedWifiProfiles = 16U;
  static constexpr std::size_t kDnsCacheEntries = 32U;
  static constexpr std::string_view kServiceName = "gbx.env.network_manager";

  NetworkManagerService() noexcept : event_loop_(frame_pool_) {}

  NetworkManagerService(const NetworkManagerService&) = delete;
  NetworkManagerService& operator=(const NetworkManagerService&) = delete;
  ~NetworkManagerService() noexcept = default;

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] api::networking::DnsTtlCache<kDnsCacheEntries>& dns_cache() noexcept {
    return dns_cache_;
  }

  // Applies active Nokia `CommunicationProfile` RF restrictions, revoking forbidden leases
  // immediately when entering `Airplane` mode.
  void apply_communication_profile(api::power::CommunicationProfile profile,
                                   bool desk_dock_always_connected_override,
                                   foundation::MonotonicTime now) noexcept {
    active_profile_ = profile;
    dock_wifi_override_ =
        desk_dock_always_connected_override &&
        (profile != api::power::CommunicationProfile::Airplane);

    if (profile == api::power::CommunicationProfile::Airplane) {
      for (auto& slot : leases_) {
        slot = ActiveBurstLeaseRecord{};
      }
      active_lease_count_ = 0U;
      coalesce_window_armed_ = false;
      (void)stop_file_transfer_window(now);
      status_.radio_state = api::networking::WifiRadioState::DisabledBySystemProfile;
      status_.active_burst_leases = 0U;
      status_.ipv4_address = api::networking::Ipv4Address{};
      dns_cache_.clear();
      return;
    }

    if (profile == api::power::CommunicationProfile::Eco) {
      // Purge any background auto-sync leases while preserving interactive SSH/AI or transfer windows.
      for (auto& slot : leases_) {
        if (slot.lease_id.is_valid() &&
            slot.purpose == api::networking::BurstPurpose::BackgroundMailTelegramRssSync) {
          slot = ActiveBurstLeaseRecord{};
          if (active_lease_count_ > 0U) {
            --active_lease_count_;
          }
        }
      }
      coalesce_window_armed_ = false;
    }
    recompute_radio_power_posture(now);
  }

  // Arbitrates a `WifiBurstLease` request with deterministic background-sync coalescing.
  [[nodiscard]] foundation::Expected<LeaseGrantReceipt> request_burst_lease(
      api::system::ProcessId requester_pid,
      const api::networking::WifiBurstLeaseOptions& options,
      foundation::MonotonicTime now) noexcept {
    if (options.watchdog_ttl.nanoseconds() <= 0 || options.watchdog_ttl.is_infinite()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (active_profile_ == api::power::CommunicationProfile::Airplane) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::DeviceOffline});
    }
    if (active_profile_ == api::power::CommunicationProfile::Eco &&
        options.purpose == api::networking::BurstPurpose::BackgroundMailTelegramRssSync) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::DeviceOffline});
    }

    reap_expired_leases(now);

    ActiveBurstLeaseRecord* free_slot = nullptr;
    for (auto& slot : leases_) {
      if (!slot.lease_id.is_valid()) {
        free_slot = &slot;
        break;
      }
    }
    if (free_slot == nullptr) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::QuotaExceeded});
    }

    const bool radio_already_awake =
        status_.radio_state == api::networking::WifiRadioState::ConnectedRoutable ||
        status_.radio_state == api::networking::WifiRadioState::AssociatingToAp ||
        status_.radio_state == api::networking::WifiRadioState::AcquiringDhcpAddress;

    const api::networking::WifiBurstLeaseId new_id{next_lease_id_++};
    free_slot->lease_id = new_id;
    free_slot->holder_process_id = requester_pid;
    free_slot->purpose = options.purpose;
    free_slot->acquired_at = now;
    free_slot->watchdog_expires_at = now + options.watchdog_ttl;
    free_slot->requester_tag = options.requester_tag;
    ++active_lease_count_;
    status_.active_burst_leases = static_cast<std::uint32_t>(active_lease_count_);

    LeaseGrantReceipt receipt{};
    if (radio_already_awake) {
      receipt.decision = LeaseArbitrationDecision::JoinedActiveRadioWindow;
      ++status_.coalesced_burst_wakeups;
    } else if (options.purpose == api::networking::BurstPurpose::BackgroundMailTelegramRssSync &&
               options.max_coalesce_delay.nanoseconds() > 0) {
      const foundation::MonotonicTime candidate_wake = now + options.max_coalesce_delay;
      if (!coalesce_window_armed_ || candidate_wake < coalesce_wake_at_) {
        coalesce_wake_at_ = candidate_wake;
        coalesce_window_armed_ = true;
      } else {
        ++status_.coalesced_burst_wakeups;
      }
      status_.radio_state = api::networking::WifiRadioState::CoalescingCountdown;
      receipt.decision = LeaseArbitrationDecision::DeferredCoalescingCountdown;
      receipt.coalesced_wake_scheduled_at = coalesce_wake_at_;
    } else {
      // Immediate interactive or transfer-server wakeup promotes any pending coalesced syncs too!
      coalesce_window_armed_ = false;
      if (status_.radio_state != api::networking::WifiRadioState::ConnectedRoutable) {
        status_.radio_state = api::networking::WifiRadioState::AssociatingToAp;
      }
      receipt.decision = LeaseArbitrationDecision::WakeRadioImmediately;
    }

    receipt.snapshot = api::networking::WifiBurstLeaseSnapshot{
        new_id,
        options.purpose,
        receipt.decision == LeaseArbitrationDecision::JoinedActiveRadioWindow,
        status_.active_burst_leases,
        status_.ipv4_address,
        status_.rssi_dbm,
        status_.connected_ssid,
        free_slot->watchdog_expires_at,
    };
    return receipt;
  }

  [[nodiscard]] foundation::Status renew_burst_lease(
      api::networking::WifiBurstLeaseId lease_id,
      foundation::Duration additional_ttl,
      foundation::MonotonicTime now) noexcept {
    if (additional_ttl.nanoseconds() <= 0 || additional_ttl.is_infinite()) {
      return foundation::StatusCode::InvalidArgument;
    }
    for (auto& slot : leases_) {
      if (slot.lease_id == lease_id) {
        slot.watchdog_expires_at = now + additional_ttl;
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::NotFound;
  }

  [[nodiscard]] foundation::Status release_burst_lease(
      api::networking::WifiBurstLeaseId lease_id,
      foundation::MonotonicTime now) noexcept {
    for (auto& slot : leases_) {
      if (slot.lease_id == lease_id) {
        slot = ActiveBurstLeaseRecord{};
        if (active_lease_count_ > 0U) {
          --active_lease_count_;
        }
        recompute_radio_power_posture(now);
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::NotFound;
  }

  void release_all_leases_for_process(api::system::ProcessId exited_pid,
                                      foundation::MonotonicTime now) noexcept {
    for (auto& slot : leases_) {
      if (slot.lease_id.is_valid() && slot.holder_process_id == exited_pid) {
        slot = ActiveBurstLeaseRecord{};
        if (active_lease_count_ > 0U) {
          --active_lease_count_;
        }
      }
    }
    recompute_radio_power_posture(now);
  }

  // Reaps expired watchdog leases and fires due coalesced wakeup windows.
  std::size_t reap_expired_leases(foundation::MonotonicTime now) noexcept {
    std::size_t reaped = 0U;
    for (auto& slot : leases_) {
      if (slot.lease_id.is_valid() && now >= slot.watchdog_expires_at) {
        slot = ActiveBurstLeaseRecord{};
        if (active_lease_count_ > 0U) {
          --active_lease_count_;
        }
        ++reaped;
      }
    }
    if (coalesce_window_armed_ && now >= coalesce_wake_at_ && active_lease_count_ > 0U) {
      coalesce_window_armed_ = false;
      if (status_.radio_state == api::networking::WifiRadioState::CoalescingCountdown) {
        status_.radio_state = api::networking::WifiRadioState::AssociatingToAp;
      }
    }
    recompute_radio_power_posture(now);
    return reaped;
  }

  // --- Saved WPA2/WPA3 Profile Directory ---

  [[nodiscard]] foundation::Expected<api::networking::WifiProfileId> upsert_wifi_profile(
      const api::networking::WifiProfile& profile) noexcept {
    if (profile.ssid.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    for (auto& slot : saved_profiles_) {
      if (slot.occupied &&
          (slot.profile.profile_id == profile.profile_id ||
           slot.profile.ssid.view() == profile.ssid.view())) {
        const api::networking::WifiProfileId kept_id = slot.profile.profile_id;
        slot.profile = profile;
        slot.profile.profile_id = kept_id;
        return kept_id;
      }
    }
    for (auto& slot : saved_profiles_) {
      if (!slot.occupied) {
        const api::networking::WifiProfileId assigned_id{next_profile_id_++};
        slot.occupied = true;
        slot.profile = profile;
        slot.profile.profile_id = assigned_id;
        return assigned_id;
      }
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::QuotaExceeded});
  }

  [[nodiscard]] foundation::Status remove_wifi_profile(
      api::networking::WifiProfileId profile_id) noexcept {
    for (auto& slot : saved_profiles_) {
      if (slot.occupied && slot.profile.profile_id == profile_id) {
        slot = SavedProfileSlot{};
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::NotFound;
  }

  [[nodiscard]] std::size_t list_wifi_profiles(
      std::span<api::networking::WifiProfile> out_profiles) const noexcept {
    std::size_t count = 0U;
    for (const auto& slot : saved_profiles_) {
      if (slot.occupied && count < out_profiles.size()) {
        out_profiles[count++] = slot.profile;
      }
    }
    return count;
  }

  // --- Local WebDAV / HTTP Browser / SFTP File-Transfer Window Controller ---

  [[nodiscard]] foundation::Expected<api::networking::FileTransferServerSnapshot>
  start_file_transfer_window(
      api::system::ProcessId requester_pid,
      const api::networking::FileTransferWindowConfiguration& window_cfg,
      foundation::MonotonicTime now) noexcept {
    const foundation::Status cfg_st = window_cfg.validate();
    if (!cfg_st.is_ok()) {
      return foundation::unexpected(cfg_st);
    }
    api::networking::WifiBurstLeaseOptions lease_opts =
        api::networking::WifiBurstLeaseOptions::interactive(
            "lan_file_transfer", window_cfg.idle_auto_stop_timeout);
    lease_opts.purpose = api::networking::BurstPurpose::LocalFileTransferServer;

    const auto lease_res = request_burst_lease(requester_pid, lease_opts, now);
    if (!lease_res.has_value()) {
      return foundation::unexpected(lease_res.error());
    }

    if (transfer_lease_id_.is_valid()) {
      (void)release_burst_lease(transfer_lease_id_, now);
    }
    transfer_lease_id_ = lease_res.value().snapshot.lease_id;
    transfer_idle_deadline_ = now + window_cfg.idle_auto_stop_timeout;
    transfer_snapshot_.window_active = true;
    transfer_snapshot_.protocol = window_cfg.protocol;
    transfer_snapshot_.bound_endpoint =
        api::networking::SocketEndpoint{status_.ipv4_address, window_cfg.effective_port()};
    transfer_snapshot_.exported_root = window_cfg.exported_root_directory;
    transfer_snapshot_.read_only = window_cfg.read_only;
    transfer_snapshot_.remaining_idle_window = window_cfg.idle_auto_stop_timeout;
    return transfer_snapshot_;
  }

  foundation::Status stop_file_transfer_window(foundation::MonotonicTime now) noexcept {
    transfer_snapshot_ = api::networking::FileTransferServerSnapshot{};
    if (transfer_lease_id_.is_valid()) {
      const auto id = std::exchange(transfer_lease_id_,
                                    api::networking::WifiBurstLeaseId::invalid());
      (void)release_burst_lease(id, now);
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] const api::networking::WifiConnectionStatus& connection_status() const noexcept {
    return status_;
  }

  [[nodiscard]] const api::networking::FileTransferServerSnapshot& transfer_window_status()
      const noexcept {
    return transfer_snapshot_;
  }

  [[nodiscard]] coroutines::Task<foundation::Status> run_service_loop(
      api::ipc::ServiceDirectory& directory,
      api::ipc::EventBusClient& event_bus) noexcept;

 private:
  struct SavedProfileSlot {
    bool occupied{false};
    api::networking::WifiProfile profile{};
  };

  void recompute_radio_power_posture(foundation::MonotonicTime now) noexcept {
    if (transfer_snapshot_.window_active && now >= transfer_idle_deadline_) {
      (void)stop_file_transfer_window(now);
      return;
    }
    status_.active_burst_leases = static_cast<std::uint32_t>(active_lease_count_);
    if (active_profile_ == api::power::CommunicationProfile::Airplane) {
      status_.radio_state = api::networking::WifiRadioState::DisabledBySystemProfile;
      return;
    }
    if (active_lease_count_ == 0U && !dock_wifi_override_) {
      coalesce_window_armed_ = false;
      status_.radio_state = api::networking::WifiRadioState::PoweredOffZeroMa;
      status_.ipv4_address = api::networking::Ipv4Address{};
    }
  }

  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  api::power::CommunicationProfile active_profile_{api::power::CommunicationProfile::Normal};
  bool dock_wifi_override_{false};

  std::array<ActiveBurstLeaseRecord, kMaxActiveBurstLeases> leases_{};
  std::size_t active_lease_count_{0U};
  std::uint64_t next_lease_id_{1ULL};

  bool coalesce_window_armed_{false};
  foundation::MonotonicTime coalesce_wake_at_{};

  std::array<SavedProfileSlot, kMaxSavedWifiProfiles> saved_profiles_{};
  std::uint32_t next_profile_id_{1U};
  api::networking::DnsTtlCache<kDnsCacheEntries> dns_cache_{};

  api::networking::WifiConnectionStatus status_{};
  api::networking::FileTransferServerSnapshot transfer_snapshot_{};
  api::networking::WifiBurstLeaseId transfer_lease_id_{};
  foundation::MonotonicTime transfer_idle_deadline_{};
};

}  // namespace gbx::environment::network_manager
