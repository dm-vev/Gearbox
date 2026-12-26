/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   NavigationService.hpp
 *
 * World1 navigation daemon managing GNSS power leases, fix distribution,
 * GPX track recording, offline map tiles, and mesh position overlays.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Bounded track/tile caches; GNSS powered only under active lease.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/RpcServer.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Navigation/GeoCoordinate.hpp"
#include "gbx/Api/Navigation/GnssFix.hpp"
#include "gbx/Api/Navigation/GnssPowerLease.hpp"
#include "gbx/Api/Navigation/GnssSession.hpp"
#include "gbx/Api/Navigation/GpxTrackSegment.hpp"
#include "gbx/Api/Navigation/GpxWaypoint.hpp"
#include "gbx/Api/Navigation/GpxWriter.hpp"
#include "gbx/Api/Navigation/OfflineTileRepository.hpp"
#include "gbx/Api/Navigation/SatelliteSkyView.hpp"
#include "gbx/Api/Navigation/TileCoordinate.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/Storage/BufferedWriter.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::environment::navigation_service {

struct ActiveGnssLeaseRecord {
  bool occupied{false};
  api::navigation::GnssLeaseId lease_id{};
  api::system::ProcessId holder_process_id{};
  api::navigation::TrackingMode requested_mode{api::navigation::TrackingMode::Continuous1Hz};
  foundation::MonotonicTime acquired_at{};
  foundation::StaticString<api::navigation::GnssPowerLease::kMaxConsumerLabelBytes>
      consumer_label{};
};

// World1 Zero-Idle-Draw GNSS Receiver Authority, NMEA-0183 / UBX-NAV-PVT Fix Decoder,
// Crash-Safe Streaming GPX 1.1 Track Logger, and `.gbmap` Offline Tile Server daemon
// (`environment.gnss`):
//   - Enforces strict 0 mA GNSS load-switch power gating: the internal u-blox receiver is powered
//     ON strictly while `active_lease_count() > 0` (and active profile is not `Airplane`). When the
//     last `GnssPowerLease` drops or its owning `.gbx` process exits, the GNSS rail cuts to 0 mA!
//   - Parses NMEA-0183 (`$GPGGA` / `$GNGGA`) sentences and u-blox binary `UBX-NAV-PVT` frames with
//     deterministic zero-heap checksum verification into `GnssFix` and `SatelliteSkyView`
//   - Streams expedition GPX 1.1 tracks to `/sd/maps/tracks/*.gpx` with periodic `checkpoint_sync`
//   - Serves O(log N) Morton-quadkey lookups over memory-mapped `/sd/maps/*.gbmap` tile archives
class NavigationService {
 public:
  static constexpr std::size_t kMaxPowerLeases = 16U;
  static constexpr std::uint32_t kDefaultGpxCheckpointIntervalPoints = 15U;
  static constexpr std::size_t kUbxNavPvtPayloadBytes = 92U;
  static constexpr std::size_t kUbxNavDopPayloadBytes = 18U;
  static constexpr std::size_t kUbxFrameOverheadBytes = 8U;
  static constexpr api::system::ProcessId kInternalDaemonLeaseOwner{0U};
  static constexpr std::string_view kServiceName = api::navigation::kGnssServiceName;
  static constexpr std::string_view kStorageMountServiceName = "gbx.env.storage_mount";

  NavigationService() noexcept : event_loop_(frame_pool_) {}

  NavigationService(const NavigationService&) = delete;
  NavigationService& operator=(const NavigationService&) = delete;
  ~NavigationService() noexcept { (void)stop_gpx_track_recording(foundation::MonotonicTime{}); }

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] const api::navigation::GnssFix& latest_fix() const noexcept { return latest_fix_; }
  [[nodiscard]] const api::navigation::SatelliteSkyView& sky_view() const noexcept {
    return sky_view_;
  }
  [[nodiscard]] const api::navigation::TrackAccumulatedStats& active_track_stats() const noexcept {
    return track_segment_.stats();
  }
  [[nodiscard]] bool is_recording_gpx_track() const noexcept { return gpx_recording_active_; }
  [[nodiscard]] bool is_sd_volume_pinned_for_recording() const noexcept {
    return gpx_sd_volume_pin_active_;
  }
  [[nodiscard]] api::navigation::GnssLeaseId recording_power_lease_id() const noexcept {
    return recording_internal_lease_id_;
  }
  [[nodiscard]] std::uint16_t latest_pdop_hundredths() const noexcept {
    return latest_pdop_hundredths_;
  }

  // Binds an optional IPC client to `StorageMountService` so GPX track recording holds a real
  // microSD volume pin preventing safe eject / USB MSC handoff mid-expedition.
  void bind_storage_mount_client(api::ipc::RpcClient storage_mount_rpc) noexcept {
    storage_mount_rpc_ = std::move(storage_mount_rpc);
  }

  // Sets the active UTC calendar date (`YYYY-MM-DD`) used to combine NMEA `$GPGGA`/`$GNGGA`
  // `hhmmss.sss` time-of-day into a full `api::system::UtcTimestamp`.
  [[nodiscard]] foundation::Status set_active_utc_date(std::uint16_t year, std::uint8_t month,
                                                       std::uint8_t day) noexcept {
    if (!is_valid_calendar_date(year, month, day)) {
      return foundation::StatusCode::InvalidArgument;
    }
    active_utc_year_ = year;
    active_utc_month_ = month;
    active_utc_day_ = day;
    has_active_utc_date_ = true;
    return foundation::Status::ok();
  }

  // --- Strict Zero-Draw (`0 mA`) GNSS Hardware Power Lease Reference Counting ---

  void apply_communication_profile(api::power::CommunicationProfile profile,
                                   foundation::MonotonicTime now) noexcept {
    const bool entering_airplane = (profile == api::power::CommunicationProfile::Airplane);
    active_profile_ = profile;
    if (entering_airplane && rail_powered_on_) {
      transition_rail_off(now);
    } else if (!entering_airplane && count_occupied_leases() > 0U && !rail_powered_on_) {
      transition_rail_on(now);
    }
  }

  [[nodiscard]] foundation::Expected<api::navigation::GnssLeaseId> acquire_power_lease(
      api::system::ProcessId holder_pid,
      api::navigation::TrackingMode requested_mode,
      std::string_view consumer_label,
      foundation::MonotonicTime now) noexcept {
    if (active_profile_ == api::power::CommunicationProfile::Airplane) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::DeviceOffline});
    }
    for (auto& slot : leases_) {
      if (!slot.occupied) {
        const api::navigation::GnssLeaseId id{next_lease_id_++};
        slot.occupied = true;
        slot.lease_id = id;
        slot.holder_process_id = holder_pid;
        slot.requested_mode = requested_mode;
        slot.acquired_at = now;
        (void)slot.consumer_label.assign(consumer_label);
        if (!rail_powered_on_) {
          transition_rail_on(now);
        }
        recompute_effective_tracking_mode();
        return id;
      }
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::QuotaExceeded});
  }

  [[nodiscard]] foundation::Status update_lease_tracking_mode(
      api::navigation::GnssLeaseId lease_id,
      api::navigation::TrackingMode updated_mode) noexcept {
    for (auto& slot : leases_) {
      if (slot.occupied && slot.lease_id == lease_id) {
        slot.requested_mode = updated_mode;
        recompute_effective_tracking_mode();
        return foundation::Status::ok();
      }
    }
    return api::navigation::make_navigation_status(
        api::navigation::NavigationError::PowerLeaseInactive);
  }

  [[nodiscard]] foundation::Status release_power_lease(api::navigation::GnssLeaseId lease_id,
                                                       foundation::MonotonicTime now) noexcept {
    for (auto& slot : leases_) {
      if (slot.occupied && slot.lease_id == lease_id) {
        slot = ActiveGnssLeaseRecord{};
        recompute_effective_tracking_mode();
        if (count_occupied_leases() == 0U && rail_powered_on_) {
          transition_rail_off(now);
        }
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::NotFound;
  }

  void release_leases_for_process(api::system::ProcessId exited_pid,
                                  foundation::MonotonicTime now) noexcept {
    // Internal daemon recording leases (`kInternalDaemonLeaseOwner`) are owned by NavigationService
    // itself and must survive foreground Maps app exit while background GPX logging is active.
    if (exited_pid == kInternalDaemonLeaseOwner) {
      return;
    }
    bool removed = false;
    for (auto& slot : leases_) {
      if (slot.occupied && slot.holder_process_id == exited_pid) {
        slot = ActiveGnssLeaseRecord{};
        removed = true;
      }
    }
    if (removed) {
      recompute_effective_tracking_mode();
      if (count_occupied_leases() == 0U && rail_powered_on_) {
        transition_rail_off(now);
      }
    }
  }

  [[nodiscard]] api::navigation::GnssHardwarePowerReport power_report(
      foundation::MonotonicTime now) const noexcept {
    std::uint32_t total_sec = cumulative_rail_on_seconds_;
    if (rail_powered_on_ && now > rail_powered_since_) {
      total_sec +=
          static_cast<std::uint32_t>((now - rail_powered_since_).milliseconds() / 1'000LL);
    }
    return api::navigation::GnssHardwarePowerReport{
        rail_powered_on_,
        static_cast<std::uint8_t>(count_occupied_leases()),
        effective_mode_,
        total_sec,
    };
  }

  // --- Deterministic Zero-Heap NMEA-0183 & UBX-NAV-PVT Fix Parsers ---

  // Validates `$<payload>*<XX>` NMEA-0183 XOR checksum without heap allocation.
  [[nodiscard]] static constexpr bool verify_nmea0183_checksum(
      std::string_view sentence) noexcept {
    while (!sentence.empty() && (sentence.back() == '\r' || sentence.back() == '\n')) {
      sentence.remove_suffix(1U);
    }
    if (sentence.size() < 6U || sentence.front() != '$') {
      return false;
    }
    const std::size_t star = sentence.rfind('*');
    if (star == std::string_view::npos || star + 3U != sentence.size()) {
      return false;
    }
    std::uint8_t computed = 0U;
    for (std::size_t i = 1U; i < star; ++i) {
      computed ^= static_cast<std::uint8_t>(sentence[i]);
    }
    const int hi = decode_hex_digit(sentence[star + 1U]);
    const int lo = decode_hex_digit(sentence[star + 2U]);
    if (hi < 0 || lo < 0) {
      return false;
    }
    const auto expected =
        static_cast<std::uint8_t>((static_cast<unsigned>(hi) << 4U) | static_cast<unsigned>(lo));
    return computed == expected;
  }

  // Parses a checksum-verified `$GPRMC` / `$GNRMC` sentence to update the active UTC date
  // (`DDMMYY`, field 9) so subsequent `$GPGGA`/`$GNGGA` sentences produce complete UTC timestamps.
  [[nodiscard]] foundation::Status ingest_nmea_rmc_sentence(
      std::string_view sentence, foundation::MonotonicTime /*sample_time*/) noexcept {
    if (!verify_nmea0183_checksum(sentence)) {
      return foundation::StatusCode::IntegrityCheckFailed;
    }
    while (!sentence.empty() && (sentence.back() == '\r' || sentence.back() == '\n')) {
      sentence.remove_suffix(1U);
    }
    const std::size_t star = sentence.rfind('*');
    const std::string_view body = sentence.substr(1U, star - 1U);

    std::array<std::string_view, 13U> fields{};
    std::size_t field_count = 0U;
    std::size_t start = 0U;
    while (field_count < fields.size()) {
      const std::size_t comma = body.find(',', start);
      if (comma == std::string_view::npos) {
        fields[field_count++] = body.substr(start);
        break;
      }
      fields[field_count++] = body.substr(start, comma - start);
      start = comma + 1U;
    }
    if (field_count < 10U || (!fields[0].ends_with("RMC"))) {
      return foundation::StatusCode::MalformedPayload;
    }
    if (fields[9].size() == 6U) {
      std::uint16_t dd = 0U;
      std::uint16_t mm = 0U;
      std::uint16_t yy = 0U;
      if (parse_fixed_digits(fields[9].substr(0U, 2U), dd) &&
          parse_fixed_digits(fields[9].substr(2U, 2U), mm) &&
          parse_fixed_digits(fields[9].substr(4U, 2U), yy)) {
        const auto full_year = static_cast<std::uint16_t>((yy >= 80U) ? (1900U + yy) : (2000U + yy));
        (void)set_active_utc_date(full_year, static_cast<std::uint8_t>(mm),
                                  static_cast<std::uint8_t>(dd));
      }
    }
    return foundation::Status::ok();
  }

  // Parses a checksum-verified `$GPGGA` / `$GNGGA` sentence into `latest_fix_` and logs to GPX if
  // recording is active and `latest_fix_.is_track_recording_grade()`.
  [[nodiscard]] foundation::Status ingest_nmea_gga_sentence(
      std::string_view sentence, foundation::MonotonicTime sample_time) noexcept {
    if (!verify_nmea0183_checksum(sentence)) {
      return foundation::StatusCode::IntegrityCheckFailed;
    }
    while (!sentence.empty() && (sentence.back() == '\r' || sentence.back() == '\n')) {
      sentence.remove_suffix(1U);
    }
    const std::size_t star = sentence.rfind('*');
    const std::string_view body = sentence.substr(1U, star - 1U);

    std::array<std::string_view, 15U> fields{};
    std::size_t field_count = 0U;
    std::size_t start = 0U;
    while (field_count < fields.size()) {
      const std::size_t comma = body.find(',', start);
      if (comma == std::string_view::npos) {
        fields[field_count++] = body.substr(start);
        break;
      }
      fields[field_count++] = body.substr(start, comma - start);
      start = comma + 1U;
    }
    if (field_count < 10U || (!fields[0].ends_with("GGA"))) {
      return foundation::StatusCode::MalformedPayload;
    }

    const std::uint32_t fix_ind = parse_u32_simple(fields[6]);
    api::navigation::GnssFix fix = latest_fix_;
    fix.sample_monotonic_time = sample_time;
    fix.satellites_used = static_cast<std::uint8_t>(parse_u32_simple(fields[7]));
    if (const auto parsed_utc = parse_nmea_hhmmss_with_active_date(fields[1]);
        parsed_utc.has_value()) {
      fix.utc_timestamp = parsed_utc.value();
    }

    // Standard NMEA-0183 GGA quality indicator mapping:
    //   0 = Invalid/No fix
    //   1 = Autonomous GPS/GNSS fix -> Fix3D (downgraded to Fix2D if altitude missing)
    //   2 = DGPS / SBAS differential fix -> DifferentialSbas
    //   3 = PPS fix -> Fix3D
    //   4, 5 = RTK Fixed / Float -> DifferentialSbas
    //   6 (Estimated/Dead-Reckoning), 7 (Manual), 8 (Simulation) -> NoFix (never SBAS!)
    switch (fix_ind) {
      case 1U:
      case 3U:
        fix.quality = api::navigation::FixQuality::Fix3D;
        break;
      case 2U:
      case 4U:
      case 5U:
        fix.quality = api::navigation::FixQuality::DifferentialSbas;
        break;
      default:
        fix.quality = api::navigation::FixQuality::NoFix;
        latest_fix_ = fix;
        return foundation::Status::ok();
    }

    std::int32_t lat_e7 = 0;
    std::int32_t lon_e7 = 0;
    if (!parse_nmea_ddmm_to_e7(fields[2], fields[3], true, lat_e7) ||
        !parse_nmea_ddmm_to_e7(fields[4], fields[5], false, lon_e7)) {
      return foundation::StatusCode::MalformedPayload;
    }

    std::int64_t hdop_scaled = 9999LL;
    if (api::navigation::GeoCoordinate::parse_fixed_decimal(fields[8], 2U, hdop_scaled) &&
        hdop_scaled >= 0LL && hdop_scaled <= 9999LL) {
      fix.hdop_hundredths = static_cast<std::uint16_t>(hdop_scaled);
    }

    std::int64_t alt_mm = 0LL;
    const bool has_alt =
        !fields[9].empty() &&
        api::navigation::GeoCoordinate::parse_fixed_decimal(fields[9], 3U, alt_mm);
    fix.coordinate = api::navigation::GeoCoordinate::from_e7(
        lat_e7, lon_e7, static_cast<std::int32_t>(alt_mm), has_alt);
    if (!has_alt && fix.quality == api::navigation::FixQuality::Fix3D) {
      fix.quality = api::navigation::FixQuality::Fix2D;
    }

    commit_decoded_fix(fix);
    return foundation::Status::ok();
  }

  // Decodes a 26-byte u-blox `UBX-NAV-DOP` (`0xB5 0x62 0x01 0x04`) frame carrying exact `hDOP`
  // (offset 12) and `vDOP` (offset 10) distinct from `UBX-NAV-PVT`'s 3D `pDOP`.
  [[nodiscard]] foundation::Status ingest_ubx_nav_dop_frame(
      std::span<const std::uint8_t> frame_bytes, foundation::MonotonicTime sample_time) noexcept {
    if (frame_bytes.size() < (kUbxNavDopPayloadBytes + kUbxFrameOverheadBytes)) {
      return foundation::StatusCode::BufferTooSmall;
    }
    if (frame_bytes[0] != 0xB5U || frame_bytes[1] != 0x62U || frame_bytes[2] != 0x01U ||
        frame_bytes[3] != 0x04U) {
      return foundation::StatusCode::MalformedPayload;
    }
    const std::uint16_t len = foundation::read_little_endian_u16(frame_bytes.data() + 4U);
    if (len != kUbxNavDopPayloadBytes ||
        frame_bytes.size() < static_cast<std::size_t>(len) + kUbxFrameOverheadBytes) {
      return foundation::StatusCode::MalformedPayload;
    }
    if (!verify_ubx_fletcher_checksum(frame_bytes, kUbxNavDopPayloadBytes)) {
      return foundation::StatusCode::IntegrityCheckFailed;
    }
    const std::uint8_t* p = frame_bytes.data() + 6U;
    latest_pdop_hundredths_ = foundation::read_little_endian_u16(p + 6U);
    cached_ubx_vdop_hundredths_ = foundation::read_little_endian_u16(p + 10U);
    cached_ubx_hdop_hundredths_ = foundation::read_little_endian_u16(p + 12U);
    cached_ubx_dop_timestamp_ = sample_time;
    has_cached_ubx_dop_ = true;
    return foundation::Status::ok();
  }

  // Decodes a 100-byte u-blox `UBX-NAV-PVT` (`0xB5 0x62 0x01 0x07`) binary frame with 8-bit
  // Fletcher checksum verification (`CK_A`, `CK_B`), full UTC timestamp decoding, and accurate
  // HDOP/VDOP separation (never mislabeling raw 3D `pDOP` as `hDOP`).
  [[nodiscard]] foundation::Status ingest_ubx_nav_pvt_frame(
      std::span<const std::uint8_t> frame_bytes, foundation::MonotonicTime sample_time) noexcept {
    if (frame_bytes.size() < (kUbxNavPvtPayloadBytes + kUbxFrameOverheadBytes)) {
      return foundation::StatusCode::BufferTooSmall;
    }
    if (frame_bytes[0] != 0xB5U || frame_bytes[1] != 0x62U || frame_bytes[2] != 0x01U ||
        frame_bytes[3] != 0x07U) {
      return foundation::StatusCode::MalformedPayload;
    }
    const std::uint16_t len = foundation::read_little_endian_u16(frame_bytes.data() + 4U);
    if (len != kUbxNavPvtPayloadBytes ||
        frame_bytes.size() < static_cast<std::size_t>(len) + kUbxFrameOverheadBytes) {
      return foundation::StatusCode::MalformedPayload;
    }
    if (!verify_ubx_fletcher_checksum(frame_bytes, kUbxNavPvtPayloadBytes)) {
      return foundation::StatusCode::IntegrityCheckFailed;
    }

    const std::uint8_t* p = frame_bytes.data() + 6U;
    const std::uint16_t utc_year = foundation::read_little_endian_u16(p + 4U);
    const std::uint8_t utc_month = p[6U];
    const std::uint8_t utc_day = p[7U];
    const std::uint8_t utc_hour = p[8U];
    const std::uint8_t utc_min = p[9U];
    const std::uint8_t utc_sec = p[10U];
    const std::uint8_t valid_flags = p[11U];
    const auto utc_nano = static_cast<std::int32_t>(foundation::read_little_endian_u32(p + 16U));

    const std::uint8_t fix_type = p[20U];
    const std::uint8_t fix_flags = p[21U];
    const bool gnss_fix_ok = (fix_flags & 0x01U) != 0U;

    api::navigation::GnssFix fix{};
    fix.sample_monotonic_time = sample_time;
    fix.satellites_used = p[23U];

    // Populate UTC timestamp whenever date & time fields are valid (`validDate` & `validTime` or
    // valid calendar tuple).
    const bool ubx_date_time_flagged = ((valid_flags & 0x03U) == 0x03U);
    if ((ubx_date_time_flagged || valid_flags == 0U) &&
        is_valid_calendar_date(utc_year, utc_month, utc_day) &&
        utc_hour <= 23U && utc_min <= 59U && utc_sec <= 60U) {
      (void)set_active_utc_date(utc_year, utc_month, utc_day);
      const std::int64_t unix_sec =
          civil_to_unix_seconds(utc_year, utc_month, utc_day, utc_hour, utc_min, utc_sec);
      fix.utc_timestamp = api::system::UtcTimestamp::from_components_normalized(
          unix_sec, static_cast<std::int64_t>(utc_nano), api::system::TimeSyncSource::GnssPps);
    }

    if (!gnss_fix_ok || fix_type < 2U) {
      fix.quality = api::navigation::FixQuality::NoFix;
      latest_fix_ = fix;
      return foundation::Status::ok();
    }
    const bool diff_soln = (fix_flags & 0x02U) != 0U;
    fix.quality = diff_soln ? api::navigation::FixQuality::DifferentialSbas
                            : ((fix_type >= 3U) ? api::navigation::FixQuality::Fix3D
                                                : api::navigation::FixQuality::Fix2D);

    const auto lon_e7 = static_cast<std::int32_t>(foundation::read_little_endian_u32(p + 24U));
    const auto lat_e7 = static_cast<std::int32_t>(foundation::read_little_endian_u32(p + 28U));
    const auto h_msl_mm = static_cast<std::int32_t>(foundation::read_little_endian_u32(p + 36U));
    fix.coordinate =
        api::navigation::GeoCoordinate::from_e7(lat_e7, lon_e7, h_msl_mm, fix_type >= 3U);
    fix.horizontal_accuracy_mm = foundation::read_little_endian_u32(p + 40U);
    fix.vertical_accuracy_mm = foundation::read_little_endian_u32(p + 44U);

    const auto g_speed = static_cast<std::int32_t>(foundation::read_little_endian_u32(p + 60U));
    fix.ground_speed_mm_s = (g_speed > 0) ? static_cast<std::uint32_t>(g_speed) : 0U;
    const auto head_1e5 = static_cast<std::int32_t>(foundation::read_little_endian_u32(p + 64U));
    if (head_1e5 >= 0) {
      fix.heading_decidegrees = static_cast<std::uint16_t>((head_1e5 / 10'000) % 3600);
    }

    // Offset 76 in `UBX-NAV-PVT` is 3D `pDOP` (`pDOP^2 = hDOP^2 + vDOP^2`), NOT `hDOP`!
    // Prefer exact `hDOP`/`vDOP` from a recent `UBX-NAV-DOP` frame; otherwise decompose `pDOP`
    // using `(hAcc, vAcc)` variance ratio so `hdop_hundredths` is never inflated to raw 3D `pDOP`.
    const std::uint16_t pdop_hundredths = foundation::read_little_endian_u16(p + 76U);
    latest_pdop_hundredths_ = pdop_hundredths;
    const bool dop_cache_fresh =
        has_cached_ubx_dop_ && sample_time >= cached_ubx_dop_timestamp_ &&
        (sample_time - cached_ubx_dop_timestamp_) <= foundation::Duration::from_seconds(2);
    if (dop_cache_fresh && cached_ubx_hdop_hundredths_ > 0U) {
      fix.hdop_hundredths = cached_ubx_hdop_hundredths_;
      fix.vdop_hundredths =
          (cached_ubx_vdop_hundredths_ > 0U) ? cached_ubx_vdop_hundredths_ : pdop_hundredths;
    } else if (pdop_hundredths > 0U) {
      const std::uint64_t h_acc = fix.horizontal_accuracy_mm;
      const std::uint64_t v_acc = fix.vertical_accuracy_mm;
      if (h_acc > 0ULL && v_acc > 0ULL) {
        const std::uint64_t norm = integer_sqrt_u64((h_acc * h_acc) + (v_acc * v_acc));
        if (norm > 0ULL) {
          const std::uint64_t est_h = (static_cast<std::uint64_t>(pdop_hundredths) * h_acc) / norm;
          const std::uint64_t est_v = (static_cast<std::uint64_t>(pdop_hundredths) * v_acc) / norm;
          fix.hdop_hundredths = static_cast<std::uint16_t>(est_h > 0ULL ? est_h : 1U);
          fix.vdop_hundredths = static_cast<std::uint16_t>(est_v > 0ULL ? est_v : 1U);
        } else {
          fix.hdop_hundredths = static_cast<std::uint16_t>((pdop_hundredths * 707U) / 1000U);
          fix.vdop_hundredths = static_cast<std::uint16_t>((pdop_hundredths * 707U) / 1000U);
        }
      } else {
        // Without vertical/horizontal accuracy split, approximate isotropic `hDOP = pDOP / sqrt(2)`.
        const std::uint16_t iso = static_cast<std::uint16_t>((pdop_hundredths * 707U) / 1000U);
        fix.hdop_hundredths = (iso > 0U) ? iso : 1U;
        fix.vdop_hundredths = (iso > 0U) ? iso : 1U;
      }
    }

    commit_decoded_fix(fix);
    return foundation::Status::ok();
  }

  void update_satellite_sky_view(const api::navigation::SatelliteSkyView& snapshot) noexcept {
    sky_view_ = snapshot;
    latest_fix_.satellites_in_view = static_cast<std::uint8_t>(sky_view_.total_in_view());
  }

  // --- Crash-Safe Streaming GPX 1.1 Expedition Track Logger (`/sd/maps/tracks/*.gpx`) ---

  // Starts streaming GPX 1.1 logging while acquiring BOTH an internal daemon `GnssPowerLease`
  // (so closing the foreground Maps app never cuts GNSS power mid-hike) and a `StorageMountService`
  // SD volume pin (so safe SD eject / USB MSC handoff cannot unmount `/sd` underneath the writer).
  [[nodiscard]] foundation::Status start_gpx_track_recording(
      const api::storage::Path& destination_gpx_path,
      std::string_view track_title_utf8 = "Gearbox6 Expedition Track",
      foundation::MonotonicTime now = foundation::MonotonicTime{}) noexcept {
    if (gpx_recording_active_) {
      return foundation::StatusCode::AlreadyExists;
    }
    const auto internal_lease = acquire_power_lease(
        kInternalDaemonLeaseOwner, api::navigation::TrackingMode::Continuous1Hz,
        "env.gnss.gpx_recorder", now);
    if (!internal_lease.has_value()) {
      return internal_lease.error();
    }

    auto opened = api::storage::File::open(
        destination_gpx_path, api::storage::OpenOptions::write_create_truncate());
    if (!opened.has_value()) {
      (void)release_power_lease(internal_lease.value(), now);
      return opened.error();
    }
    gpx_file_ = std::move(opened.value());
    gpx_buffered_writer_.emplace(gpx_file_);
    gpx_writer_.emplace(gpx_buffered_writer_.value());

    foundation::Status st = gpx_writer_.value().begin_document(track_title_utf8);
    if (!st.is_ok()) {
      reset_gpx_writer_handles();
      (void)release_power_lease(internal_lease.value(), now);
      return st;
    }
    st = gpx_writer_.value().begin_track(track_title_utf8);
    if (!st.is_ok()) {
      reset_gpx_writer_handles();
      (void)release_power_lease(internal_lease.value(), now);
      return st;
    }
    st = gpx_writer_.value().begin_track_segment();
    if (!st.is_ok()) {
      reset_gpx_writer_handles();
      (void)release_power_lease(internal_lease.value(), now);
      return st;
    }

    track_segment_.reset();
    points_since_last_checkpoint_ = 0U;
    recording_internal_lease_id_ = internal_lease.value();
    gpx_sd_volume_pin_active_ = true;
    notify_storage_mount_volume_pin(/*acquire=*/true);
    gpx_recording_active_ = true;
    return gpx_writer_.value().checkpoint_sync();
  }

  [[nodiscard]] foundation::Status stop_gpx_track_recording(
      foundation::MonotonicTime now = foundation::MonotonicTime{}) noexcept {
    if (!gpx_recording_active_ || !gpx_writer_.has_value()) {
      return foundation::Status::ok();
    }
    const foundation::Status fin_st = gpx_writer_.value().finalize_document(true);
    reset_gpx_writer_handles();
    gpx_recording_active_ = false;
    if (gpx_sd_volume_pin_active_) {
      notify_storage_mount_volume_pin(/*acquire=*/false);
      gpx_sd_volume_pin_active_ = false;
    }
    if (recording_internal_lease_id_.is_valid()) {
      (void)release_power_lease(recording_internal_lease_id_, now);
      recording_internal_lease_id_ = api::navigation::GnssLeaseId::invalid();
    }
    return fin_st;
  }

  // --- `.gbmap` Single-File Offline Tile Repository Server ---

  [[nodiscard]] foundation::Status mount_offline_tile_archive(
      const api::storage::Path& gbmap_archive_path, bool prefer_memory_mapped = true) noexcept {
    auto repo =
        api::navigation::OfflineTileRepository::open(gbmap_archive_path, prefer_memory_mapped);
    if (!repo.has_value()) {
      return repo.error();
    }
    tile_repository_ = std::move(repo.value());
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<std::size_t> read_offline_tile(
      api::navigation::TileCoordinate tile, std::span<std::uint8_t> out_buffer) const noexcept {
    if (!tile_repository_.is_open()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    }
    return tile_repository_.read_tile_into(tile, out_buffer);
  }

  [[nodiscard]] const api::navigation::OfflineTileRepository& tile_repository() const noexcept {
    return tile_repository_;
  }

  [[nodiscard]] coroutines::Task<foundation::Status> run_service_loop(
      api::ipc::ServiceDirectory& directory,
      api::ipc::EventBusClient& event_bus) noexcept;

 private:
  static constexpr std::uint16_t kPulseAcquireVolumePin = 0x0401U;
  static constexpr std::uint16_t kPulseReleaseVolumePin = 0x0402U;

  void notify_storage_mount_volume_pin(bool acquire) const noexcept {
    if (storage_mount_rpc_.is_connected()) {
      (void)storage_mount_rpc_.send_user_pulse(
          acquire ? kPulseAcquireVolumePin : kPulseReleaseVolumePin, 0U);
    }
  }

  [[nodiscard]] static constexpr bool verify_ubx_fletcher_checksum(
      std::span<const std::uint8_t> frame_bytes, std::size_t payload_len) noexcept {
    std::uint8_t ck_a = 0U;
    std::uint8_t ck_b = 0U;
    for (std::size_t i = 2U; i < 6U + payload_len; ++i) {
      ck_a = static_cast<std::uint8_t>(ck_a + frame_bytes[i]);
      ck_b = static_cast<std::uint8_t>(ck_b + ck_a);
    }
    return ck_a == frame_bytes[6U + payload_len] && ck_b == frame_bytes[7U + payload_len];
  }

  [[nodiscard]] static constexpr std::uint64_t integer_sqrt_u64(std::uint64_t value) noexcept {
    std::uint64_t bit = 1ULL << 62U;
    while (bit > value) {
      bit >>= 2U;
    }
    std::uint64_t res = 0ULL;
    while (bit != 0ULL) {
      if (value >= res + bit) {
        value -= res + bit;
        res = (res >> 1U) + bit;
      } else {
        res >>= 1U;
      }
      bit >>= 2U;
    }
    return res;
  }

  [[nodiscard]] static constexpr bool is_leap_year(std::uint16_t year) noexcept {
    return ((year % 4U) == 0U && (year % 100U) != 0U) || ((year % 400U) == 0U);
  }

  [[nodiscard]] static constexpr bool is_valid_calendar_date(
      std::uint16_t year, std::uint8_t month, std::uint8_t day) noexcept {
    if (year < 1970U || year > 2199U || month < 1U || month > 12U || day < 1U) {
      return false;
    }
    constexpr std::array<std::uint8_t, 12U> kDaysInMonth = {
        31U, 28U, 31U, 30U, 31U, 30U, 31U, 31U, 30U, 31U, 30U, 31U};
    const std::uint8_t max_day =
        (month == 2U && is_leap_year(year)) ? 29U : kDaysInMonth[month - 1U];
    return day <= max_day;
  }

  // Exact civil calendar date + UTC time-of-day -> Unix epoch seconds (Howard Hinnant algorithm).
  [[nodiscard]] static constexpr std::int64_t civil_to_unix_seconds(
      std::uint16_t year, std::uint8_t month, std::uint8_t day,
      std::uint8_t hour, std::uint8_t minute, std::uint8_t second) noexcept {
    std::int64_t y = static_cast<std::int64_t>(year) - ((month <= 2U) ? 1LL : 0LL);
    const std::int64_t era = (y >= 0LL ? y : y - 399LL) / 400LL;
    const auto yoe = static_cast<std::uint64_t>(y - (era * 400LL));
    const auto m_adj = static_cast<std::uint64_t>(month > 2U ? (month - 3U) : (month + 9U));
    const std::uint64_t doy = ((153ULL * m_adj) + 2ULL) / 5ULL + static_cast<std::uint64_t>(day) - 1ULL;
    const std::uint64_t doe = (yoe * 365ULL) + (yoe / 4ULL) - (yoe / 100ULL) + doy;
    const std::int64_t days_since_epoch =
        (era * 146097LL) + static_cast<std::int64_t>(doe) - 719468LL;
    return (days_since_epoch * 86400LL) + (static_cast<std::int64_t>(hour) * 3600LL) +
           (static_cast<std::int64_t>(minute) * 60LL) + static_cast<std::int64_t>(second);
  }

  [[nodiscard]] static constexpr bool parse_fixed_digits(std::string_view sv,
                                                         std::uint16_t& out_val) noexcept {
    if (sv.empty()) {
      return false;
    }
    std::uint32_t acc = 0U;
    for (const char ch : sv) {
      if (ch < '0' || ch > '9') {
        return false;
      }
      acc = (acc * 10U) + static_cast<std::uint32_t>(ch - '0');
    }
    if (acc > 0xFFFFU) {
      return false;
    }
    out_val = static_cast<std::uint16_t>(acc);
    return true;
  }

  [[nodiscard]] foundation::Optional<api::system::UtcTimestamp>
  parse_nmea_hhmmss_with_active_date(std::string_view hhmmss) const noexcept {
    if (hhmmss.size() < 6U) {
      return foundation::kNullOpt;
    }
    std::uint16_t hh = 0U;
    std::uint16_t mm = 0U;
    std::uint16_t ss = 0U;
    if (!parse_fixed_digits(hhmmss.substr(0U, 2U), hh) ||
        !parse_fixed_digits(hhmmss.substr(2U, 2U), mm) ||
        !parse_fixed_digits(hhmmss.substr(4U, 2U), ss) ||
        hh > 23U || mm > 59U || ss > 60U) {
      return foundation::kNullOpt;
    }
    std::int64_t nanos = 0LL;
    if (hhmmss.size() > 7U && hhmmss[6] == '.') {
      std::uint64_t scale = 100'000'000ULL;
      for (std::size_t idx = 7U; idx < hhmmss.size() && scale > 0ULL; ++idx) {
        const char ch = hhmmss[idx];
        if (ch < '0' || ch > '9') {
          break;
        }
        nanos += static_cast<std::int64_t>(static_cast<std::uint64_t>(ch - '0') * scale);
        scale /= 10ULL;
      }
    }

    std::int64_t day_base_sec = 0LL;
    if (has_active_utc_date_) {
      day_base_sec =
          civil_to_unix_seconds(active_utc_year_, active_utc_month_, active_utc_day_, 0U, 0U, 0U);
    } else if (latest_fix_.utc_timestamp.unix_seconds > 0LL) {
      day_base_sec = (latest_fix_.utc_timestamp.unix_seconds / 86400LL) * 86400LL;
    } else if (const auto sys_now = api::system::SystemClock::now_utc();
               sys_now.has_value() && sys_now.value().unix_seconds > 0LL) {
      day_base_sec = (sys_now.value().unix_seconds / 86400LL) * 86400LL;
    }
    const std::int64_t unix_sec = day_base_sec + (static_cast<std::int64_t>(hh) * 3600LL) +
                                  (static_cast<std::int64_t>(mm) * 60LL) +
                                  static_cast<std::int64_t>(ss);
    return api::system::UtcTimestamp::from_components_normalized(
        unix_sec, nanos, api::system::TimeSyncSource::GnssPps);
  }

  [[nodiscard]] static constexpr int decode_hex_digit(char ch) noexcept {
    if (ch >= '0' && ch <= '9') {
      return ch - '0';
    }
    if (ch >= 'A' && ch <= 'F') {
      return 10 + (ch - 'A');
    }
    if (ch >= 'a' && ch <= 'f') {
      return 10 + (ch - 'a');
    }
    return -1;
  }

  [[nodiscard]] static constexpr std::uint32_t parse_u32_simple(std::string_view sv) noexcept {
    std::uint32_t val = 0U;
    for (const char ch : sv) {
      if (ch < '0' || ch > '9') {
        break;
      }
      val = (val * 10U) + static_cast<std::uint32_t>(ch - '0');
    }
    return val;
  }

  // Converts NMEA `DDMM.MMMMM` (latitude) or `DDDMM.MMMMM` (longitude) + hemisphere (`N/S/E/W`)
  // into signed WGS84 `1e-7` degrees using pure 64-bit integer arithmetic.
  [[nodiscard]] static constexpr bool parse_nmea_ddmm_to_e7(
      std::string_view ddmm, std::string_view hemisphere, bool is_latitude,
      std::int32_t& out_e7) noexcept {
    const std::size_t deg_digits = is_latitude ? 2U : 3U;
    if (ddmm.size() < deg_digits + 2U || hemisphere.size() != 1U) {
      return false;
    }
    std::uint32_t whole_deg = 0U;
    for (std::size_t i = 0U; i < deg_digits; ++i) {
      if (ddmm[i] < '0' || ddmm[i] > '9') {
        return false;
      }
      whole_deg = (whole_deg * 10U) + static_cast<std::uint32_t>(ddmm[i] - '0');
    }

    std::int64_t minutes_e7 = 0LL;
    if (!api::navigation::GeoCoordinate::parse_fixed_decimal(ddmm.substr(deg_digits), 7U,
                                                             minutes_e7) ||
        minutes_e7 < 0LL || minutes_e7 >= 600'000'000LL) {
      return false;
    }
    const std::int64_t total_e7 =
        (static_cast<std::int64_t>(whole_deg) * 10'000'000LL) + ((minutes_e7 + 30LL) / 60LL);

    const char hemi = hemisphere[0];
    if (is_latitude) {
      if (hemi != 'N' && hemi != 'S') {
        return false;
      }
      if (total_e7 > api::navigation::GeoCoordinate::kMaxLatitudeE7) {
        return false;
      }
      out_e7 = static_cast<std::int32_t>((hemi == 'S') ? -total_e7 : total_e7);
    } else {
      if (hemi != 'E' && hemi != 'W') {
        return false;
      }
      if (total_e7 > api::navigation::GeoCoordinate::kMaxLongitudeE7) {
        return false;
      }
      out_e7 = static_cast<std::int32_t>((hemi == 'W') ? -total_e7 : total_e7);
    }
    return true;
  }

  [[nodiscard]] std::size_t count_occupied_leases() const noexcept {
    std::size_t n = 0U;
    for (const auto& slot : leases_) {
      if (slot.occupied) {
        ++n;
      }
    }
    return n;
  }

  void recompute_effective_tracking_mode() noexcept {
    bool any_5hz = false;
    bool any_1hz = false;
    for (const auto& slot : leases_) {
      if (!slot.occupied) {
        continue;
      }
      if (slot.requested_mode == api::navigation::TrackingMode::HighRate5Hz) {
        any_5hz = true;
      } else if (slot.requested_mode == api::navigation::TrackingMode::Continuous1Hz) {
        any_1hz = true;
      }
    }
    if (any_5hz) {
      effective_mode_ = api::navigation::TrackingMode::HighRate5Hz;
    } else if (any_1hz) {
      effective_mode_ = api::navigation::TrackingMode::Continuous1Hz;
    } else {
      effective_mode_ = api::navigation::TrackingMode::OutdoorCyclicEco;
    }
  }

  void transition_rail_on(foundation::MonotonicTime now) noexcept {
    rail_powered_on_ = true;
    rail_powered_since_ = now;
  }

  void transition_rail_off(foundation::MonotonicTime now) noexcept {
    if (rail_powered_on_ && now > rail_powered_since_) {
      cumulative_rail_on_seconds_ +=
          static_cast<std::uint32_t>((now - rail_powered_since_).milliseconds() / 1'000LL);
    }
    rail_powered_on_ = false;
  }

  void commit_decoded_fix(const api::navigation::GnssFix& fix) noexcept {
    latest_fix_ = fix;
    if (gpx_recording_active_ && gpx_writer_.has_value() && fix.is_track_recording_grade()) {
      const api::navigation::GpxTrackPoint pt =
          api::navigation::GpxTrackPoint::from_gnss_fix(fix);
      track_segment_.record_point(pt);
      if (gpx_writer_.value().write_track_point(pt).is_ok()) {
        ++points_since_last_checkpoint_;
        if (points_since_last_checkpoint_ >= kDefaultGpxCheckpointIntervalPoints) {
          (void)gpx_writer_.value().checkpoint_sync();
          points_since_last_checkpoint_ = 0U;
        }
      }
    }
  }

  void reset_gpx_writer_handles() noexcept {
    gpx_writer_.reset();
    gpx_buffered_writer_.reset();
    (void)gpx_file_.close();
  }

  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  api::power::CommunicationProfile active_profile_{api::power::CommunicationProfile::Normal};
  std::array<ActiveGnssLeaseRecord, kMaxPowerLeases> leases_{};
  std::uint64_t next_lease_id_{1ULL};
  bool rail_powered_on_{false};
  foundation::MonotonicTime rail_powered_since_{};
  std::uint32_t cumulative_rail_on_seconds_{0U};
  api::navigation::TrackingMode effective_mode_{api::navigation::TrackingMode::Continuous1Hz};

  api::navigation::GnssFix latest_fix_{};
  api::navigation::SatelliteSkyView sky_view_{};

  bool has_active_utc_date_{false};
  std::uint16_t active_utc_year_{1970U};
  std::uint8_t active_utc_month_{1U};
  std::uint8_t active_utc_day_{1U};

  std::uint16_t latest_pdop_hundredths_{9999U};
  bool has_cached_ubx_dop_{false};
  std::uint16_t cached_ubx_hdop_hundredths_{9999U};
  std::uint16_t cached_ubx_vdop_hundredths_{9999U};
  foundation::MonotonicTime cached_ubx_dop_timestamp_{};

  bool gpx_recording_active_{false};
  bool gpx_sd_volume_pin_active_{false};
  api::navigation::GnssLeaseId recording_internal_lease_id_{};
  api::ipc::RpcClient storage_mount_rpc_{};
  api::storage::File gpx_file_{};
  foundation::Optional<api::storage::InlineBufferedWriter<1024U>> gpx_buffered_writer_{};
  foundation::Optional<api::navigation::GpxWriter> gpx_writer_{};
  api::navigation::GpxTrackSegment track_segment_{};
  std::uint32_t points_since_last_checkpoint_{0U};

  api::navigation::OfflineTileRepository tile_repository_{};
};

}  // namespace gbx::environment::navigation_service
