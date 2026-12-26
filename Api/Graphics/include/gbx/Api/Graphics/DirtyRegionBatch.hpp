/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   DirtyRegionBatch.hpp
 *
 * Bounded dirty-rectangle coalescer minimizing SPI/display framebuffer flushes.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Graphics/Rectangle.hpp"

namespace gbx::api::graphics {

// Bounded 16-slot dirty region coalescer designed for the LilyGO T-Deck Plus shared SPI bus
// (ST7789 TFT + SX1262 LoRa + microSD). Coalesces overlapping and nearby rectangles to keep SPI
// `CASET`/`RASET` DMA window setup overhead bounded without needlessly repainting clean pixels.
class DirtyRegionBatch {
 public:
  static constexpr std::size_t kMaxRegions = 16U;
  static constexpr std::uint32_t kDefaultMergeAreaAllowancePx = 512U;

  constexpr DirtyRegionBatch() noexcept = default;

  constexpr explicit DirtyRegionBatch(
      Rectangle clip_bounds,
      std::uint32_t merge_area_allowance_px = kDefaultMergeAreaAllowancePx) noexcept
      : bounds_(clip_bounds), merge_allowance_px_(merge_area_allowance_px) {}

  constexpr void set_bounds(Rectangle clip_bounds) noexcept {
    bounds_ = clip_bounds;
    std::size_t write_idx = 0U;
    for (std::size_t i = 0U; i < count_; ++i) {
      const Rectangle clipped = regions_[i].intersection(bounds_);
      if (!clipped.is_empty()) {
        regions_[write_idx++] = clipped;
      }
    }
    count_ = write_idx;
  }

  [[nodiscard]] constexpr Rectangle bounds() const noexcept { return bounds_; }

  constexpr void clear() noexcept { count_ = 0U; }

  [[nodiscard]] constexpr bool empty() const noexcept { return count_ == 0U; }
  [[nodiscard]] constexpr std::size_t region_count() const noexcept { return count_; }

  [[nodiscard]] constexpr std::span<const Rectangle> regions() const noexcept {
    return std::span<const Rectangle>{regions_.data(), count_};
  }

  [[nodiscard]] constexpr const Rectangle* begin() const noexcept { return regions_.data(); }
  [[nodiscard]] constexpr const Rectangle* end() const noexcept { return regions_.data() + count_; }

  constexpr void mark_full_bounds() noexcept {
    if (bounds_.is_empty()) {
      count_ = 0U;
      return;
    }
    regions_[0] = bounds_;
    count_ = 1U;
  }

  // Marks `dirty_rect` damaged, clipping against `bounds_` and coalescing overlapping/adjacent
  // regions when doing so does not inflate pixel transfer area beyond `merge_allowance_px_`.
  constexpr void mark_dirty(const Rectangle& dirty_rect) noexcept {
    Rectangle candidate = dirty_rect.intersection(bounds_);
    if (candidate.is_empty()) {
      return;
    }

    // Fast containment check.
    for (std::size_t i = 0U; i < count_; ++i) {
      if (regions_[i].contains_rect(candidate)) {
        return;
      }
    }

    // Absorb any existing rectangles contained inside or cheaply mergeable with `candidate`.
    bool merged_any = true;
    while (merged_any) {
      merged_any = false;
      for (std::size_t i = 0U; i < count_; ++i) {
        const Rectangle& existing = regions_[i];
        if (candidate.contains_rect(existing) || should_coalesce(candidate, existing)) {
          candidate = candidate.bounding_union(existing);
          remove_at(i);
          merged_any = true;
          break;
        }
      }
    }

    if (count_ < kMaxRegions) {
      regions_[count_++] = candidate;
      return;
    }

    // Batch is full (`kMaxRegions == 16`): merge the pair (including `candidate`) with the
    // smallest bounding-union pixel inflation so zero dirty pixels are ever lost.
    std::size_t best_first = kMaxRegions;  // `kMaxRegions` denotes `candidate`
    std::size_t best_second = 0U;
    std::uint32_t best_extra_area = 0xFFFFFFFFU;

    for (std::size_t i = 0U; i < count_; ++i) {
      const std::uint32_t extra_with_candidate = union_waste_area(candidate, regions_[i]);
      if (extra_with_candidate < best_extra_area) {
        best_extra_area = extra_with_candidate;
        best_first = kMaxRegions;
        best_second = i;
      }
      for (std::size_t j = i + 1U; j < count_; ++j) {
        const std::uint32_t extra_pair = union_waste_area(regions_[i], regions_[j]);
        if (extra_pair < best_extra_area) {
          best_extra_area = extra_pair;
          best_first = i;
          best_second = j;
        }
      }
    }

    if (best_first == kMaxRegions) {
      regions_[best_second] = regions_[best_second].bounding_union(candidate);
    } else {
      regions_[best_first] = regions_[best_first].bounding_union(regions_[best_second]);
      regions_[best_second] = candidate;
    }
  }

  [[nodiscard]] constexpr Rectangle bounding_box() const noexcept {
    Rectangle acc{};
    for (std::size_t i = 0U; i < count_; ++i) {
      acc = acc.bounding_union(regions_[i]);
    }
    return acc;
  }

  [[nodiscard]] constexpr std::uint32_t total_dirty_pixels() const noexcept {
    std::uint32_t sum = 0U;
    for (std::size_t i = 0U; i < count_; ++i) {
      sum += regions_[i].area();
    }
    return sum;
  }

 private:
  [[nodiscard]] static constexpr std::uint32_t union_waste_area(const Rectangle& a,
                                                                const Rectangle& b) noexcept {
    const Rectangle combined = a.bounding_union(b);
    const Rectangle overlap = a.intersection(b);
    const std::uint32_t exact_covered = (a.area() + b.area()) - overlap.area();
    return (combined.area() >= exact_covered) ? (combined.area() - exact_covered) : 0U;
  }

  [[nodiscard]] constexpr bool should_coalesce(const Rectangle& a,
                                               const Rectangle& b) const noexcept {
    if (!a.touches_or_intersects(b)) {
      return false;
    }
    return union_waste_area(a, b) <= merge_allowance_px_;
  }

  constexpr void remove_at(std::size_t index) noexcept {
    if (index < count_) {
      --count_;
      regions_[index] = regions_[count_];
    }
  }

  Rectangle bounds_{Rectangle::full_tdeck_screen()};
  std::uint32_t merge_allowance_px_{kDefaultMergeAreaAllowancePx};
  std::array<Rectangle, kMaxRegions> regions_{};
  std::size_t count_{0U};
};

}  // namespace gbx::api::graphics
