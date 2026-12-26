/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   GpxWriter.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for gpx writer.
 * Primary types: GpxWriter, WriterPhase.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Navigation/GeoCoordinate.hpp"
#include "gbx/Api/Navigation/GpxTrackSegment.hpp"
#include "gbx/Api/Navigation/GpxWaypoint.hpp"
#include "gbx/Api/Storage/AtomicFileCommitter.hpp"
#include "gbx/Api/Storage/BufferedWriter.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::navigation {

namespace detail {

// Inverse Howard Hinnant civil date conversion from Unix epoch seconds -> `YYYY-MM-DDTHH:MM:SSZ`.
[[nodiscard]] inline foundation::StaticString<28> format_iso8601_utc(
    const system::UtcTimestamp& utc) noexcept {
  foundation::StaticString<28> out{};
  std::int64_t total_sec = (utc.unix_seconds >= 0LL) ? utc.unix_seconds : 0LL;
  const std::int64_t z_days = (total_sec / 86'400LL) + 719468LL;
  const auto sec_of_day = static_cast<std::uint32_t>(total_sec % 86'400LL);

  const std::int64_t era = (z_days >= 0LL ? z_days : z_days - 146096LL) / 146097LL;
  const auto doe = static_cast<std::uint32_t>(z_days - era * 146097LL);
  const std::uint32_t yoe = (doe - doe / 1460U + doe / 36524U - doe / 146096U) / 365U;
  const std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400LL;
  const std::uint32_t doy = doe - (365U * yoe + yoe / 4U - yoe / 100U);
  const std::uint32_t mp = (5U * doy + 2U) / 153U;
  const std::uint32_t day = doy - (153U * mp + 2U) / 5U + 1U;
  const std::uint32_t month = (mp < 10U) ? (mp + 3U) : (mp - 9U);
  const auto year = static_cast<std::uint32_t>(y + ((month <= 2U) ? 1LL : 0LL));

  const std::uint32_t hour = sec_of_day / 3600U;
  const std::uint32_t minute = (sec_of_day % 3600U) / 60U;
  const std::uint32_t second = sec_of_day % 60U;

  auto append_two_digits = [&out](std::uint32_t v) noexcept {
    (void)out.append_char(static_cast<char>('0' + ((v / 10U) % 10U)));
    (void)out.append_char(static_cast<char>('0' + (v % 10U)));
  };

  (void)out.append_char(static_cast<char>('0' + ((year / 1000U) % 10U)));
  (void)out.append_char(static_cast<char>('0' + ((year / 100U) % 10U)));
  append_two_digits(year % 100U);
  (void)out.append_char('-');
  append_two_digits(month);
  (void)out.append_char('-');
  append_two_digits(day);
  (void)out.append_char('T');
  append_two_digits(hour);
  (void)out.append_char(':');
  append_two_digits(minute);
  (void)out.append_char(':');
  append_two_digits(second);
  (void)out.append_char('Z');
  return out;
}

}  // namespace detail

// Crash-safe streaming GPX 1.1 XML exporter writing waypoints (`<wpt>`), planned navigation routes
// (`<rte>`/`<rtept>`), and active outdoor hike tracks (`<trk>`/`<trkseg>`/`<trkpt>`, including
// lossless `<extensions><gbx:speed_mm_s>` round-tripping) to `/sd/maps/tracks/*.gpx` via
// `storage::BufferedWriter` (with periodic `checkpoint_sync()` barriers so LiPo depletion mid-hike
// preserves synced points) plus atomic full-file export via `storage::AtomicFileCommitter`.
class GpxWriter {
 public:
  enum class WriterPhase : std::uint8_t {
    Uninitialized = 0,
    DocumentOpen = 1,
    TrackOpen = 2,
    SegmentOpen = 3,
    Finalized = 4,
    RouteOpen = 5,
  };

  explicit GpxWriter(storage::BufferedWriter& writer) noexcept : writer_(&writer) {}

  GpxWriter(const GpxWriter&) = delete;
  GpxWriter& operator=(const GpxWriter&) = delete;

  [[nodiscard]] WriterPhase phase() const noexcept { return phase_; }
  [[nodiscard]] std::uint32_t points_written() const noexcept { return points_written_; }
  [[nodiscard]] std::uint32_t waypoints_written() const noexcept { return waypoints_written_; }
  [[nodiscard]] std::uint32_t route_points_written() const noexcept {
    return route_points_written_;
  }

  [[nodiscard]] foundation::Status begin_document(
      std::string_view document_title_utf8 = {},
      std::string_view creator = "Gearbox6 OS T-Deck Plus") noexcept {
    if (writer_ == nullptr || phase_ != WriterPhase::Uninitialized) {
      return make_navigation_status(NavigationError::GpxWriterInvalidState);
    }
    foundation::Status st = writer_->write_line("<?xml version=\"1.0\" encoding=\"UTF-8\"?>");
    if (!st.is_ok()) return st;
    st = writer_->write_text("<gpx version=\"1.1\" creator=\"");
    if (!st.is_ok()) return st;
    st = write_xml_escaped(creator);
    if (!st.is_ok()) return st;
    st = writer_->write_line(
        "\" xmlns=\"http://www.topografix.com/GPX/1/1\" xmlns:gbx=\"https://gearbox6.os/gpx/1\">");
    if (!st.is_ok()) return st;

    if (!document_title_utf8.empty()) {
      st = writer_->write_text("  <metadata><name>");
      if (!st.is_ok()) return st;
      st = write_xml_escaped(document_title_utf8);
      if (!st.is_ok()) return st;
      st = writer_->write_line("</name></metadata>");
      if (!st.is_ok()) return st;
    }
    phase_ = WriterPhase::DocumentOpen;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status write_waypoint(const GpxWaypoint& waypoint) noexcept {
    if (phase_ != WriterPhase::DocumentOpen) {
      return make_navigation_status(NavigationError::GpxWriterInvalidState);
    }
    const foundation::Status valid_st = waypoint.validate();
    if (!valid_st.is_ok()) {
      return valid_st;
    }
    const foundation::Status st = write_wpt_like_element(
        "  ", "wpt", waypoint.coordinate, waypoint.created_utc, waypoint.name.view(),
        waypoint.notes.view(), waypoint.symbol_icon, true);
    if (st.is_ok()) {
      ++waypoints_written_;
    }
    return st;
  }

  // --- GPX 1.1 `<rte>` / `<rtept>` Planned Route Export ---

  [[nodiscard]] foundation::Status begin_route(
      std::string_view route_name_utf8 = {},
      std::string_view route_description_utf8 = {}) noexcept {
    if (phase_ != WriterPhase::DocumentOpen) {
      return make_navigation_status(NavigationError::GpxWriterInvalidState);
    }
    foundation::Status st = writer_->write_line("  <rte>");
    if (!st.is_ok()) return st;
    if (!route_name_utf8.empty()) {
      st = writer_->write_text("    <name>");
      if (!st.is_ok()) return st;
      st = write_xml_escaped(route_name_utf8);
      if (!st.is_ok()) return st;
      st = writer_->write_line("</name>");
      if (!st.is_ok()) return st;
    }
    if (!route_description_utf8.empty()) {
      st = writer_->write_text("    <desc>");
      if (!st.is_ok()) return st;
      st = write_xml_escaped(route_description_utf8);
      if (!st.is_ok()) return st;
      st = writer_->write_line("</desc>");
      if (!st.is_ok()) return st;
    }
    phase_ = WriterPhase::RouteOpen;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status write_route_point(const GpxRoutePoint& point) noexcept {
    if (phase_ != WriterPhase::RouteOpen) {
      return make_navigation_status(NavigationError::GpxWriterInvalidState);
    }
    const foundation::Status valid_st = point.validate();
    if (!valid_st.is_ok()) {
      return valid_st;
    }
    const foundation::Status st = write_wpt_like_element(
        "    ", "rtept", point.coordinate, point.created_utc, point.name.view(),
        point.notes.view(), point.symbol_icon, !point.name.empty());
    if (st.is_ok()) {
      ++route_points_written_;
    }
    return st;
  }

  [[nodiscard]] foundation::Status write_route_point(const GpxWaypoint& point) noexcept {
    return write_route_point(GpxRoutePoint::from_waypoint(point));
  }

  [[nodiscard]] foundation::Status write_route_points(
      std::span<const GpxRoutePoint> points) noexcept {
    for (const auto& pt : points) {
      const foundation::Status st = write_route_point(pt);
      if (!st.is_ok()) {
        return st;
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status write_route_points(
      std::span<const GpxWaypoint> points) noexcept {
    for (const auto& pt : points) {
      const foundation::Status st = write_route_point(pt);
      if (!st.is_ok()) {
        return st;
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status end_route() noexcept {
    if (phase_ != WriterPhase::RouteOpen) {
      return make_navigation_status(NavigationError::GpxWriterInvalidState);
    }
    const foundation::Status st = writer_->write_line("  </rte>");
    if (st.is_ok()) {
      phase_ = WriterPhase::DocumentOpen;
    }
    return st;
  }

  // --- GPX 1.1 `<trk>` / `<trkseg>` / `<trkpt>` Expedition Track Export ---

  [[nodiscard]] foundation::Status begin_track(std::string_view track_name_utf8 = {}) noexcept {
    if (phase_ != WriterPhase::DocumentOpen) {
      return make_navigation_status(NavigationError::GpxWriterInvalidState);
    }
    foundation::Status st = writer_->write_line("  <trk>");
    if (!st.is_ok()) return st;
    if (!track_name_utf8.empty()) {
      st = writer_->write_text("    <name>");
      if (!st.is_ok()) return st;
      st = write_xml_escaped(track_name_utf8);
      if (!st.is_ok()) return st;
      st = writer_->write_line("</name>");
      if (!st.is_ok()) return st;
    }
    phase_ = WriterPhase::TrackOpen;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status begin_track_segment() noexcept {
    if (phase_ != WriterPhase::TrackOpen) {
      return make_navigation_status(NavigationError::GpxWriterInvalidState);
    }
    const foundation::Status st = writer_->write_line("    <trkseg>");
    if (st.is_ok()) {
      phase_ = WriterPhase::SegmentOpen;
    }
    return st;
  }

  [[nodiscard]] foundation::Status write_track_point(const GpxTrackPoint& point) noexcept {
    if (phase_ != WriterPhase::SegmentOpen) {
      return make_navigation_status(NavigationError::GpxWriterInvalidState);
    }
    if (!point.coordinate.is_valid()) {
      return make_navigation_status(NavigationError::InvalidCoordinateRange);
    }

    foundation::Status st = writer_->write_text("      <trkpt lat=\"");
    if (!st.is_ok()) return st;
    st = write_scaled_decimal(point.coordinate.latitude_e7, 7U);
    if (!st.is_ok()) return st;
    st = writer_->write_text("\" lon=\"");
    if (!st.is_ok()) return st;
    st = write_scaled_decimal(point.coordinate.longitude_e7, 7U);
    if (!st.is_ok()) return st;
    st = writer_->write_line("\">");
    if (!st.is_ok()) return st;

    if (point.coordinate.has_altitude) {
      st = writer_->write_text("        <ele>");
      if (!st.is_ok()) return st;
      st = write_scaled_decimal(point.coordinate.altitude_mm, 3U);
      if (!st.is_ok()) return st;
      st = writer_->write_line("</ele>");
      if (!st.is_ok()) return st;
    }
    if (point.utc_timestamp.unix_seconds > 0LL) {
      st = writer_->write_text("        <time>");
      if (!st.is_ok()) return st;
      st = writer_->write_text(detail::format_iso8601_utc(point.utc_timestamp).view());
      if (!st.is_ok()) return st;
      st = writer_->write_line("</time>");
      if (!st.is_ok()) return st;
    }
    if (point.hdop_hundredths > 0U && point.hdop_hundredths < 9999U) {
      st = writer_->write_text("        <hdop>");
      if (!st.is_ok()) return st;
      st = write_scaled_decimal(static_cast<std::int32_t>(point.hdop_hundredths), 2U);
      if (!st.is_ok()) return st;
      st = writer_->write_line("</hdop>");
      if (!st.is_ok()) return st;
    }
    if (point.speed_mm_s > 0U) {
      foundation::StaticString<24> speed_str{};
      (void)speed_str.append_unsigned(point.speed_mm_s);
      st = writer_->write_text("        <extensions><gbx:speed_mm_s>");
      if (!st.is_ok()) return st;
      st = writer_->write_text(speed_str.view());
      if (!st.is_ok()) return st;
      st = writer_->write_line("</gbx:speed_mm_s></extensions>");
      if (!st.is_ok()) return st;
    }

    st = writer_->write_line("      </trkpt>");
    if (st.is_ok()) {
      ++points_written_;
    }
    return st;
  }

  [[nodiscard]] foundation::Status write_track_points(
      std::span<const GpxTrackPoint> batch) noexcept {
    for (const auto& pt : batch) {
      const foundation::Status st = write_track_point(pt);
      if (!st.is_ok()) {
        return st;
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status end_track_segment() noexcept {
    if (phase_ != WriterPhase::SegmentOpen) {
      return make_navigation_status(NavigationError::GpxWriterInvalidState);
    }
    const foundation::Status st = writer_->write_line("    </trkseg>");
    if (st.is_ok()) {
      phase_ = WriterPhase::TrackOpen;
    }
    return st;
  }

  [[nodiscard]] foundation::Status end_track() noexcept {
    if (phase_ == WriterPhase::SegmentOpen) {
      const foundation::Status seg_st = end_track_segment();
      if (!seg_st.is_ok()) return seg_st;
    }
    if (phase_ != WriterPhase::TrackOpen) {
      return make_navigation_status(NavigationError::GpxWriterInvalidState);
    }
    const foundation::Status st = writer_->write_line("  </trk>");
    if (st.is_ok()) {
      phase_ = WriterPhase::DocumentOpen;
    }
    return st;
  }

  // Flushes buffered XML blocks to physical microSD blocks mid-recording without closing `<trkseg>`.
  [[nodiscard]] foundation::Status checkpoint_sync() noexcept {
    if (writer_ == nullptr) {
      return foundation::StatusCode::InvalidState;
    }
    return writer_->commit(true);
  }

  [[nodiscard]] foundation::Status finalize_document(bool sync_to_sd = true) noexcept {
    if (phase_ == WriterPhase::RouteOpen) {
      const foundation::Status rte_st = end_route();
      if (!rte_st.is_ok()) return rte_st;
    }
    if (phase_ == WriterPhase::SegmentOpen || phase_ == WriterPhase::TrackOpen) {
      const foundation::Status trk_st = end_track();
      if (!trk_st.is_ok()) return trk_st;
    }
    if (phase_ != WriterPhase::DocumentOpen) {
      return make_navigation_status(NavigationError::GpxWriterInvalidState);
    }
    const foundation::Status close_st = writer_->write_line("</gpx>");
    if (!close_st.is_ok()) return close_st;
    phase_ = WriterPhase::Finalized;
    return writer_->commit(sync_to_sd);
  }

  // Crash-safe transactional export of an offline waypoint collection to `/sd/maps/*.gpx`.
  [[nodiscard]] static foundation::Status export_waypoints_atomic(
      const storage::Path& destination_gpx_path, std::span<const GpxWaypoint> waypoints,
      std::string_view collection_title_utf8 = "Gearbox6 Waypoints") noexcept {
    auto tx = storage::AtomicFileCommitter::begin(destination_gpx_path);
    if (!tx.has_value()) {
      return tx.error();
    }
    storage::InlineBufferedWriter<1024U> buffered{tx.value().staging_file()};
    GpxWriter gpx{buffered};
    foundation::Status st = gpx.begin_document(collection_title_utf8);
    if (!st.is_ok()) {
      buffered.discard_unflushed();
      return st;
    }
    for (const auto& wpt : waypoints) {
      st = gpx.write_waypoint(wpt);
      if (!st.is_ok()) {
        buffered.discard_unflushed();
        return st;
      }
    }
    st = gpx.finalize_document(false);
    if (!st.is_ok()) {
      buffered.discard_unflushed();
      return st;
    }
    return tx.value().commit();
  }

  // Crash-safe transactional export of a planned `<rte>` navigation route to `/sd/maps/*.gpx`.
  [[nodiscard]] static foundation::Status export_route_atomic(
      const storage::Path& destination_gpx_path, std::string_view route_name_utf8,
      std::span<const GpxRoutePoint> route_points,
      std::string_view route_description_utf8 = {}) noexcept {
    auto tx = storage::AtomicFileCommitter::begin(destination_gpx_path);
    if (!tx.has_value()) {
      return tx.error();
    }
    storage::InlineBufferedWriter<1024U> buffered{tx.value().staging_file()};
    GpxWriter gpx{buffered};
    foundation::Status st = gpx.begin_document(route_name_utf8);
    if (!st.is_ok()) {
      buffered.discard_unflushed();
      return st;
    }
    st = gpx.begin_route(route_name_utf8, route_description_utf8);
    if (!st.is_ok()) {
      buffered.discard_unflushed();
      return st;
    }
    st = gpx.write_route_points(route_points);
    if (!st.is_ok()) {
      buffered.discard_unflushed();
      return st;
    }
    st = gpx.finalize_document(false);
    if (!st.is_ok()) {
      buffered.discard_unflushed();
      return st;
    }
    return tx.value().commit();
  }

 private:
  [[nodiscard]] foundation::Status write_wpt_like_element(
      std::string_view indent, std::string_view tag_name, const GeoCoordinate& coordinate,
      const system::UtcTimestamp& created_utc, std::string_view name_utf8,
      std::string_view notes_utf8, WaypointSymbolIcon symbol_icon,
      bool emit_name_if_empty) noexcept {
    foundation::Status st = writer_->write_text(indent);
    if (!st.is_ok()) return st;
    st = writer_->write_text("<");
    if (!st.is_ok()) return st;
    st = writer_->write_text(tag_name);
    if (!st.is_ok()) return st;
    st = writer_->write_text(" lat=\"");
    if (!st.is_ok()) return st;
    st = write_scaled_decimal(coordinate.latitude_e7, 7U);
    if (!st.is_ok()) return st;
    st = writer_->write_text("\" lon=\"");
    if (!st.is_ok()) return st;
    st = write_scaled_decimal(coordinate.longitude_e7, 7U);
    if (!st.is_ok()) return st;
    st = writer_->write_line("\">");
    if (!st.is_ok()) return st;

    if (coordinate.has_altitude) {
      st = writer_->write_text(indent);
      if (!st.is_ok()) return st;
      st = writer_->write_text("  <ele>");
      if (!st.is_ok()) return st;
      st = write_scaled_decimal(coordinate.altitude_mm, 3U);
      if (!st.is_ok()) return st;
      st = writer_->write_line("</ele>");
      if (!st.is_ok()) return st;
    }
    if (created_utc.unix_seconds > 0LL) {
      st = writer_->write_text(indent);
      if (!st.is_ok()) return st;
      st = writer_->write_text("  <time>");
      if (!st.is_ok()) return st;
      st = writer_->write_text(detail::format_iso8601_utc(created_utc).view());
      if (!st.is_ok()) return st;
      st = writer_->write_line("</time>");
      if (!st.is_ok()) return st;
    }
    if (!name_utf8.empty() || emit_name_if_empty) {
      st = writer_->write_text(indent);
      if (!st.is_ok()) return st;
      st = writer_->write_text("  <name>");
      if (!st.is_ok()) return st;
      st = write_xml_escaped(name_utf8);
      if (!st.is_ok()) return st;
      st = writer_->write_line("</name>");
      if (!st.is_ok()) return st;
    }
    if (!notes_utf8.empty()) {
      st = writer_->write_text(indent);
      if (!st.is_ok()) return st;
      st = writer_->write_text("  <desc>");
      if (!st.is_ok()) return st;
      st = write_xml_escaped(notes_utf8);
      if (!st.is_ok()) return st;
      st = writer_->write_line("</desc>");
      if (!st.is_ok()) return st;
    }

    st = writer_->write_text(indent);
    if (!st.is_ok()) return st;
    st = writer_->write_text("  <sym>");
    if (!st.is_ok()) return st;
    st = write_xml_escaped(gpx_symbol_name_for(symbol_icon));
    if (!st.is_ok()) return st;
    st = writer_->write_line("</sym>");
    if (!st.is_ok()) return st;

    st = writer_->write_text(indent);
    if (!st.is_ok()) return st;
    st = writer_->write_text("</");
    if (!st.is_ok()) return st;
    st = writer_->write_text(tag_name);
    if (!st.is_ok()) return st;
    return writer_->write_line(">");
  }

  [[nodiscard]] foundation::Status write_xml_escaped(std::string_view utf8_text) noexcept {
    std::size_t chunk_start = 0U;
    for (std::size_t i = 0U; i < utf8_text.size(); ++i) {
      std::string_view entity{};
      switch (utf8_text[i]) {
        case '&': entity = "&amp;"; break;
        case '<': entity = "&lt;"; break;
        case '>': entity = "&gt;"; break;
        case '"': entity = "&quot;"; break;
        case '\'': entity = "&apos;"; break;
        default: continue;
      }
      if (i > chunk_start) {
        const foundation::Status st =
            writer_->write_text(utf8_text.substr(chunk_start, i - chunk_start));
        if (!st.is_ok()) return st;
      }
      const foundation::Status ent_st = writer_->write_text(entity);
      if (!ent_st.is_ok()) return ent_st;
      chunk_start = i + 1U;
    }
    if (chunk_start < utf8_text.size()) {
      return writer_->write_text(utf8_text.substr(chunk_start));
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status write_scaled_decimal(
      std::int32_t scaled_value, std::uint8_t fractional_digits) noexcept {
    foundation::StaticString<24> buf{};
    std::int64_t mag = scaled_value;
    if (mag < 0) {
      (void)buf.append_char('-');
      mag = -mag;
    }
    std::uint64_t scale = 1ULL;
    for (std::uint8_t d = 0U; d < fractional_digits; ++d) {
      scale *= 10ULL;
    }
    const std::uint64_t whole = static_cast<std::uint64_t>(mag) / scale;
    const std::uint64_t rem = static_cast<std::uint64_t>(mag) % scale;
    (void)buf.append_unsigned(whole);
    (void)buf.append_char('.');
    std::uint64_t divisor = scale / 10ULL;
    while (divisor > 0ULL) {
      (void)buf.append_char(static_cast<char>('0' + ((rem / divisor) % 10ULL)));
      divisor /= 10ULL;
    }
    return writer_->write_text(buf.view());
  }

  storage::BufferedWriter* writer_{nullptr};
  WriterPhase phase_{WriterPhase::Uninitialized};
  std::uint32_t points_written_{0U};
  std::uint32_t waypoints_written_{0U};
  std::uint32_t route_points_written_{0U};
};

}  // namespace gbx::api::navigation
