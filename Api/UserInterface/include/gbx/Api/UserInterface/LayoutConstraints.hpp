/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   LayoutConstraints.hpp
 *
 * Box-model size, padding, margin, and alignment constraint definitions.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"

namespace gbx::api::user_interface {

enum class StackDirection : std::uint8_t {
  Vertical = 0U,
  Horizontal = 1U,
};

enum class CrossAxisAlignment : std::uint8_t {
  Start = 0U,
  Center = 1U,
  End = 2U,
  Stretch = 3U,
};

enum class DockRegion : std::uint8_t {
  Top = 0U,
  Bottom = 1U,
  Left = 2U,
  Right = 3U,
  Fill = 4U,
};

// 4-sided pixel padding/margin insets (multiples of 2 px / 4 px per DESIGN_SYSTEM.md §2).
struct EdgeInsets {
  std::uint8_t left{0U};
  std::uint8_t top{0U};
  std::uint8_t right{0U};
  std::uint8_t bottom{0U};

  [[nodiscard]] static constexpr EdgeInsets zero() noexcept { return EdgeInsets{}; }

  [[nodiscard]] static constexpr EdgeInsets all(std::uint8_t uniform_px) noexcept {
    return EdgeInsets{uniform_px, uniform_px, uniform_px, uniform_px};
  }

  [[nodiscard]] static constexpr EdgeInsets symmetric(std::uint8_t horizontal_px,
                                                      std::uint8_t vertical_px) noexcept {
    return EdgeInsets{horizontal_px, vertical_px, horizontal_px, vertical_px};
  }

  [[nodiscard]] constexpr std::uint16_t horizontal_total() const noexcept {
    return static_cast<std::uint16_t>(left) + static_cast<std::uint16_t>(right);
  }

  [[nodiscard]] constexpr std::uint16_t vertical_total() const noexcept {
    return static_cast<std::uint16_t>(top) + static_cast<std::uint16_t>(bottom);
  }

  [[nodiscard]] constexpr graphics::Rectangle deflate_rect(
      const graphics::Rectangle& outer) const noexcept {
    return outer.inset_ltrb(static_cast<std::int16_t>(left), static_cast<std::int16_t>(top),
                            static_cast<std::int16_t>(right), static_cast<std::int16_t>(bottom));
  }

  [[nodiscard]] constexpr graphics::Size inflate_size(graphics::Size inner) const noexcept {
    return inner.expanded(horizontal_total(), vertical_total());
  }

  [[nodiscard]] constexpr auto operator<=>(const EdgeInsets&) const noexcept = default;
};

// Deterministic integer min/max box sizing constraints for `Widget::measure`.
struct BoxConstraints {
  std::uint16_t min_width{0U};
  std::uint16_t max_width{graphics::kTDeckDisplaySize.width};
  std::uint16_t min_height{0U};
  std::uint16_t max_height{graphics::kTDeckDisplaySize.height};

  [[nodiscard]] static constexpr BoxConstraints tight(graphics::Size exact) noexcept {
    return BoxConstraints{exact.width, exact.width, exact.height, exact.height};
  }

  [[nodiscard]] static constexpr BoxConstraints loose(graphics::Size maximum) noexcept {
    return BoxConstraints{0U, maximum.width, 0U, maximum.height};
  }

  [[nodiscard]] static constexpr BoxConstraints exact_width_loose_height(
      std::uint16_t fixed_width, std::uint16_t max_h) noexcept {
    return BoxConstraints{fixed_width, fixed_width, 0U, max_h};
  }

  [[nodiscard]] constexpr bool is_tight() const noexcept {
    return min_width == max_width && min_height == max_height;
  }

  [[nodiscard]] constexpr graphics::Size smallest() const noexcept {
    return graphics::Size{min_width, min_height};
  }

  [[nodiscard]] constexpr graphics::Size biggest() const noexcept {
    return graphics::Size{max_width, max_height};
  }

  [[nodiscard]] constexpr graphics::Size constrain(graphics::Size desired) const noexcept {
    return desired.clamped(smallest(), biggest());
  }

  [[nodiscard]] constexpr BoxConstraints deflate(EdgeInsets padding) const noexcept {
    const std::uint16_t h_pad = padding.horizontal_total();
    const std::uint16_t v_pad = padding.vertical_total();
    const std::uint16_t next_max_w = (max_width > h_pad) ? static_cast<std::uint16_t>(max_width - h_pad) : 0U;
    const std::uint16_t next_max_h = (max_height > v_pad) ? static_cast<std::uint16_t>(max_height - v_pad) : 0U;
    const std::uint16_t next_min_w =
        (min_width > h_pad) ? static_cast<std::uint16_t>(min_width - h_pad) : 0U;
    const std::uint16_t next_min_h =
        (min_height > v_pad) ? static_cast<std::uint16_t>(min_height - v_pad) : 0U;
    return BoxConstraints{
        (next_min_w <= next_max_w) ? next_min_w : next_max_w,
        next_max_w,
        (next_min_h <= next_max_h) ? next_min_h : next_max_h,
        next_max_h,
    };
  }

  [[nodiscard]] constexpr auto operator<=>(const BoxConstraints&) const noexcept = default;
};

struct FlexItemInput {
  graphics::Size measured_size{};
  std::uint8_t flex_weight{0U};
  bool visible{true};
};

// Pure-integer zero-heap 1D flex & 2D dock layout solver with exact remainder distribution
// (for example, 3 equal tabs across 320 px resolve cleanly to `107 + 106 + 107 = 320` px!).
class LayoutSolver {
 public:
  LayoutSolver() = delete;

  // Solves child rectangles along `direction` inside `container_bounds` (already inset by padding).
  static constexpr void solve_stack(
      const graphics::Rectangle& container_bounds, StackDirection direction, std::uint8_t gap_px,
      CrossAxisAlignment cross_align, std::span<const FlexItemInput> items,
      std::span<graphics::Rectangle> out_rects) noexcept {
    const std::size_t count = (items.size() <= out_rects.size()) ? items.size() : out_rects.size();
    std::size_t visible_count = 0U;
    std::uint32_t fixed_main_sum = 0U;
    std::uint32_t total_weight = 0U;

    for (std::size_t i = 0U; i < count; ++i) {
      out_rects[i] = graphics::Rectangle::empty_at(container_bounds.origin());
      if (!items[i].visible) {
        continue;
      }
      ++visible_count;
      if (items[i].flex_weight > 0U) {
        total_weight += items[i].flex_weight;
      } else {
        fixed_main_sum += (direction == StackDirection::Vertical) ? items[i].measured_size.height
                                                                  : items[i].measured_size.width;
      }
    }

    if (visible_count == 0U || container_bounds.is_empty()) {
      return;
    }

    const std::uint32_t total_gaps =
        static_cast<std::uint32_t>(visible_count - 1U) * static_cast<std::uint32_t>(gap_px);
    const std::uint32_t available_main =
        (direction == StackDirection::Vertical) ? container_bounds.height : container_bounds.width;
    const std::uint32_t available_cross =
        (direction == StackDirection::Vertical) ? container_bounds.width : container_bounds.height;
    const std::uint32_t occupied_fixed = fixed_main_sum + total_gaps;
    const std::uint32_t flex_pool =
        (available_main > occupied_fixed) ? (available_main - occupied_fixed) : 0U;

    std::uint32_t distributed_flex = 0U;
    std::uint32_t accumulated_weight = 0U;
    std::int32_t cursor_main =
        (direction == StackDirection::Vertical) ? container_bounds.top() : container_bounds.left();
    std::size_t seen_visible = 0U;

    for (std::size_t i = 0U; i < count; ++i) {
      if (!items[i].visible) {
        continue;
      }
      std::uint32_t item_main = 0U;
      if (items[i].flex_weight > 0U && total_weight > 0U) {
        accumulated_weight += items[i].flex_weight;
        const std::uint32_t target_cum = (flex_pool * accumulated_weight) / total_weight;
        item_main = target_cum - distributed_flex;
        distributed_flex = target_cum;
      } else {
        item_main = (direction == StackDirection::Vertical) ? items[i].measured_size.height
                                                            : items[i].measured_size.width;
      }

      const std::uint32_t measured_cross =
          (direction == StackDirection::Vertical) ? items[i].measured_size.width
                                                  : items[i].measured_size.height;
      std::uint32_t item_cross =
          (cross_align == CrossAxisAlignment::Stretch || measured_cross > available_cross)
              ? available_cross
              : measured_cross;

      std::int32_t cross_pos =
          (direction == StackDirection::Vertical) ? container_bounds.left() : container_bounds.top();
      if (cross_align == CrossAxisAlignment::Center && available_cross > item_cross) {
        cross_pos += static_cast<std::int32_t>((available_cross - item_cross) / 2U);
      } else if (cross_align == CrossAxisAlignment::End && available_cross > item_cross) {
        cross_pos += static_cast<std::int32_t>(available_cross - item_cross);
      }

      const auto clamped_main =
          static_cast<std::uint16_t>((item_main > 0xFFFFU) ? 0xFFFFU : item_main);
      const auto clamped_cross =
          static_cast<std::uint16_t>((item_cross > 0xFFFFU) ? 0xFFFFU : item_cross);

      if (direction == StackDirection::Vertical) {
        out_rects[i] = graphics::Rectangle{
            graphics::Point::saturate_i16(cross_pos),
            graphics::Point::saturate_i16(cursor_main),
            clamped_cross,
            clamped_main,
        };
      } else {
        out_rects[i] = graphics::Rectangle{
            graphics::Point::saturate_i16(cursor_main),
            graphics::Point::saturate_i16(cross_pos),
            clamped_main,
            clamped_cross,
        };
      }

      cursor_main += static_cast<std::int32_t>(clamped_main);
      ++seen_visible;
      if (seen_visible < visible_count) {
        cursor_main += static_cast<std::int32_t>(gap_px);
      }
    }
  }

  // Carves off a docked bar/panel from `remaining_area` in place.
  [[nodiscard]] static constexpr graphics::Rectangle carve_dock(
      graphics::Rectangle& remaining_area, DockRegion region,
      std::uint16_t requested_thickness_px) noexcept {
    switch (region) {
      case DockRegion::Top:
        return remaining_area.take_top(requested_thickness_px);
      case DockRegion::Bottom:
        return remaining_area.take_bottom(requested_thickness_px);
      case DockRegion::Left:
        return remaining_area.take_left(requested_thickness_px);
      case DockRegion::Right:
        return remaining_area.take_right(requested_thickness_px);
      case DockRegion::Fill: {
        const graphics::Rectangle all = remaining_area;
        remaining_area = graphics::Rectangle::empty_at(all.origin());
        return all;
      }
    }
    return graphics::Rectangle{};
  }
};

}  // namespace gbx::api::user_interface
