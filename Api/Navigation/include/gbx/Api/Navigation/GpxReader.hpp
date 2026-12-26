/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   GpxReader.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for gpx reader.
 * Primary types: GpxTrackHeader, GpxTrackSegmentBoundary, ParsedXmlTag, GpxReader.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Navigation/GeoCoordinate.hpp"
#include "gbx/Api/Navigation/GpxTrackSegment.hpp"
#include "gbx/Api/Navigation/GpxWaypoint.hpp"
#include "gbx/Api/Storage/BufferedReader.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Variant.hpp"

namespace gbx::api::navigation {

struct GpxTrackHeader {
  foundation::StaticString<64> track_name{};
};

struct GpxTrackSegmentBoundary {
  std::uint32_t segment_index{0U};
};

using GpxStreamItem =
    foundation::Variant<GpxTrackHeader, GpxWaypoint, GpxTrackPoint, GpxTrackSegmentBoundary,
                        GpxRouteHeader, GpxRoutePoint, GpxRouteBoundary>;

namespace detail {

[[nodiscard]] constexpr bool is_xml_whitespace(char ch) noexcept {
  return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

// Howard Hinnant's pure `constexpr` civil-to-Unix-days algorithm (`1970-01-01` -> day 0).
[[nodiscard]] constexpr std::int64_t days_from_civil_ymd(std::int32_t year, std::uint32_t month,
                                                         std::uint32_t day) noexcept {
  year -= (month <= 2U) ? 1 : 0;
  const std::int32_t era = (year >= 0 ? year : year - 399) / 400;
  const auto yoe = static_cast<std::uint32_t>(year - era * 400);
  const std::uint32_t doy =
      (153U * (month + (month > 2U ? static_cast<std::uint32_t>(-3) : 9U)) + 2U) / 5U + day - 1U;
  const std::uint32_t doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
  return static_cast<std::int64_t>(era) * 146097LL + static_cast<std::int64_t>(doe) - 719468LL;
}

[[nodiscard]] constexpr bool parse_uint_fixed(std::string_view sv, std::size_t expected_digits,
                                              std::uint32_t& out_val) noexcept {
  if (sv.size() != expected_digits) {
    return false;
  }
  std::uint32_t acc = 0U;
  for (char ch : sv) {
    if (ch < '0' || ch > '9') {
      return false;
    }
    acc = (acc * 10U) + static_cast<std::uint32_t>(ch - '0');
  }
  out_val = acc;
  return true;
}

[[nodiscard]] constexpr bool parse_uint_variable(std::string_view sv,
                                                 std::uint32_t& out_val) noexcept {
  if (sv.empty()) {
    return false;
  }
  std::uint64_t acc = 0ULL;
  for (char ch : sv) {
    if (ch < '0' || ch > '9') {
      return false;
    }
    acc = (acc * 10ULL) + static_cast<std::uint64_t>(ch - '0');
    if (acc > 0xFFFFFFFFULL) {
      return false;
    }
  }
  out_val = static_cast<std::uint32_t>(acc);
  return true;
}

// Parses ISO-8601 timestamps with either `Z`/`z` UTC designator or signed timezone offsets
// (`+HH:MM`, `-HH:MM`, `+HHMM`, `-HHMM`, `+HH`, `-HH`), normalizing to Unix UTC epoch seconds.
[[nodiscard]] constexpr bool parse_iso8601_utc(std::string_view text,
                                               system::UtcTimestamp& out_utc) noexcept {
  if (text.size() < 20U || (text[10U] != 'T' && text[10U] != 't') || text[4U] != '-' ||
      text[7U] != '-' || text[13U] != ':' || text[16U] != ':') {
    return false;
  }
  std::uint32_t year = 0U;
  std::uint32_t month = 0U;
  std::uint32_t day = 0U;
  std::uint32_t hour = 0U;
  std::uint32_t minute = 0U;
  std::uint32_t second = 0U;
  if (!parse_uint_fixed(text.substr(0U, 4U), 4U, year) ||
      !parse_uint_fixed(text.substr(5U, 2U), 2U, month) ||
      !parse_uint_fixed(text.substr(8U, 2U), 2U, day) ||
      !parse_uint_fixed(text.substr(11U, 2U), 2U, hour) ||
      !parse_uint_fixed(text.substr(14U, 2U), 2U, minute) ||
      !parse_uint_fixed(text.substr(17U, 2U), 2U, second)) {
    return false;
  }
  if (month < 1U || month > 12U || day < 1U || day > 31U || hour > 23U || minute > 59U ||
      second > 60U) {
    return false;
  }

  std::uint32_t nanosec = 0U;
  std::size_t cursor = 19U;
  if (cursor < text.size() && text[cursor] == '.') {
    ++cursor;
    if (cursor >= text.size() || text[cursor] < '0' || text[cursor] > '9') {
      return false;
    }
    std::uint32_t scale = 100'000'000U;
    while (cursor < text.size() && text[cursor] >= '0' && text[cursor] <= '9') {
      if (scale > 0U) {
        nanosec += static_cast<std::uint32_t>(text[cursor] - '0') * scale;
        scale /= 10U;
      }
      ++cursor;
    }
  }
  if (cursor >= text.size()) {
    return false;
  }

  std::int64_t tz_offset_seconds = 0LL;
  const char tz_indicator = text[cursor];
  if (tz_indicator == 'Z' || tz_indicator == 'z') {
    if ((cursor + 1U) != text.size()) {
      return false;
    }
  } else if (tz_indicator == '+' || tz_indicator == '-') {
    const std::string_view offset_sv = text.substr(cursor + 1U);
    std::uint32_t tz_hours = 0U;
    std::uint32_t tz_minutes = 0U;
    if (offset_sv.size() == 5U && offset_sv[2U] == ':') {
      if (!parse_uint_fixed(offset_sv.substr(0U, 2U), 2U, tz_hours) ||
          !parse_uint_fixed(offset_sv.substr(3U, 2U), 2U, tz_minutes)) {
        return false;
      }
    } else if (offset_sv.size() == 4U) {
      if (!parse_uint_fixed(offset_sv.substr(0U, 2U), 2U, tz_hours) ||
          !parse_uint_fixed(offset_sv.substr(2U, 2U), 2U, tz_minutes)) {
        return false;
      }
    } else if (offset_sv.size() == 2U) {
      if (!parse_uint_fixed(offset_sv, 2U, tz_hours)) {
        return false;
      }
    } else {
      return false;
    }
    if (tz_hours > 23U || tz_minutes > 59U) {
      return false;
    }
    const std::int64_t abs_offset =
        (static_cast<std::int64_t>(tz_hours) * 3'600LL) +
        (static_cast<std::int64_t>(tz_minutes) * 60LL);
    tz_offset_seconds = (tz_indicator == '+') ? abs_offset : -abs_offset;
  } else {
    return false;
  }

  const std::int64_t days =
      days_from_civil_ymd(static_cast<std::int32_t>(year), month, day);
  const std::int64_t local_sec =
      (days * 86'400LL) + (static_cast<std::int64_t>(hour) * 3'600LL) +
      (static_cast<std::int64_t>(minute) * 60LL) + static_cast<std::int64_t>(second);
  const std::int64_t unix_sec = local_sec - tz_offset_seconds;
  out_utc =
      system::UtcTimestamp{unix_sec, nanosec, system::TimeSyncSource::Manual, 0U};
  return true;
}

template <std::size_t Cap>
void append_xml_unescaped(foundation::StaticString<Cap>& dst, std::string_view raw) noexcept {
  std::size_t i = 0U;
  while (i < raw.size()) {
    if (raw[i] == '&') {
      const std::string_view tail = raw.substr(i);
      if (tail.starts_with("&amp;")) {
        (void)dst.append_char('&');
        i += 5U;
        continue;
      }
      if (tail.starts_with("&lt;")) {
        (void)dst.append_char('<');
        i += 4U;
        continue;
      }
      if (tail.starts_with("&gt;")) {
        (void)dst.append_char('>');
        i += 4U;
        continue;
      }
      if (tail.starts_with("&quot;")) {
        (void)dst.append_char('"');
        i += 6U;
        continue;
      }
      if (tail.starts_with("&apos;")) {
        (void)dst.append_char('\'');
        i += 6U;
        continue;
      }
      if (tail.starts_with("&#")) {
        const std::size_t semi = tail.find(';');
        if (semi != std::string_view::npos && semi >= 3U && semi <= 10U) {
          std::uint32_t cp = 0U;
          bool ok = true;
          if (tail[2U] == 'x' || tail[2U] == 'X') {
            if (semi == 3U) ok = false;
            for (std::size_t k = 3U; k < semi && ok; ++k) {
              const char hc = tail[k];
              std::uint32_t nib = 0U;
              if (hc >= '0' && hc <= '9') nib = static_cast<std::uint32_t>(hc - '0');
              else if (hc >= 'a' && hc <= 'f') nib = static_cast<std::uint32_t>(10 + (hc - 'a'));
              else if (hc >= 'A' && hc <= 'F') nib = static_cast<std::uint32_t>(10 + (hc - 'A'));
              else ok = false;
              cp = (cp << 4U) | nib;
            }
          } else {
            for (std::size_t k = 2U; k < semi && ok; ++k) {
              const char dc = tail[k];
              if (dc >= '0' && dc <= '9') cp = (cp * 10U) + static_cast<std::uint32_t>(dc - '0');
              else ok = false;
            }
          }
          if (ok && cp > 0U && cp <= 0x10FFFFU) {
            (void)dst.append_codepoint(static_cast<char32_t>(cp));
            i += semi + 1U;
            continue;
          }
        }
      }
    }
    (void)dst.append_char(raw[i]);
    ++i;
  }
}

struct ParsedXmlTag {
  std::string_view name{};
  std::string_view attributes{};
  bool is_closing{false};
  bool is_self_closing{false};

  [[nodiscard]] constexpr std::string_view local_name() const noexcept {
    const std::size_t colon = name.rfind(':');
    return (colon == std::string_view::npos) ? name : name.substr(colon + 1U);
  }
};

[[nodiscard]] constexpr std::string_view trim_xml_whitespace(std::string_view sv) noexcept {
  while (!sv.empty() && is_xml_whitespace(sv.front())) {
    sv.remove_prefix(1U);
  }
  while (!sv.empty() && is_xml_whitespace(sv.back())) {
    sv.remove_suffix(1U);
  }
  return sv;
}

[[nodiscard]] constexpr ParsedXmlTag split_xml_tag(std::string_view raw_tag_body) noexcept {
  std::string_view sv = trim_xml_whitespace(raw_tag_body);
  ParsedXmlTag out{};
  if (sv.empty()) {
    return out;
  }
  if (sv.front() == '/') {
    out.is_closing = true;
    sv.remove_prefix(1U);
    sv = trim_xml_whitespace(sv);
  } else if (sv.back() == '/') {
    out.is_self_closing = true;
    sv.remove_suffix(1U);
    sv = trim_xml_whitespace(sv);
  }

  std::size_t name_end = 0U;
  while (name_end < sv.size() && !is_xml_whitespace(sv[name_end])) {
    ++name_end;
  }
  out.name = sv.substr(0U, name_end);
  if (name_end < sv.size()) {
    out.attributes = trim_xml_whitespace(sv.substr(name_end));
  }
  return out;
}

}  // namespace detail

// Streaming zero-heap GPX 1.1 XML pull parser reading `<wpt>`, `<rte>`/`<rtept>`, `<trk>`,
// `<trkseg>`, and `<trkpt>` (including `<![CDATA[...]]>`, `<!-- ... > ... -->` comments, nested
// `<extensions>`/`<link>` subtrees, ISO-8601 timezone offsets, and `<gbx:speed_mm_s>` extensions)
// directly from an SD `storage::BufferedReader` without DOM tree allocation.
class GpxReader {
 public:
  static constexpr std::size_t kMaxTagScratchBytes = 512U;
  static constexpr std::size_t kMaxTextScratchBytes = 256U;
  static constexpr std::uint32_t kMaxXmlNestingDepth = 32U;

  explicit GpxReader(storage::BufferedReader& reader) noexcept : reader_(&reader) {}

  GpxReader(const GpxReader&) = delete;
  GpxReader& operator=(const GpxReader&) = delete;

  [[nodiscard]] std::uint32_t waypoints_read() const noexcept { return waypoints_count_; }
  [[nodiscard]] std::uint32_t track_points_read() const noexcept { return track_points_count_; }
  [[nodiscard]] std::uint32_t route_points_read() const noexcept { return route_points_count_; }
  [[nodiscard]] std::uint32_t routes_read() const noexcept { return route_counter_; }

  // Pulls the next GPX waypoint, route header/point/boundary, track header, track point, or
  // segment boundary. Returns `kNullOpt` when `</gpx>` or clean EOF is reached.
  [[nodiscard]] foundation::Expected<foundation::Optional<GpxStreamItem>> next_item() noexcept {
    if (reader_ == nullptr) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    if (staged_item_.has_value()) {
      GpxStreamItem ready = staged_item_.value();
      staged_item_.reset();
      return foundation::Optional<GpxStreamItem>{ready};
    }
    if (finished_) {
      return foundation::Optional<GpxStreamItem>{foundation::kNullOpt};
    }

    for (;;) {
      const foundation::Status skip_st = advance_to_char('<');
      if (!skip_st.is_ok()) {
        if (reader_->reached_eof()) {
          finished_ = true;
          return foundation::Optional<GpxStreamItem>{foundation::kNullOpt};
        }
        return foundation::unexpected(skip_st);
      }

      foundation::StaticString<kMaxTagScratchBytes> tag_buf{};
      bool ignored_markup = false;
      const foundation::Status tag_st = read_markup_after_lt(tag_buf, ignored_markup);
      if (!tag_st.is_ok()) {
        return foundation::unexpected(tag_st);
      }
      if (ignored_markup) {
        continue;
      }

      const detail::ParsedXmlTag tag = detail::split_xml_tag(tag_buf.view());
      if (tag.name.empty()) {
        continue;
      }
      const std::string_view local = tag.local_name();

      // Skip foreign nested subtrees inside `<trk>` or `<rte>` (e.g. `<extensions>`, `<link>`).
      if (container_foreign_depth_ > 0U) {
        if (tag.is_closing) {
          --container_foreign_depth_;
        } else if (!tag.is_self_closing) {
          if (container_foreign_depth_ >= kMaxXmlNestingDepth) {
            return foundation::unexpected(
                make_navigation_status(NavigationError::GpxNestingOverflow));
          }
          ++container_foreign_depth_;
        }
        continue;
      }

      if (tag.is_closing && local == "gpx") {
        finished_ = true;
        return foundation::Optional<GpxStreamItem>{foundation::kNullOpt};
      }

      // --- `<trk>` & `<trkseg>` handling ---
      if (!in_rte_ && !tag.is_closing && local == "trk") {
        if (!tag.is_self_closing) {
          in_trk_ = true;
          in_trkseg_ = false;
          container_foreign_depth_ = 0U;
        }
        continue;
      }
      if (in_trk_ && tag.is_closing && local == "trk") {
        in_trk_ = false;
        in_trkseg_ = false;
        container_foreign_depth_ = 0U;
        continue;
      }
      if (in_trk_ && !tag.is_closing && local == "trkseg") {
        if (tag.is_self_closing) {
          const std::uint32_t completed_seg = segment_counter_++;
          return foundation::Optional<GpxStreamItem>{
              GpxStreamItem{GpxTrackSegmentBoundary{completed_seg}}};
        }
        in_trkseg_ = true;
        continue;
      }
      if (in_trk_ && tag.is_closing && local == "trkseg") {
        in_trkseg_ = false;
        const std::uint32_t completed_seg = segment_counter_++;
        return foundation::Optional<GpxStreamItem>{
            GpxStreamItem{GpxTrackSegmentBoundary{completed_seg}}};
      }
      if (in_trk_ && !in_trkseg_ && !tag.is_closing) {
        if (local == "name") {
          GpxTrackHeader hdr{};
          if (!tag.is_self_closing) {
            const foundation::Status txt_st =
                read_element_text_unescaped(tag.name, hdr.track_name, true);
            if (!txt_st.is_ok()) {
              return foundation::unexpected(txt_st);
            }
          }
          return foundation::Optional<GpxStreamItem>{GpxStreamItem{hdr}};
        }
        if (!tag.is_self_closing) {
          container_foreign_depth_ = 1U;
        }
        continue;
      }

      // --- `<rte>` & `<rtept>` planned route handling ---
      if (!in_trk_ && !tag.is_closing && local == "rte") {
        if (tag.is_self_closing) {
          const std::uint32_t completed_rte = route_counter_++;
          staged_item_.emplace(GpxStreamItem{GpxRouteBoundary{completed_rte}});
          return foundation::Optional<GpxStreamItem>{GpxStreamItem{GpxRouteHeader{}}};
        }
        in_rte_ = true;
        rte_header_emitted_ = false;
        pending_rte_header_ = GpxRouteHeader{};
        container_foreign_depth_ = 0U;
        continue;
      }
      if (in_rte_ && tag.is_closing && local == "rte") {
        in_rte_ = false;
        container_foreign_depth_ = 0U;
        const std::uint32_t completed_rte = route_counter_++;
        if (!rte_header_emitted_) {
          rte_header_emitted_ = true;
          staged_item_.emplace(GpxStreamItem{GpxRouteBoundary{completed_rte}});
          return foundation::Optional<GpxStreamItem>{GpxStreamItem{pending_rte_header_}};
        }
        return foundation::Optional<GpxStreamItem>{
            GpxStreamItem{GpxRouteBoundary{completed_rte}}};
      }
      if (in_rte_ && !tag.is_closing) {
        if (local == "rtept") {
          auto parsed_wpt = parse_wpt_like_element(tag, "rtept");
          if (!parsed_wpt.has_value()) {
            return foundation::unexpected(parsed_wpt.error());
          }
          ++route_points_count_;
          const GpxRoutePoint rpt = GpxRoutePoint::from_waypoint(parsed_wpt.value());
          if (!rte_header_emitted_) {
            rte_header_emitted_ = true;
            staged_item_.emplace(GpxStreamItem{rpt});
            return foundation::Optional<GpxStreamItem>{GpxStreamItem{pending_rte_header_}};
          }
          return foundation::Optional<GpxStreamItem>{GpxStreamItem{rpt}};
        }
        if (local == "name") {
          pending_rte_header_.route_name.clear();
          if (!tag.is_self_closing) {
            const foundation::Status st =
                read_element_text_unescaped(tag.name, pending_rte_header_.route_name, true);
            if (!st.is_ok()) {
              return foundation::unexpected(st);
            }
          }
          continue;
        }
        if (local == "desc" || local == "cmt") {
          foundation::StaticString<GpxWaypoint::kMaxNotesBytes> desc_tmp{};
          if (!tag.is_self_closing) {
            const foundation::Status st = read_element_text_unescaped(tag.name, desc_tmp, true);
            if (!st.is_ok()) {
              return foundation::unexpected(st);
            }
          }
          if (pending_rte_header_.route_description.empty()) {
            pending_rte_header_.route_description = desc_tmp;
          }
          continue;
        }
        if (!tag.is_self_closing) {
          container_foreign_depth_ = 1U;
        }
        continue;
      }

      // --- `<wpt>` & `<trkpt>` handling ---
      if (!tag.is_closing && local == "wpt") {
        auto parsed_wpt = parse_wpt_like_element(tag, "wpt");
        if (!parsed_wpt.has_value()) {
          return foundation::unexpected(parsed_wpt.error());
        }
        ++waypoints_count_;
        return foundation::Optional<GpxStreamItem>{GpxStreamItem{parsed_wpt.value()}};
      }

      if (!tag.is_closing && local == "trkpt") {
        auto parsed_pt = parse_track_point_element(tag);
        if (!parsed_pt.has_value()) {
          return foundation::unexpected(parsed_pt.error());
        }
        ++track_points_count_;
        return foundation::Optional<GpxStreamItem>{GpxStreamItem{parsed_pt.value()}};
      }
    }
  }

 private:
  [[nodiscard]] static foundation::Optional<std::string_view> extract_xml_attribute(
      std::string_view attr_section, std::string_view attr_name) noexcept {
    std::size_t pos = 0U;
    while (pos < attr_section.size()) {
      const std::size_t found = attr_section.find(attr_name, pos);
      if (found == std::string_view::npos) {
        return foundation::kNullOpt;
      }
      const bool boundary_ok =
          (found == 0U || detail::is_xml_whitespace(attr_section[found - 1U]) ||
           attr_section[found - 1U] == '"' || attr_section[found - 1U] == '\'');
      std::size_t eq_pos = found + attr_name.size();
      while (eq_pos < attr_section.size() && detail::is_xml_whitespace(attr_section[eq_pos])) {
        ++eq_pos;
      }
      if (!boundary_ok || eq_pos >= attr_section.size() || attr_section[eq_pos] != '=') {
        pos = found + 1U;
        continue;
      }
      std::size_t q_start = eq_pos + 1U;
      while (q_start < attr_section.size() && detail::is_xml_whitespace(attr_section[q_start])) {
        ++q_start;
      }
      if (q_start >= attr_section.size() ||
          (attr_section[q_start] != '"' && attr_section[q_start] != '\'')) {
        return foundation::kNullOpt;
      }
      const char quote = attr_section[q_start];
      const std::size_t q_end = attr_section.find(quote, q_start + 1U);
      if (q_end == std::string_view::npos) {
        return foundation::kNullOpt;
      }
      return attr_section.substr(q_start + 1U, q_end - (q_start + 1U));
    }
    return foundation::kNullOpt;
  }

  [[nodiscard]] static foundation::Expected<GeoCoordinate> parse_lat_lon_attributes(
      std::string_view attributes) noexcept {
    const auto lat_attr = extract_xml_attribute(attributes, "lat");
    const auto lon_attr = extract_xml_attribute(attributes, "lon");
    if (!lat_attr.has_value() || !lon_attr.has_value()) {
      return foundation::unexpected(make_navigation_status(NavigationError::InvalidGpxSyntax));
    }
    std::int64_t lat_e7 = 0LL;
    std::int64_t lon_e7 = 0LL;
    if (!GeoCoordinate::parse_fixed_decimal(detail::trim_xml_whitespace(lat_attr.value()), 7U,
                                            lat_e7) ||
        !GeoCoordinate::parse_fixed_decimal(detail::trim_xml_whitespace(lon_attr.value()), 7U,
                                            lon_e7)) {
      return foundation::unexpected(make_navigation_status(NavigationError::InvalidGpxSyntax));
    }
    const auto coord = GeoCoordinate::from_e7(static_cast<std::int32_t>(lat_e7),
                                              static_cast<std::int32_t>(lon_e7));
    if (!coord.is_valid()) {
      return foundation::unexpected(
          make_navigation_status(NavigationError::InvalidCoordinateRange));
    }
    return coord;
  }

  [[nodiscard]] foundation::Expected<char> read_next_char() noexcept {
    const auto win_res = reader_->peek();
    if (!win_res.has_value()) {
      return foundation::unexpected(win_res.error());
    }
    const auto win = win_res.value();
    if (win.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    const char ch = static_cast<char>(win[0U]);
    reader_->consume(1U);
    return ch;
  }

  [[nodiscard]] foundation::Status advance_to_char(char target) noexcept {
    for (;;) {
      const auto win_res = reader_->peek();
      if (!win_res.has_value()) {
        return win_res.error();
      }
      const auto win = win_res.value();
      if (win.empty()) {
        return foundation::StatusCode::OutOfRange;
      }
      for (std::size_t i = 0U; i < win.size(); ++i) {
        if (static_cast<char>(win[i]) == target) {
          reader_->consume(i + 1U);
          return foundation::Status::ok();
        }
      }
      reader_->consume(win.size());
    }
  }

  // Consumes `<!-- ... -->` after `<!--` has been read, safely skipping any `>` or `<` inside
  // the comment until the exact `-->` terminator is consumed.
  [[nodiscard]] foundation::Status consume_xml_comment_body() noexcept {
    char prev2 = '\0';
    char prev1 = '\0';
    for (;;) {
      const auto ch_res = read_next_char();
      if (!ch_res.has_value()) {
        return make_navigation_status(NavigationError::InvalidGpxSyntax);
      }
      const char ch = ch_res.value();
      if (prev2 == '-' && prev1 == '-' && ch == '>') {
        return foundation::Status::ok();
      }
      prev2 = prev1;
      prev1 = ch;
    }
  }

  // Consumes `<![CDATA[ ... ]]>` after `<![CDATA[` has been read, optionally appending literal
  // CDATA characters into `out_literal` without XML entity unescaping.
  template <std::size_t Cap>
  [[nodiscard]] foundation::Status consume_cdata_body(
      foundation::StaticString<Cap>* out_literal) noexcept {
    char prev2 = '\0';
    char prev1 = '\0';
    std::uint8_t held = 0U;
    for (;;) {
      const auto ch_res = read_next_char();
      if (!ch_res.has_value()) {
        return make_navigation_status(NavigationError::InvalidGpxSyntax);
      }
      const char ch = ch_res.value();
      if (held == 2U && prev2 == ']' && prev1 == ']' && ch == '>') {
        return foundation::Status::ok();
      }
      if (held == 2U) {
        if (out_literal != nullptr) {
          (void)out_literal->append_char(prev2);
        }
        prev2 = prev1;
        prev1 = ch;
      } else if (held == 1U) {
        prev2 = prev1;
        prev1 = ch;
        held = 2U;
      } else {
        prev1 = ch;
        held = 1U;
      }
    }
  }

  // Consumes `<? ... ?>` processing instruction after `<?` has been read.
  [[nodiscard]] foundation::Status consume_processing_instruction_body() noexcept {
    char prev = '\0';
    for (;;) {
      const auto ch_res = read_next_char();
      if (!ch_res.has_value()) {
        return make_navigation_status(NavigationError::InvalidGpxSyntax);
      }
      const char ch = ch_res.value();
      if (prev == '?' && ch == '>') {
        return foundation::Status::ok();
      }
      prev = ch;
    }
  }

  // Called immediately after consuming `'<'`. Handles `<!-- ... -->`, `<![CDATA[ ... ]]>`,
  // `<!DOCTYPE ...>`, `<? ... ?>`, and quoted `>` inside regular `<tag attr="a>b">` elements.
  template <std::size_t Cap>
  [[nodiscard]] foundation::Status read_markup_after_lt(
      foundation::StaticString<Cap>& out_tag, bool& out_ignored_markup,
      foundation::StaticString<kMaxTextScratchBytes>* cdata_sink = nullptr) noexcept {
    out_tag.clear();
    out_ignored_markup = false;

    const auto first_res = read_next_char();
    if (!first_res.has_value()) {
      return make_navigation_status(NavigationError::InvalidGpxSyntax);
    }
    const char first = first_res.value();

    if (first == '?') {
      out_ignored_markup = true;
      return consume_processing_instruction_body();
    }

    if (first == '!') {
      out_ignored_markup = true;
      const auto second_res = read_next_char();
      if (!second_res.has_value()) {
        return make_navigation_status(NavigationError::InvalidGpxSyntax);
      }
      const char second = second_res.value();
      if (second == '-') {
        const auto third_res = read_next_char();
        if (!third_res.has_value() || third_res.value() != '-') {
          return make_navigation_status(NavigationError::InvalidGpxSyntax);
        }
        return consume_xml_comment_body();
      }
      if (second == '[') {
        static constexpr std::string_view kCdataPrefix = "CDATA[";
        for (char expected : kCdataPrefix) {
          const auto c_res = read_next_char();
          if (!c_res.has_value() || c_res.value() != expected) {
            return make_navigation_status(NavigationError::InvalidGpxSyntax);
          }
        }
        return consume_cdata_body(cdata_sink);
      }
      // Generic `<!DOCTYPE ...>` declaration: skip until unquoted `>`.
      char active_quote = '\0';
      for (;;) {
        const auto c_res = read_next_char();
        if (!c_res.has_value()) {
          return make_navigation_status(NavigationError::InvalidGpxSyntax);
        }
        const char ch = c_res.value();
        if (active_quote != '\0') {
          if (ch == active_quote) active_quote = '\0';
        } else if (ch == '"' || ch == '\'') {
          active_quote = ch;
        } else if (ch == '>') {
          return foundation::Status::ok();
        }
      }
    }

    if (first == '>') {
      return make_navigation_status(NavigationError::InvalidGpxSyntax);
    }
    if (!out_tag.append_char(first)) {
      return foundation::StatusCode::BufferTooSmall;
    }

    char active_quote = '\0';
    for (;;) {
      const auto c_res = read_next_char();
      if (!c_res.has_value()) {
        return make_navigation_status(NavigationError::InvalidGpxSyntax);
      }
      const char ch = c_res.value();
      if (active_quote != '\0') {
        if (ch == active_quote) {
          active_quote = '\0';
        }
      } else {
        if (ch == '"' || ch == '\'') {
          active_quote = ch;
        } else if (ch == '>') {
          return foundation::Status::ok();
        }
      }
      if (!out_tag.append_char(ch)) {
        return foundation::StatusCode::BufferTooSmall;
      }
    }
  }

  // Reads text content of `<expected_tag_name>...</expected_tag_name>`, unescaping XML entities
  // in plain character data, appending `<![CDATA[...]]>` spans verbatim, ignoring `<!-- ... -->`
  // comments, and cleanly skipping any unexpected nested child elements via depth tracking.
  template <std::size_t Cap>
  [[nodiscard]] foundation::Status read_element_text_unescaped(
      std::string_view expected_tag_name, foundation::StaticString<Cap>& out_unescaped,
      bool trim_outer_whitespace) noexcept {
    out_unescaped.clear();
    foundation::StaticString<kMaxTextScratchBytes> plain_chunk{};
    std::uint32_t nested_depth = 0U;
    bool saw_cdata = false;

    auto flush_plain_chunk = [&](bool is_first, bool is_final) noexcept {
      std::string_view view = plain_chunk.view();
      if (trim_outer_whitespace && is_first && !saw_cdata && out_unescaped.empty()) {
        while (!view.empty() && detail::is_xml_whitespace(view.front())) {
          view.remove_prefix(1U);
        }
      }
      if (trim_outer_whitespace && is_final) {
        while (!view.empty() && detail::is_xml_whitespace(view.back())) {
          view.remove_suffix(1U);
        }
      }
      if (!view.empty()) {
        detail::append_xml_unescaped(out_unescaped, view);
      }
      plain_chunk.clear();
    };

    bool first_segment = true;
    for (;;) {
      const auto ch_res = read_next_char();
      if (!ch_res.has_value()) {
        return make_navigation_status(NavigationError::InvalidGpxSyntax);
      }
      const char ch = ch_res.value();
      if (ch != '<') {
        if (nested_depth == 0U) {
          (void)plain_chunk.append_char(ch);
        }
        continue;
      }

      foundation::StaticString<kMaxTagScratchBytes> inner_tag_buf{};
      foundation::StaticString<kMaxTextScratchBytes> cdata_chunk{};
      bool ignored_markup = false;
      const foundation::Status st = read_markup_after_lt(
          inner_tag_buf, ignored_markup, (nested_depth == 0U) ? &cdata_chunk : nullptr);
      if (!st.is_ok()) {
        return st;
      }
      if (ignored_markup) {
        if (nested_depth == 0U && !cdata_chunk.empty()) {
          flush_plain_chunk(first_segment, false);
          first_segment = false;
          saw_cdata = true;
          (void)out_unescaped.append(cdata_chunk.view());
        }
        continue;
      }

      const detail::ParsedXmlTag inner_tag = detail::split_xml_tag(inner_tag_buf.view());
      if (inner_tag.name.empty()) {
        return make_navigation_status(NavigationError::InvalidGpxSyntax);
      }
      if (nested_depth == 0U && inner_tag.is_closing) {
        if (inner_tag.name == expected_tag_name) {
          flush_plain_chunk(first_segment, true);
          return foundation::Status::ok();
        }
        return make_navigation_status(NavigationError::InvalidGpxSyntax);
      }

      if (inner_tag.is_closing) {
        --nested_depth;
      } else if (!inner_tag.is_self_closing) {
        if (nested_depth == 0U) {
          flush_plain_chunk(first_segment, false);
          first_segment = false;
        }
        if (nested_depth >= kMaxXmlNestingDepth) {
          return make_navigation_status(NavigationError::GpxNestingOverflow);
        }
        ++nested_depth;
      }
    }
  }

  [[nodiscard]] foundation::Expected<GpxWaypoint> parse_wpt_like_element(
      const detail::ParsedXmlTag& open_tag, std::string_view expected_close_local) noexcept {
    auto coord_res = parse_lat_lon_attributes(open_tag.attributes);
    if (!coord_res.has_value()) {
      return foundation::unexpected(coord_res.error());
    }
    GpxWaypoint wpt{};
    wpt.coordinate = coord_res.value();
    if (open_tag.is_self_closing) {
      return wpt;
    }

    std::uint32_t foreign_depth = 0U;
    for (;;) {
      const foundation::Status skip_st = advance_to_char('<');
      if (!skip_st.is_ok()) {
        return foundation::unexpected(make_navigation_status(NavigationError::InvalidGpxSyntax));
      }
      foundation::StaticString<kMaxTagScratchBytes> child_tag_buf{};
      bool ignored_markup = false;
      const foundation::Status tag_st = read_markup_after_lt(child_tag_buf, ignored_markup);
      if (!tag_st.is_ok()) {
        return foundation::unexpected(tag_st);
      }
      if (ignored_markup) {
        continue;
      }

      const detail::ParsedXmlTag tag = detail::split_xml_tag(child_tag_buf.view());
      if (tag.name.empty()) {
        return foundation::unexpected(make_navigation_status(NavigationError::InvalidGpxSyntax));
      }
      const std::string_view local = tag.local_name();

      if (foreign_depth > 0U) {
        if (tag.is_closing) {
          --foreign_depth;
        } else if (!tag.is_self_closing) {
          if (foreign_depth >= kMaxXmlNestingDepth) {
            return foundation::unexpected(
                make_navigation_status(NavigationError::GpxNestingOverflow));
          }
          ++foreign_depth;
        }
        continue;
      }

      if (tag.is_closing) {
        if (local == expected_close_local) {
          return wpt;
        }
        return foundation::unexpected(make_navigation_status(NavigationError::InvalidGpxSyntax));
      }

      if (local == "ele") {
        if (!tag.is_self_closing) {
          foundation::StaticString<64> val{};
          const foundation::Status st = read_element_text_unescaped(tag.name, val, true);
          if (!st.is_ok()) return foundation::unexpected(st);
          std::int64_t alt_mm = 0LL;
          if (GeoCoordinate::parse_fixed_decimal(val.view(), 3U, alt_mm)) {
            wpt.coordinate.altitude_mm = static_cast<std::int32_t>(alt_mm);
            wpt.coordinate.has_altitude = true;
          }
        }
      } else if (local == "name") {
        wpt.name.clear();
        if (!tag.is_self_closing) {
          const foundation::Status st = read_element_text_unescaped(tag.name, wpt.name, false);
          if (!st.is_ok()) return foundation::unexpected(st);
        }
      } else if (local == "desc" || local == "cmt") {
        foundation::StaticString<GpxWaypoint::kMaxNotesBytes> notes_val{};
        if (!tag.is_self_closing) {
          const foundation::Status st = read_element_text_unescaped(tag.name, notes_val, false);
          if (!st.is_ok()) return foundation::unexpected(st);
        }
        if (wpt.notes.empty() && !notes_val.empty()) {
          wpt.notes = notes_val;
        }
      } else if (local == "sym") {
        if (!tag.is_self_closing) {
          foundation::StaticString<64> sym_val{};
          const foundation::Status st = read_element_text_unescaped(tag.name, sym_val, true);
          if (!st.is_ok()) return foundation::unexpected(st);
          wpt.symbol_icon = parse_gpx_symbol_name(sym_val.view());
        }
      } else if (local == "time") {
        if (!tag.is_self_closing) {
          foundation::StaticString<64> time_val{};
          const foundation::Status st = read_element_text_unescaped(tag.name, time_val, true);
          if (!st.is_ok()) return foundation::unexpected(st);
          (void)detail::parse_iso8601_utc(time_val.view(), wpt.created_utc);
        }
      } else if (!tag.is_self_closing) {
        // Nested `<link><text>...</text></link>` or `<extensions>...</extensions>`: track depth so
        // child tags never overwrite `<wpt>` / `<rtept>` fields!
        foreign_depth = 1U;
      }
    }
  }

  [[nodiscard]] foundation::Expected<GpxTrackPoint> parse_track_point_element(
      const detail::ParsedXmlTag& open_tag) noexcept {
    auto coord_res = parse_lat_lon_attributes(open_tag.attributes);
    if (!coord_res.has_value()) {
      return foundation::unexpected(coord_res.error());
    }
    GpxTrackPoint pt{};
    pt.coordinate = coord_res.value();
    if (open_tag.is_self_closing) {
      return pt;
    }

    std::uint32_t foreign_depth = 0U;
    std::uint32_t extensions_depth = 0U;
    for (;;) {
      const foundation::Status skip_st = advance_to_char('<');
      if (!skip_st.is_ok()) {
        return foundation::unexpected(make_navigation_status(NavigationError::InvalidGpxSyntax));
      }
      foundation::StaticString<kMaxTagScratchBytes> child_tag_buf{};
      bool ignored_markup = false;
      const foundation::Status tag_st = read_markup_after_lt(child_tag_buf, ignored_markup);
      if (!tag_st.is_ok()) {
        return foundation::unexpected(tag_st);
      }
      if (ignored_markup) {
        continue;
      }

      const detail::ParsedXmlTag tag = detail::split_xml_tag(child_tag_buf.view());
      if (tag.name.empty()) {
        return foundation::unexpected(make_navigation_status(NavigationError::InvalidGpxSyntax));
      }
      const std::string_view local = tag.local_name();

      if (extensions_depth > 0U) {
        if (tag.is_closing) {
          --extensions_depth;
          continue;
        }
        if (local == "speed_mm_s") {
          if (!tag.is_self_closing) {
            foundation::StaticString<32> val{};
            const foundation::Status st = read_element_text_unescaped(tag.name, val, true);
            if (!st.is_ok()) return foundation::unexpected(st);
            std::uint32_t exact_mm_s = 0U;
            if (detail::parse_uint_variable(val.view(), exact_mm_s)) {
              pt.speed_mm_s = exact_mm_s;
            }
          }
          continue;
        }
        if (local == "speed" && pt.speed_mm_s == 0U) {
          if (!tag.is_self_closing) {
            foundation::StaticString<32> val{};
            const foundation::Status st = read_element_text_unescaped(tag.name, val, true);
            if (!st.is_ok()) return foundation::unexpected(st);
            std::int64_t speed_mms = 0LL;
            if (GeoCoordinate::parse_fixed_decimal(val.view(), 3U, speed_mms) && speed_mms >= 0LL) {
              pt.speed_mm_s = static_cast<std::uint32_t>(speed_mms);
            }
          }
          continue;
        }
        if (!tag.is_self_closing) {
          if (extensions_depth >= kMaxXmlNestingDepth) {
            return foundation::unexpected(
                make_navigation_status(NavigationError::GpxNestingOverflow));
          }
          ++extensions_depth;
        }
        continue;
      }

      if (foreign_depth > 0U) {
        if (tag.is_closing) {
          --foreign_depth;
        } else if (!tag.is_self_closing) {
          if (foreign_depth >= kMaxXmlNestingDepth) {
            return foundation::unexpected(
                make_navigation_status(NavigationError::GpxNestingOverflow));
          }
          ++foreign_depth;
        }
        continue;
      }

      if (tag.is_closing) {
        if (local == "trkpt") {
          return pt;
        }
        return foundation::unexpected(make_navigation_status(NavigationError::InvalidGpxSyntax));
      }

      if (local == "ele") {
        if (!tag.is_self_closing) {
          foundation::StaticString<64> val{};
          const foundation::Status st = read_element_text_unescaped(tag.name, val, true);
          if (!st.is_ok()) return foundation::unexpected(st);
          std::int64_t alt_mm = 0LL;
          if (GeoCoordinate::parse_fixed_decimal(val.view(), 3U, alt_mm)) {
            pt.coordinate.altitude_mm = static_cast<std::int32_t>(alt_mm);
            pt.coordinate.has_altitude = true;
          }
        }
      } else if (local == "time") {
        if (!tag.is_self_closing) {
          foundation::StaticString<64> val{};
          const foundation::Status st = read_element_text_unescaped(tag.name, val, true);
          if (!st.is_ok()) return foundation::unexpected(st);
          (void)detail::parse_iso8601_utc(val.view(), pt.utc_timestamp);
        }
      } else if (local == "hdop") {
        if (!tag.is_self_closing) {
          foundation::StaticString<32> val{};
          const foundation::Status st = read_element_text_unescaped(tag.name, val, true);
          if (!st.is_ok()) return foundation::unexpected(st);
          std::int64_t hdop_100 = 0LL;
          if (GeoCoordinate::parse_fixed_decimal(val.view(), 2U, hdop_100) &&
              hdop_100 >= 0LL && hdop_100 <= 9999LL) {
            pt.hdop_hundredths = static_cast<std::uint16_t>(hdop_100);
          }
        }
      } else if (local == "speed") {
        if (!tag.is_self_closing) {
          foundation::StaticString<32> val{};
          const foundation::Status st = read_element_text_unescaped(tag.name, val, true);
          if (!st.is_ok()) return foundation::unexpected(st);
          std::int64_t speed_mms = 0LL;
          if (GeoCoordinate::parse_fixed_decimal(val.view(), 3U, speed_mms) && speed_mms >= 0LL) {
            pt.speed_mm_s = static_cast<std::uint32_t>(speed_mms);
          }
        }
      } else if (local == "extensions") {
        if (!tag.is_self_closing) {
          extensions_depth = 1U;
        }
      } else if (!tag.is_self_closing) {
        foreign_depth = 1U;
      }
    }
  }

  storage::BufferedReader* reader_{nullptr};
  std::uint32_t waypoints_count_{0U};
  std::uint32_t track_points_count_{0U};
  std::uint32_t route_points_count_{0U};
  std::uint32_t segment_counter_{0U};
  std::uint32_t route_counter_{0U};
  std::uint32_t container_foreign_depth_{0U};
  bool in_trk_{false};
  bool in_trkseg_{false};
  bool in_rte_{false};
  bool rte_header_emitted_{false};
  bool finished_{false};
  GpxRouteHeader pending_rte_header_{};
  foundation::Optional<GpxStreamItem> staged_item_{};
};

static_assert(detail::days_from_civil_ymd(1970, 1, 1) == 0LL);
static_assert([]() constexpr {
  system::UtcTimestamp ts_utc{};
  system::UtcTimestamp ts_msk{};
  system::UtcTimestamp ts_est{};
  if (!detail::parse_iso8601_utc("2026-12-20T12:30:00.250Z", ts_utc)) return false;
  if (!detail::parse_iso8601_utc("2026-12-20T15:30:00.250+03:00", ts_msk)) return false;
  if (!detail::parse_iso8601_utc("2026-12-20T07:30:00.250-05:00", ts_est)) return false;
  return ts_utc.unix_seconds == ts_msk.unix_seconds &&
         ts_utc.unix_seconds == ts_est.unix_seconds && ts_utc.nanoseconds == 250'000'000U;
}());

}  // namespace gbx::api::navigation
