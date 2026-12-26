/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   GpxWaypoint.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for gpx waypoint.
 * Primary types: WaypointSymbolIcon, GpxWaypoint, GpxRouteHeader, GpxRoutePoint.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Navigation/GeoCoordinate.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::navigation {

enum class WaypointSymbolIcon : std::uint8_t {
  DefaultPin = 0,
  Campground = 1,
  Summit = 2,
  WaterSource = 3,
  Shelter = 4,
  HazardWarning = 5,
  Trailhead = 6,
  Parking = 7,
  MedicalAid = 8,
  MeshRepeaterSite = 9,
  ScenicViewpoint = 10,
  HomeBase = 11,
};

[[nodiscard]] constexpr std::string_view gpx_symbol_name_for(WaypointSymbolIcon icon) noexcept {
  switch (icon) {
    case WaypointSymbolIcon::DefaultPin: return "Flag, Blue";
    case WaypointSymbolIcon::Campground: return "Campground";
    case WaypointSymbolIcon::Summit: return "Summit";
    case WaypointSymbolIcon::WaterSource: return "Drinking Water";
    case WaypointSymbolIcon::Shelter: return "Lodge";
    case WaypointSymbolIcon::HazardWarning: return "Danger Area";
    case WaypointSymbolIcon::Trailhead: return "Trail Head";
    case WaypointSymbolIcon::Parking: return "Parking Area";
    case WaypointSymbolIcon::MedicalAid: return "Medical Facility";
    case WaypointSymbolIcon::MeshRepeaterSite: return "Radio Beacon";
    case WaypointSymbolIcon::ScenicViewpoint: return "Scenic Area";
    case WaypointSymbolIcon::HomeBase: return "Residence";
  }
  return "Flag, Blue";
}

[[nodiscard]] constexpr WaypointSymbolIcon parse_gpx_symbol_name(
    std::string_view gpx_sym) noexcept {
  if (gpx_sym == "Campground" || gpx_sym == "campground") return WaypointSymbolIcon::Campground;
  if (gpx_sym == "Summit" || gpx_sym == "summit") return WaypointSymbolIcon::Summit;
  if (gpx_sym == "Drinking Water" || gpx_sym == "Water") return WaypointSymbolIcon::WaterSource;
  if (gpx_sym == "Lodge" || gpx_sym == "Shelter") return WaypointSymbolIcon::Shelter;
  if (gpx_sym == "Danger Area" || gpx_sym == "Skull") return WaypointSymbolIcon::HazardWarning;
  if (gpx_sym == "Trail Head" || gpx_sym == "Trailhead") return WaypointSymbolIcon::Trailhead;
  if (gpx_sym == "Parking Area" || gpx_sym == "Parking") return WaypointSymbolIcon::Parking;
  if (gpx_sym == "Medical Facility" || gpx_sym == "First Aid") {
    return WaypointSymbolIcon::MedicalAid;
  }
  if (gpx_sym == "Radio Beacon" || gpx_sym == "MeshRepeater") {
    return WaypointSymbolIcon::MeshRepeaterSite;
  }
  if (gpx_sym == "Scenic Area" || gpx_sym == "Viewpoint") {
    return WaypointSymbolIcon::ScenicViewpoint;
  }
  if (gpx_sym == "Residence" || gpx_sym == "Home") return WaypointSymbolIcon::HomeBase;
  return WaypointSymbolIcon::DefaultPin;
}

// Named offline bookmark / Point of Interest stored in `/sd/maps/waypoints.gpx` with full
// Latin + Cyrillic UTF-8 text support.
struct GpxWaypoint {
  static constexpr std::size_t kMaxNameBytes = 64U;
  static constexpr std::size_t kMaxNotesBytes = 192U;

  GeoCoordinate coordinate{};
  foundation::StaticString<kMaxNameBytes> name{};
  WaypointSymbolIcon symbol_icon{WaypointSymbolIcon::DefaultPin};
  foundation::StaticString<kMaxNotesBytes> notes{};
  system::UtcTimestamp created_utc{};

  [[nodiscard]] static GpxWaypoint create(
      const GeoCoordinate& coord, std::string_view utf8_name,
      WaypointSymbolIcon icon = WaypointSymbolIcon::DefaultPin,
      std::string_view utf8_notes = {},
      const system::UtcTimestamp& timestamp = {}) noexcept {
    GpxWaypoint wpt{};
    wpt.coordinate = coord;
    (void)wpt.name.assign(utf8_name);
    wpt.symbol_icon = icon;
    (void)wpt.notes.assign(utf8_notes);
    wpt.created_utc = timestamp;
    return wpt;
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (!coordinate.is_valid()) {
      return make_navigation_status(NavigationError::InvalidCoordinateRange);
    }
    if (name.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }
};

// GPX 1.1 `<rte>` planned navigation route header (`<name>` and optional `<desc>`).
struct GpxRouteHeader {
  foundation::StaticString<GpxWaypoint::kMaxNameBytes> route_name{};
  foundation::StaticString<GpxWaypoint::kMaxNotesBytes> route_description{};
};

// GPX 1.1 `<rtept>` planned navigation turn / checkpoint vertex inside a `<rte>`.
// Unlike standalone `GpxWaypoint` bookmarks, `<rtept>` elements in GPX 1.1 routes may carry an
// empty `<name>` when exported by desktop route planners.
struct GpxRoutePoint {
  GeoCoordinate coordinate{};
  foundation::StaticString<GpxWaypoint::kMaxNameBytes> name{};
  WaypointSymbolIcon symbol_icon{WaypointSymbolIcon::DefaultPin};
  foundation::StaticString<GpxWaypoint::kMaxNotesBytes> notes{};
  system::UtcTimestamp created_utc{};

  [[nodiscard]] static GpxRoutePoint create(
      const GeoCoordinate& coord, std::string_view utf8_name = {},
      WaypointSymbolIcon icon = WaypointSymbolIcon::DefaultPin,
      std::string_view utf8_notes = {},
      const system::UtcTimestamp& timestamp = {}) noexcept {
    GpxRoutePoint pt{};
    pt.coordinate = coord;
    (void)pt.name.assign(utf8_name);
    pt.symbol_icon = icon;
    (void)pt.notes.assign(utf8_notes);
    pt.created_utc = timestamp;
    return pt;
  }

  [[nodiscard]] static GpxRoutePoint from_waypoint(const GpxWaypoint& wpt) noexcept {
    return GpxRoutePoint{wpt.coordinate, wpt.name, wpt.symbol_icon, wpt.notes, wpt.created_utc};
  }

  [[nodiscard]] GpxWaypoint to_waypoint() const noexcept {
    return GpxWaypoint{coordinate, name, symbol_icon, notes, created_utc};
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (!coordinate.is_valid()) {
      return make_navigation_status(NavigationError::InvalidCoordinateRange);
    }
    return foundation::Status::ok();
  }
};

// Emitted when `</rte>` closes a planned GPX 1.1 route.
struct GpxRouteBoundary {
  std::uint32_t route_index{0U};
};

}  // namespace gbx::api::navigation
