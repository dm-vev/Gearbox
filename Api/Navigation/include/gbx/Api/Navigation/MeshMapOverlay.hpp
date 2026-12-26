/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   MeshMapOverlay.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for mesh map overlay.
 * Primary types: MeshPinAgeTier, MeshMapPin, MeshOverlayOptions, MeshMapOverlay.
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

#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/NodeIdentity.hpp"
#include "gbx/Api/MeshRadio/NodeRecord.hpp"
#include "gbx/Api/Navigation/CompassBearing.hpp"
#include "gbx/Api/Navigation/GeoCoordinate.hpp"
#include "gbx/Api/Navigation/MapProjection.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::navigation {

enum class MeshPinAgeTier : std::uint8_t {
  LiveFresh = 0,       // Heard < 5 min ago (alpha 255)
  RecentActive = 1,    // Heard 5..30 min ago (alpha 200)
  AgingStale = 2,      // Heard 30 min..6 hours ago (alpha 120)
  HistoricalGhost = 3  // Heard > 6 hours ago (alpha 64)
};

// Projected visual descriptor for a live `mesh_radio::NodeRecord` rendered onto the 320x240 map.
struct MeshMapPin {
  mesh_radio::NodeIdentity identity{};
  mesh_radio::MeshProtocolKind protocol{mesh_radio::MeshProtocolKind::Meshtastic};
  mesh_radio::NodeRole role{mesh_radio::NodeRole::Client};
  foundation::StaticString<4> short_name{};
  foundation::StaticString<48> long_name{};
  foundation::StaticString<3> protocol_badge{};  // `"MC"` (MeshCore) or `"MT"` (Meshtastic)

  GeoCoordinate coordinate{};
  graphics::Point screen_point{};
  bool clamped_to_viewport_border{false};

  std::uint64_t distance_from_observer_meters{0ULL};
  CompassBearing bearing_from_observer{};
  MeshPinAgeTier age_tier{MeshPinAgeTier::LiveFresh};
  std::uint8_t opacity_alpha{255U};  // 0..255 age fade intensity

  std::uint8_t hops_away{0U};
  std::int16_t last_rssi_dbm{-140};
  std::int8_t last_snr_quarter_db{0};
  bool is_favorite{false};
  bool is_selected{false};
};

struct MeshOverlayOptions {
  bool clamp_favorite_pins_to_screen_edge{true};
  std::int16_t edge_clamp_margin_px{10};
  foundation::Duration max_visible_age{foundation::Duration::from_seconds(86'400)};  // 24 hours
};

// Projects live `mesh_radio::NodeRecord` telemetry onto a `320x240` `MapViewport` with observer
// Haversine distance, forward bearing arrow angle, age-fade opacity, `"MC"`/`"MT"` protocol
// badges, and 4-way optical trackball + capacitive touch pin selection (`PRODUCT_VISION.md` §6.3).
class MeshMapOverlay {
 public:
  static constexpr std::size_t kMaxProjectedPins = 64U;

  MeshMapOverlay() noexcept = default;

  // Rebuilds the projected pin layer from `nodes` relative to `viewport`, `observer_position`
  // (e.g. current `GnssFix::coordinate` or `viewport.center()`), and `current_utc`.
  std::size_t rebuild_projection(
      std::span<const mesh_radio::NodeRecord> nodes,
      const MapViewport& viewport,
      const GeoCoordinate& observer_position,
      const system::UtcTimestamp& current_utc,
      const MeshOverlayOptions& options = {}) noexcept {
    pin_count_ = 0U;
    const graphics::Rectangle screen = viewport.screen_rectangle();
    if (screen.is_empty()) {
      return 0U;
    }
    const graphics::Rectangle clamped_inner = screen.inset(options.edge_clamp_margin_px);
    const GeoCoordinate ref_coord =
        observer_position.is_non_zero() ? observer_position : viewport.center();

    for (const auto& node : nodes) {
      if (pin_count_ >= kMaxProjectedPins || node.is_ignored ||
          !node.last_known_position.has_value()) {
        continue;
      }
      const mesh_radio::NodeKnownPosition& pos = node.last_known_position.value();
      if (!pos.is_valid()) {
        continue;
      }

      const foundation::Duration age = node.age_at(current_utc);
      if (node.last_heard_utc.unix_seconds > 0 && age > options.max_visible_age &&
          !node.is_favorite) {
        continue;
      }

      const GeoCoordinate node_geo =
          GeoCoordinate::from_e7(pos.latitude_e7, pos.longitude_e7, pos.altitude_mm, true);
      const auto projected_pt = viewport.geo_to_screen(node_geo);
      if (!projected_pt.has_value()) {
        continue;
      }

      graphics::Point final_pt = projected_pt.value();
      bool border_clamped = false;
      if (!screen.contains(final_pt)) {
        if (!node.is_favorite || !options.clamp_favorite_pins_to_screen_edge ||
            clamped_inner.is_empty()) {
          continue;
        }
        final_pt = final_pt.clamped(
            clamped_inner.x, clamped_inner.y,
            graphics::Point::saturate_i16(clamped_inner.right() - 1),
            graphics::Point::saturate_i16(clamped_inner.bottom() - 1));
        border_clamped = true;
      }

      MeshMapPin pin{};
      pin.identity = node.identity;
      pin.protocol = node.protocol;
      pin.role = node.role;
      pin.short_name = node.short_name;
      pin.long_name = node.long_name;
      (void)pin.protocol_badge.assign(
          mesh_radio::protocol_descriptor_for(node.protocol).short_badge);
      pin.coordinate = node_geo;
      pin.screen_point = final_pt;
      pin.clamped_to_viewport_border = border_clamped;

      pin.distance_from_observer_meters = ref_coord.distance_meters_to(node_geo);
      pin.bearing_from_observer = CompassBearing::from_decidegrees(
          static_cast<std::int32_t>(ref_coord.initial_azimuth_decidegrees_to(node_geo)));

      classify_age_fade(age, pin.age_tier, pin.opacity_alpha);
      pin.hops_away = node.hops_away;
      pin.last_rssi_dbm = node.last_rssi_dbm;
      pin.last_snr_quarter_db = node.last_snr_quarter_db;
      pin.is_favorite = node.is_favorite;
      pin.is_selected =
          selected_identity_.has_value() &&
          (selected_identity_.value() == node.identity ||
           selected_identity_.value().matches_node_address(node.identity));

      pins_[pin_count_++] = pin;
    }
    return pin_count_;
  }

  [[nodiscard]] std::span<const MeshMapPin> projected_pins() const noexcept {
    const std::size_t n = (pin_count_ <= kMaxProjectedPins) ? pin_count_ : kMaxProjectedPins;
    return std::span<const MeshMapPin>{pins_.data(), n};
  }

  [[nodiscard]] foundation::Optional<MeshMapPin> selected_pin() const noexcept {
    if (!selected_identity_.has_value()) {
      return foundation::kNullOpt;
    }
    for (std::size_t i = 0U; i < pin_count_; ++i) {
      if (pins_[i].identity == selected_identity_.value() ||
          pins_[i].identity.matches_node_address(selected_identity_.value())) {
        return pins_[i];
      }
    }
    return foundation::kNullOpt;
  }

  // Hit-tests a capacitive touch tap or crosshair cursor within `hit_radius_px` on the 320x240 map.
  [[nodiscard]] bool select_pin_near_point(graphics::Point touch_or_cursor_px,
                                           std::uint16_t hit_radius_px = 14U) noexcept {
    const std::uint64_t max_dist_sq =
        static_cast<std::uint64_t>(hit_radius_px) * static_cast<std::uint64_t>(hit_radius_px);
    std::size_t best_idx = kMaxProjectedPins;
    std::uint64_t best_dist_sq = max_dist_sq + 1ULL;

    for (std::size_t i = 0U; i < pin_count_; ++i) {
      const std::uint64_t d2 = pins_[i].screen_point.distance_squared(touch_or_cursor_px);
      if (d2 <= max_dist_sq && d2 < best_dist_sq) {
        best_dist_sq = d2;
        best_idx = i;
      }
    }
    if (best_idx >= pin_count_) {
      return false;
    }
    apply_selection_index(best_idx);
    return true;
  }

  // 4-direction optical trackball spatial pin jumper: moves selection to the nearest pin in the
  // half-plane pointed to by `(step_dx, step_dy)`.
  [[nodiscard]] bool select_next_pin_in_direction(std::int8_t step_dx,
                                                  std::int8_t step_dy) noexcept {
    if (pin_count_ == 0U || (step_dx == 0 && step_dy == 0)) {
      return false;
    }
    graphics::Point origin_pt = pins_[0U].screen_point;
    bool had_current = false;
    for (std::size_t i = 0U; i < pin_count_; ++i) {
      if (pins_[i].is_selected) {
        origin_pt = pins_[i].screen_point;
        had_current = true;
        break;
      }
    }
    if (!had_current) {
      apply_selection_index(0U);
      return true;
    }

    std::size_t best_idx = kMaxProjectedPins;
    std::int64_t best_score = 0x7FFFFFFFFFFFFFFFLL;
    for (std::size_t i = 0U; i < pin_count_; ++i) {
      if (pins_[i].is_selected) {
        continue;
      }
      const std::int64_t vx =
          static_cast<std::int64_t>(pins_[i].screen_point.x) - static_cast<std::int64_t>(origin_pt.x);
      const std::int64_t vy =
          static_cast<std::int64_t>(pins_[i].screen_point.y) - static_cast<std::int64_t>(origin_pt.y);
      const std::int64_t forward_dot = (vx * step_dx) + (vy * step_dy);
      if (forward_dot <= 0LL) {
        continue;
      }
      // Favor pins aligned with the trackball axis while penalizing perpendicular drift (`* 3`).
      const std::int64_t cross_mag = (vx * step_dy) - (vy * step_dx);
      const std::int64_t abs_cross = (cross_mag < 0LL) ? -cross_mag : cross_mag;
      const std::int64_t score = forward_dot + (abs_cross * 3LL);
      if (score < best_score) {
        best_score = score;
        best_idx = i;
      }
    }
    if (best_idx >= pin_count_) {
      return false;
    }
    apply_selection_index(best_idx);
    return true;
  }

  [[nodiscard]] bool cycle_next_pin() noexcept {
    if (pin_count_ == 0U) {
      return false;
    }
    for (std::size_t i = 0U; i < pin_count_; ++i) {
      if (pins_[i].is_selected) {
        apply_selection_index((i + 1U) % pin_count_);
        return true;
      }
    }
    apply_selection_index(0U);
    return true;
  }

  void clear_selection() noexcept {
    selected_identity_.reset();
    for (std::size_t i = 0U; i < pin_count_; ++i) {
      pins_[i].is_selected = false;
    }
  }

 private:
  static constexpr void classify_age_fade(foundation::Duration age, MeshPinAgeTier& out_tier,
                                          std::uint8_t& out_alpha) noexcept {
    if (age <= foundation::Duration::from_seconds(300)) {
      out_tier = MeshPinAgeTier::LiveFresh;
      out_alpha = 255U;
    } else if (age <= foundation::Duration::from_seconds(1'800)) {
      out_tier = MeshPinAgeTier::RecentActive;
      out_alpha = 200U;
    } else if (age <= foundation::Duration::from_seconds(21'600)) {
      out_tier = MeshPinAgeTier::AgingStale;
      out_alpha = 120U;
    } else {
      out_tier = MeshPinAgeTier::HistoricalGhost;
      out_alpha = 64U;
    }
  }

  void apply_selection_index(std::size_t target_idx) noexcept {
    for (std::size_t i = 0U; i < pin_count_; ++i) {
      pins_[i].is_selected = (i == target_idx);
    }
    if (target_idx < pin_count_) {
      selected_identity_.emplace(pins_[target_idx].identity);
    }
  }

  std::array<MeshMapPin, kMaxProjectedPins> pins_{};
  std::size_t pin_count_{0U};
  foundation::Optional<mesh_radio::NodeIdentity> selected_identity_{};
};

}  // namespace gbx::api::navigation
