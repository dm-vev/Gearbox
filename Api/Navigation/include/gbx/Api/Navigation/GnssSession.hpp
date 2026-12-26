/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   GnssSession.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for gnss session.
 * Primary types: GpxRecordingState, GpxTrackRecordingConfig, GpxTrackRecordingStatus, GnssFixSubscription.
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
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Navigation/GnssFix.hpp"
#include "gbx/Api/Navigation/GnssPowerLease.hpp"
#include "gbx/Api/Navigation/GpxTrackSegment.hpp"
#include "gbx/Api/Navigation/SatelliteSkyView.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::navigation {

inline constexpr std::string_view kGnssServiceName = "environment.gnss";
inline constexpr std::string_view kGnssFixTopicName = "navigation.gnss_fix";
inline constexpr std::string_view kSatelliteSkyViewTopicName = "navigation.satellite_sky_view";

// Strongly-typed retained EventBus topics delivering multi-consumer live `GnssFix` and
// `SatelliteSkyView` updates to Offline Maps, Mesh Smart-Beaconing, and Status Chrome.
inline constexpr auto kGnssFixTopic =
    ipc::TypedEventTopic<GnssFix, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::RetainLatestPerTopic>::from_name(
        kGnssFixTopicName);

inline constexpr auto kSatelliteSkyViewTopic =
    ipc::TypedEventTopic<SatelliteSkyView, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::RetainLatestPerTopic>::from_name(
        kSatelliteSkyViewTopicName);

static_assert(ipc::detail::WireSafeEventPayload<GnssFix>);
static_assert(ipc::detail::WireSafeEventPayload<SatelliteSkyView>);

// Lifecycle state of the `NavigationService` background GPX 1.1 expedition track logger
// (`/sd/maps/tracks/*.gpx`), which remains active across UI app foreground switches while holding
// its own daemon-side `GnssPowerLease`.
enum class GpxRecordingState : std::uint8_t {
  Stopped = 0,
  RecordingActive = 1,
  PausedSegmentBreak = 2,
};

struct GpxTrackRecordingConfig {
  static constexpr std::size_t kMaxTitleBytes = 64U;

  storage::Path destination_gpx_path{};
  foundation::StaticString<kMaxTitleBytes> track_title_utf8{"Gearbox6 Expedition Track"};
  TrackingMode tracking_mode{TrackingMode::OutdoorCyclicEco};
  std::uint32_t checkpoint_interval_points{15U};
  std::int32_t elevation_hysteresis_mm{GpxTrackSegment::kDefaultElevationHysteresisMm};
};

struct GpxTrackRecordingStatus {
  GpxRecordingState state{GpxRecordingState::Stopped};
  storage::Path active_gpx_path{};
  foundation::StaticString<GpxTrackRecordingConfig::kMaxTitleBytes> track_title_utf8{};
  std::uint32_t segment_count{0U};
  system::UtcTimestamp started_at_utc{};
  TrackAccumulatedStats stats{};

  [[nodiscard]] constexpr bool is_active() const noexcept {
    return state != GpxRecordingState::Stopped;
  }

  [[nodiscard]] constexpr bool is_recording() const noexcept {
    return state == GpxRecordingState::RecordingActive;
  }

  [[nodiscard]] constexpr bool is_paused() const noexcept {
    return state == GpxRecordingState::PausedSegmentBreak;
  }
};

// Move-only RAII EventBus subscription receiving live `GnssFix` navigation updates.
class GnssFixSubscription {
 public:
  GnssFixSubscription() noexcept = default;
  explicit GnssFixSubscription(ipc::TopicSubscription inner_sub) noexcept
      : subscription_(std::move(inner_sub)) {}

  GnssFixSubscription(const GnssFixSubscription&) = delete;
  GnssFixSubscription& operator=(const GnssFixSubscription&) = delete;
  GnssFixSubscription(GnssFixSubscription&&) noexcept = default;
  GnssFixSubscription& operator=(GnssFixSubscription&&) noexcept = default;
  ~GnssFixSubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return subscription_.handle(); }
  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<GnssFix> try_next_fix() noexcept {
    auto raw = subscription_.try_next_event();
    if (!raw.has_value()) {
      return foundation::unexpected(raw.error());
    }
    return raw.value().decode_struct<GnssFix>();
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<GnssFix>> async_next_fix(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto raw = co_await subscription_.async_next_event(executor, deadline);
    if (!raw.has_value()) {
      co_return foundation::unexpected(raw.error());
    }
    co_return raw.value().decode_struct<GnssFix>();
  }

 private:
  ipc::TopicSubscription subscription_{};
};

// Move-only RAII EventBus subscription receiving live `SatelliteSkyView` skyplot snapshots.
class SatelliteSkyViewSubscription {
 public:
  SatelliteSkyViewSubscription() noexcept = default;
  explicit SatelliteSkyViewSubscription(ipc::TopicSubscription inner_sub) noexcept
      : subscription_(std::move(inner_sub)) {}

  SatelliteSkyViewSubscription(const SatelliteSkyViewSubscription&) = delete;
  SatelliteSkyViewSubscription& operator=(const SatelliteSkyViewSubscription&) = delete;
  SatelliteSkyViewSubscription(SatelliteSkyViewSubscription&&) noexcept = default;
  SatelliteSkyViewSubscription& operator=(SatelliteSkyViewSubscription&&) noexcept = default;
  ~SatelliteSkyViewSubscription() noexcept = default;

  [[nodiscard]] bool is_active() const noexcept { return subscription_.is_active(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return subscription_.handle(); }
  void unsubscribe() noexcept { subscription_.unsubscribe(); }

  [[nodiscard]] foundation::Expected<SatelliteSkyView> try_next_sky_view() noexcept {
    auto raw = subscription_.try_next_event();
    if (!raw.has_value()) {
      return foundation::unexpected(raw.error());
    }
    return raw.value().decode_struct<SatelliteSkyView>();
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<SatelliteSkyView>> async_next_sky_view(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto raw = co_await subscription_.async_next_event(executor, deadline);
    if (!raw.has_value()) {
      co_return foundation::unexpected(raw.error());
    }
    co_return raw.value().decode_struct<SatelliteSkyView>();
  }

 private:
  ipc::TopicSubscription subscription_{};
};

// Client session to the Gearbox6 GNSS daemon (`environment.gnss`) managing manual RAII power
// leases, multi-consumer EventBus `GnssFix` & `SatelliteSkyView` streams, background daemon GPX
// track recording (`/sd/maps/tracks/*.gpx`), warm ephemeris restarts, and PPS UTC clock sync.
class GnssSession {
 public:
  enum class RpcMethod : ipc::MethodOrdinal {
    AcquirePowerLease = 1U,
    QueryPowerReport = 2U,
    LatestFix = 3U,
    SkyView = 4U,
    AwaitNextFix = 5U,
    TriggerWarmRestart = 6U,
    SyncSystemClockFromPps = 7U,
    StartTrackRecording = 8U,
    PauseTrackRecording = 9U,
    ResumeNewTrackSegment = 10U,
    StopTrackRecording = 11U,
    QueryTrackRecordingStatus = 12U,
  };

  GnssSession() noexcept = default;
  explicit GnssSession(ipc::RpcClient rpc_client) noexcept : rpc_(std::move(rpc_client)) {}

  GnssSession(const GnssSession&) = delete;
  GnssSession& operator=(const GnssSession&) = delete;
  GnssSession(GnssSession&&) noexcept = default;
  GnssSession& operator=(GnssSession&&) noexcept = default;
  ~GnssSession() noexcept = default;

  [[nodiscard]] static foundation::Expected<GnssSession> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static GnssSession adopt(ipc::RpcClient rpc_client) noexcept {
    return GnssSession{std::move(rpc_client)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }

  // --- Strict 0 mA Idle Hardware Power Lease Management ---

  // Powers on the u-blox GNSS receiver (if currently at 0 mA) and returns a move-only RAII lease.
  [[nodiscard]] foundation::Expected<GnssPowerLease> acquire_power_lease(
      TrackingMode tracking_mode = TrackingMode::Continuous1Hz,
      std::string_view consumer_label = "navigation",
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking WaitSet-driven coroutine lease acquisition receiving the kernel lease token handle.
  [[nodiscard]] coroutines::Task<foundation::Expected<GnssPowerLease>> async_acquire_power_lease(
      TrackingMode tracking_mode = TrackingMode::Continuous1Hz,
      foundation::StaticString<GnssPowerLease::kMaxConsumerLabelBytes> consumer_label =
          foundation::StaticString<GnssPowerLease::kMaxConsumerLabelBytes>{"navigation"},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::array<std::uint8_t, 2U> hdr_wire{
        static_cast<std::uint8_t>(tracking_mode),
        static_cast<std::uint8_t>(consumer_label.size()),
    };
    std::array<foundation::ConstScatterBuffer, 2U> send_segs{{
        foundation::ConstScatterBuffer{hdr_wire.data(), hdr_wire.size()},
        foundation::ConstScatterBuffer{
            reinterpret_cast<const std::uint8_t*>(consumer_label.c_str()), consumer_label.size()},
    }};
    const std::size_t send_seg_count = consumer_label.empty() ? 1U : 2U;

    std::array<std::uint8_t, 8U> rep_wire{};
    std::array<system::DescriptorHandle, 1U> rep_handles{};
    const foundation::ScatterBuffer reply_seg{rep_wire.data(), rep_wire.size()};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::AcquirePowerLease),
        std::span<const foundation::ConstScatterBuffer>{send_segs.data(), send_seg_count}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, rep_handles, deadline,
        executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != rep_wire.size() ||
        outcome.value().reply_handles_received < 1U || !rep_handles[0U].is_valid()) {
      (void)rep_handles[0U].reset();
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const GnssLeaseId lease_id{foundation::read_little_endian_u64(rep_wire.data())};
    co_return GnssPowerLease{lease_id, tracking_mode, std::move(rep_handles[0U]),
                             consumer_label.view()};
  }

  [[nodiscard]] foundation::Expected<GnssHardwarePowerReport> query_power_report(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // --- Live Navigation Solution, Skyplot, and Multi-Consumer EventBus Subscriptions ---

  // Returns the latest decoded navigation fix (even if cached just before power-down).
  [[nodiscard]] foundation::Expected<GnssFix> latest_fix(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Returns the latest multi-constellation PRN / azimuth / elevation / C/N0 skyplot snapshot.
  [[nodiscard]] foundation::Expected<SatelliteSkyView> sky_view(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Awaits the next newly produced navigation epoch from the powered GNSS receiver via WaitSet.
  [[nodiscard]] coroutines::Task<foundation::Expected<GnssFix>> async_next_fix(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    GnssFix fix{};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&fix), sizeof(fix)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::AwaitNextFix), {}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != sizeof(fix)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return fix;
  }

  [[nodiscard]] foundation::Expected<GnssFixSubscription> subscribe_fixes(
      ipc::EventBusClient& event_bus,
      ipc::SubscribeOptions options = {ipc::DeliveryQos::DropOldest, 16U, true}) const noexcept {
    auto raw_sub = event_bus.subscribe(kGnssFixTopic.id, options);
    if (!raw_sub.has_value()) {
      return foundation::unexpected(raw_sub.error());
    }
    return GnssFixSubscription{std::move(raw_sub.value())};
  }

  [[nodiscard]] foundation::Expected<SatelliteSkyViewSubscription> subscribe_sky_views(
      ipc::EventBusClient& event_bus,
      ipc::SubscribeOptions options = {ipc::DeliveryQos::DropOldest, 8U, true}) const noexcept {
    auto raw_sub = event_bus.subscribe(kSatelliteSkyViewTopic.id, options);
    if (!raw_sub.has_value()) {
      return foundation::unexpected(raw_sub.error());
    }
    return SatelliteSkyViewSubscription{std::move(raw_sub.value())};
  }

  // --- Background Daemon GPX 1.1 Expedition Track Recording (`/sd/maps/tracks/*.gpx`) ---

  // Starts crash-safe streaming GPX 1.1 track recording inside `NavigationService`. The daemon
  // acquires and holds a dedicated internal `GnssPowerLease` until `stop_track_recording()` is
  // called so expedition logging continues seamlessly when the user switches foreground apps.
  [[nodiscard]] foundation::Status start_track_recording(
      const GpxTrackRecordingConfig& config,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status start_track_recording(
      const storage::Path& destination_gpx_path,
      std::string_view track_title_utf8 = "Gearbox6 Expedition Track",
      TrackingMode tracking_mode = TrackingMode::OutdoorCyclicEco,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    GpxTrackRecordingConfig cfg{};
    cfg.destination_gpx_path = destination_gpx_path;
    cfg.track_title_utf8.clear();
    (void)cfg.track_title_utf8.assign(track_title_utf8);
    cfg.tracking_mode = tracking_mode;
    return start_track_recording(cfg, deadline);
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_start_track_recording(
      GpxTrackRecordingConfig config,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (config.destination_gpx_path.empty()) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    const foundation::ConstScatterBuffer send_seg{reinterpret_cast<const std::uint8_t*>(&config),
                                                  sizeof(config)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::StartTrackRecording),
        std::span<const foundation::ConstScatterBuffer>{&send_seg, 1U}, {}, {}, {}, deadline,
        executor);
    co_return outcome.has_value() ? foundation::Status::ok() : outcome.error();
  }

  // Pauses point ingestion, closes the current `<trkseg>`, and syncs flushed XML blocks to SD.
  [[nodiscard]] foundation::Status pause_track_recording(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_pause_track_recording(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::PauseTrackRecording), {}, {}, {}, {}, deadline,
        executor);
    co_return outcome.has_value() ? foundation::Status::ok() : outcome.error();
  }

  // Opens a fresh `<trkseg>` inside the active `<trk>` and resumes background GPX point logging.
  [[nodiscard]] foundation::Status resume_new_track_segment(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_resume_new_track_segment(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::ResumeNewTrackSegment), {}, {}, {}, {}, deadline,
        executor);
    co_return outcome.has_value() ? foundation::Status::ok() : outcome.error();
  }

  // Finalizes `</trk></gpx>`, syncs the file to microSD, releases the daemon's recording power
  // lease, and returns the completed expedition's `TrackAccumulatedStats`.
  [[nodiscard]] foundation::Expected<TrackAccumulatedStats> stop_track_recording(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<TrackAccumulatedStats>>
  async_stop_track_recording(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    TrackAccumulatedStats final_stats{};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&final_stats),
                                              sizeof(final_stats)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::StopTrackRecording), {}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != sizeof(final_stats)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return final_stats;
  }

  [[nodiscard]] foundation::Expected<GpxTrackRecordingStatus> track_recording_status(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<GpxTrackRecordingStatus>>
  async_track_recording_status(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    GpxTrackRecordingStatus status{};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&status),
                                              sizeof(status)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::QueryTrackRecordingStatus), {}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != sizeof(status)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return status;
  }

  // --- Ephemeris Reset & Offline PPS Wall-Clock Synchronization ---

  // Issues a u-blox warm restart (clearing stale ephemeris while preserving almanac & RTC time).
  [[nodiscard]] foundation::Status trigger_warm_restart(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Disciplines the system `WallUtc` clock (`TimeSyncSource::GnssPps`) from an active 3D fix,
  // enabling offline TOTP 2FA code generation without Wi-Fi/NTP (`PRODUCT_VISION.md` §6.6).
  [[nodiscard]] foundation::Expected<system::UtcTimestamp> sync_system_clock_from_pps(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<system::UtcTimestamp>>
  async_sync_system_clock_from_pps(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    system::UtcTimestamp synced{};
    const foundation::ScatterBuffer reply_seg{reinterpret_cast<std::uint8_t*>(&synced),
                                              sizeof(synced)};
    const auto outcome = co_await rpc_.async_call_vectored(
        static_cast<ipc::MethodOrdinal>(RpcMethod::SyncSystemClockFromPps), {}, {},
        std::span<const foundation::ScatterBuffer>{&reply_seg, 1U}, {}, deadline, executor);
    if (!outcome.has_value()) {
      co_return foundation::unexpected(outcome.error());
    }
    if (outcome.value().reply_bytes_received != sizeof(synced)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    co_return synced;
  }

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::navigation
