/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   Rectangle.hpp
 *
 * Axis-aligned integer rectangle with intersection, union, and inset operations.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <compare>
#include <cstdint>

#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Size.hpp"

namespace gbx::api::graphics {

struct RectangleSplitPair;

// Half-open pixel rectangle `[x, x + width) x [y, y + height)` matching DESIGN_SYSTEM.md:
// right and bottom bounds are exclusive.
struct Rectangle {
  std::int16_t x{0};
  std::int16_t y{0};
  std::uint16_t width{0U};
  std::uint16_t height{0U};

  [[nodiscard]] static constexpr Rectangle empty_at(Point origin_pt = Point::origin()) noexcept {
    return Rectangle{origin_pt.x, origin_pt.y, 0U, 0U};
  }

  [[nodiscard]] static constexpr Rectangle from_origin_size(Point origin_pt,
                                                            Size rect_extent) noexcept {
    return Rectangle{origin_pt.x, origin_pt.y, rect_extent.width, rect_extent.height};
  }

  [[nodiscard]] static constexpr Rectangle from_ltrb(std::int32_t left_x, std::int32_t top_y,
                                                     std::int32_t right_x,
                                                     std::int32_t bottom_y) noexcept {
    const std::int16_t clamped_l = Point::saturate_i16(left_x);
    const std::int16_t clamped_t = Point::saturate_i16(top_y);
    if (right_x <= static_cast<std::int32_t>(clamped_l) ||
        bottom_y <= static_cast<std::int32_t>(clamped_t)) {
      return Rectangle{clamped_l, clamped_t, 0U, 0U};
    }
    const std::int32_t raw_w = right_x - static_cast<std::int32_t>(clamped_l);
    const std::int32_t raw_h = bottom_y - static_cast<std::int32_t>(clamped_t);
    return Rectangle{
        clamped_l,
        clamped_t,
        (raw_w > 0xFFFF) ? static_cast<std::uint16_t>(0xFFFFU)
                         : static_cast<std::uint16_t>(raw_w),
        (raw_h > 0xFFFF) ? static_cast<std::uint16_t>(0xFFFFU)
                         : static_cast<std::uint16_t>(raw_h),
    };
  }

  [[nodiscard]] static constexpr Rectangle full_tdeck_screen() noexcept {
    return Rectangle{0, 0, kTDeckDisplaySize.width, kTDeckDisplaySize.height};
  }

  [[nodiscard]] constexpr Point origin() const noexcept { return Point{x, y}; }
  [[nodiscard]] constexpr Size extent() const noexcept { return Size{width, height}; }

  [[nodiscard]] constexpr std::int32_t left() const noexcept { return x; }
  [[nodiscard]] constexpr std::int32_t top() const noexcept { return y; }
  [[nodiscard]] constexpr std::int32_t right() const noexcept {
    return static_cast<std::int32_t>(x) + static_cast<std::int32_t>(width);
  }
  [[nodiscard]] constexpr std::int32_t bottom() const noexcept {
    return static_cast<std::int32_t>(y) + static_cast<std::int32_t>(height);
  }

  [[nodiscard]] constexpr Point center() const noexcept {
    return Point{
        Point::saturate_i16(static_cast<std::int32_t>(x) + static_cast<std::int32_t>(width / 2U)),
        Point::saturate_i16(static_cast<std::int32_t>(y) + static_cast<std::int32_t>(height / 2U)),
    };
  }

  [[nodiscard]] constexpr bool is_empty() const noexcept { return width == 0U || height == 0U; }

  [[nodiscard]] constexpr std::uint32_t area() const noexcept {
    return static_cast<std::uint32_t>(width) * static_cast<std::uint32_t>(height);
  }

  [[nodiscard]] constexpr bool contains(Point pt) const noexcept {
    if (is_empty()) {
      return false;
    }
    const std::int32_t px = pt.x;
    const std::int32_t py = pt.y;
    return px >= left() && px < right() && py >= top() && py < bottom();
  }

  [[nodiscard]] constexpr bool contains_rect(const Rectangle& inner) const noexcept {
    if (inner.is_empty()) {
      return true;
    }
    if (is_empty()) {
      return false;
    }
    return inner.left() >= left() && inner.top() >= top() && inner.right() <= right() &&
           inner.bottom() <= bottom();
  }

  [[nodiscard]] constexpr bool intersects(const Rectangle& other) const noexcept {
    if (is_empty() || other.is_empty()) {
      return false;
    }
    return left() < other.right() && right() > other.left() && top() < other.bottom() &&
           bottom() > other.top();
  }

  // Returns true if two non-empty rectangles overlap OR share a contiguous edge/corner.
  [[nodiscard]] constexpr bool touches_or_intersects(const Rectangle& other) const noexcept {
    if (is_empty() || other.is_empty()) {
      return false;
    }
    return left() <= other.right() && right() >= other.left() && top() <= other.bottom() &&
           bottom() >= other.top();
  }

  [[nodiscard]] constexpr Rectangle intersection(const Rectangle& other) const noexcept {
    if (!intersects(other)) {
      return Rectangle{};
    }
    const std::int32_t l = (left() >= other.left()) ? left() : other.left();
    const std::int32_t t = (top() >= other.top()) ? top() : other.top();
    const std::int32_t r = (right() <= other.right()) ? right() : other.right();
    const std::int32_t b = (bottom() <= other.bottom()) ? bottom() : other.bottom();
    return from_ltrb(l, t, r, b);
  }

  [[nodiscard]] constexpr Rectangle bounding_union(const Rectangle& other) const noexcept {
    if (is_empty()) {
      return other;
    }
    if (other.is_empty()) {
      return *this;
    }
    const std::int32_t l = (left() <= other.left()) ? left() : other.left();
    const std::int32_t t = (top() <= other.top()) ? top() : other.top();
    const std::int32_t r = (right() >= other.right()) ? right() : other.right();
    const std::int32_t b = (bottom() >= other.bottom()) ? bottom() : other.bottom();
    return from_ltrb(l, t, r, b);
  }

  [[nodiscard]] constexpr Rectangle translated(std::int32_t delta_x,
                                               std::int32_t delta_y) const noexcept {
    const Point moved = origin().translated(delta_x, delta_y);
    return Rectangle{moved.x, moved.y, width, height};
  }

  [[nodiscard]] constexpr Rectangle inset_ltrb(std::int16_t inset_left, std::int16_t inset_top,
                                               std::int16_t inset_right,
                                               std::int16_t inset_bottom) const noexcept {
    return from_ltrb(left() + static_cast<std::int32_t>(inset_left),
                     top() + static_cast<std::int32_t>(inset_top),
                     right() - static_cast<std::int32_t>(inset_right),
                     bottom() - static_cast<std::int32_t>(inset_bottom));
  }

  [[nodiscard]] constexpr Rectangle inset(std::int16_t horizontal,
                                          std::int16_t vertical) const noexcept {
    return inset_ltrb(horizontal, vertical, horizontal, vertical);
  }

  [[nodiscard]] constexpr Rectangle inset(std::int16_t all_sides) const noexcept {
    return inset(all_sides, all_sides);
  }

  [[nodiscard]] constexpr RectangleSplitPair split_top(std::uint16_t slice_height) const noexcept;
  [[nodiscard]] constexpr RectangleSplitPair split_bottom(std::uint16_t slice_height) const noexcept;
  [[nodiscard]] constexpr RectangleSplitPair split_left(std::uint16_t slice_width) const noexcept;
  [[nodiscard]] constexpr RectangleSplitPair split_right(std::uint16_t slice_width) const noexcept;

  [[nodiscard]] constexpr Rectangle take_top(std::uint16_t slice_height) noexcept;
  [[nodiscard]] constexpr Rectangle take_bottom(std::uint16_t slice_height) noexcept;
  [[nodiscard]] constexpr Rectangle take_left(std::uint16_t slice_width) noexcept;
  [[nodiscard]] constexpr Rectangle take_right(std::uint16_t slice_width) noexcept;

  [[nodiscard]] constexpr auto operator<=>(const Rectangle&) const noexcept = default;
};

struct RectangleSplitPair {
  Rectangle sliced{};
  Rectangle remainder{};
};

constexpr RectangleSplitPair Rectangle::split_top(std::uint16_t slice_height) const noexcept {
  const std::uint16_t taken_h = (slice_height <= height) ? slice_height : height;
  const std::uint16_t rem_h = static_cast<std::uint16_t>(height - taken_h);
  const std::int16_t rem_y = Point::saturate_i16(top() + static_cast<std::int32_t>(taken_h));
  return RectangleSplitPair{
      Rectangle{x, y, width, taken_h},
      Rectangle{x, rem_y, width, rem_h},
  };
}

constexpr RectangleSplitPair Rectangle::split_bottom(std::uint16_t slice_height) const noexcept {
  const std::uint16_t taken_h = (slice_height <= height) ? slice_height : height;
  const std::uint16_t rem_h = static_cast<std::uint16_t>(height - taken_h);
  const std::int16_t slice_y = Point::saturate_i16(top() + static_cast<std::int32_t>(rem_h));
  return RectangleSplitPair{
      Rectangle{x, slice_y, width, taken_h},
      Rectangle{x, y, width, rem_h},
  };
}

constexpr RectangleSplitPair Rectangle::split_left(std::uint16_t slice_width) const noexcept {
  const std::uint16_t taken_w = (slice_width <= width) ? slice_width : width;
  const std::uint16_t rem_w = static_cast<std::uint16_t>(width - taken_w);
  const std::int16_t rem_x = Point::saturate_i16(left() + static_cast<std::int32_t>(taken_w));
  return RectangleSplitPair{
      Rectangle{x, y, taken_w, height},
      Rectangle{rem_x, y, rem_w, height},
  };
}

constexpr RectangleSplitPair Rectangle::split_right(std::uint16_t slice_width) const noexcept {
  const std::uint16_t taken_w = (slice_width <= width) ? slice_width : width;
  const std::uint16_t rem_w = static_cast<std::uint16_t>(width - taken_w);
  const std::int16_t slice_x = Point::saturate_i16(left() + static_cast<std::int32_t>(rem_w));
  return RectangleSplitPair{
      Rectangle{slice_x, y, taken_w, height},
      Rectangle{x, y, rem_w, height},
  };
}

constexpr Rectangle Rectangle::take_top(std::uint16_t slice_height) noexcept {
  const RectangleSplitPair pair = split_top(slice_height);
  *this = pair.remainder;
  return pair.sliced;
}

constexpr Rectangle Rectangle::take_bottom(std::uint16_t slice_height) noexcept {
  const RectangleSplitPair pair = split_bottom(slice_height);
  *this = pair.remainder;
  return pair.sliced;
}

constexpr Rectangle Rectangle::take_left(std::uint16_t slice_width) noexcept {
  const RectangleSplitPair pair = split_left(slice_width);
  *this = pair.remainder;
  return pair.sliced;
}

constexpr Rectangle Rectangle::take_right(std::uint16_t slice_width) noexcept {
  const RectangleSplitPair pair = split_right(slice_width);
  *this = pair.remainder;
  return pair.sliced;
}

static_assert(sizeof(Rectangle) == 8U);
static_assert(Rectangle::full_tdeck_screen().contains(Point{319, 239}));
static_assert(!Rectangle::full_tdeck_screen().contains(Point{320, 240}));
static_assert(Rectangle::full_tdeck_screen().split_top(18U).remainder ==
              Rectangle{0, 18, 320U, 222U});

}  // namespace gbx::api::graphics
