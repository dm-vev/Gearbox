/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   Surface.hpp
 *
 * Abstract drawing surface bridging pixel buffers and display presentation.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Graphics/DirtyRegionBatch.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/PixelBuffer.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/System/SharedMemory.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::graphics {

struct SurfaceIdTag {};
using SurfaceId = foundation::StrongId<SurfaceIdTag, std::uint32_t>;

// Deterministic compositor Z-stacking tiers on the 320x240 Gearbox6 communicator display.
enum class SurfaceLayer : std::uint8_t {
  Background = 0U,
  Application = 1U,
  SplitPane = 2U,
  StatusBar = 3U,
  PopupMenu = 4U,
  ModalDialog = 5U,
  InputMethodHint = 6U,
  NotificationToast = 7U,
  LockScreen = 8U,
};

enum class SurfaceFlag : std::uint32_t {
  None = 0U,
  DoubleBuffered = (1U << 0),
  Opaque = (1U << 1),
  // PIN, TOTP, and Password Vault surfaces: excluded from task-switcher snapshots and zero-scrubbed
  // across BOTH front and back PSRAM buffers upon lock/close (DESIGN_SYSTEM.md §7).
  SensitiveContent = (1U << 2),
  HardwareVerticalScroll = (1U << 3),
};

using SurfaceFlags = foundation::Flags<SurfaceFlag>;

[[nodiscard]] constexpr SurfaceFlags operator|(SurfaceFlag lhs, SurfaceFlag rhs) noexcept {
  return SurfaceFlags{lhs} | SurfaceFlags{rhs};
}

// ST7789 hardware vertical scroll (`VSCRDEF` / `VSCRSADD`) hint allowing zero-copy scanout scrolling
// of the central list/terminal area while keeping the 18px top status bar and bottom command bar
// stationary.
struct HardwareVerticalScrollHint {
  bool enabled{false};
  std::uint16_t top_fixed_rows_px{18U};
  std::uint16_t scroll_zone_rows_px{204U};
  std::uint16_t bottom_fixed_rows_px{18U};
  std::uint16_t scroll_offset_px{0U};

  [[nodiscard]] constexpr bool is_valid_for_panel(Size panel = kTDeckDisplaySize) const noexcept {
    if (!enabled) {
      return true;
    }
    const std::uint32_t total = static_cast<std::uint32_t>(top_fixed_rows_px) +
                                static_cast<std::uint32_t>(scroll_zone_rows_px) +
                                static_cast<std::uint32_t>(bottom_fixed_rows_px);
    return total == panel.height && scroll_zone_rows_px > 0U &&
           scroll_offset_px < scroll_zone_rows_px;
  }
};

// Fluent configuration builder for `DisplaySession::create_surface` and local test surfaces.
class SurfaceConfig {
 public:
  constexpr SurfaceConfig() noexcept = default;

  constexpr SurfaceConfig& with_bounds(Rectangle surface_bounds) noexcept {
    bounds_ = surface_bounds;
    return *this;
  }

  constexpr SurfaceConfig& with_layer(SurfaceLayer z_layer) noexcept {
    layer_ = z_layer;
    return *this;
  }

  constexpr SurfaceConfig& with_flags(SurfaceFlags flag_mask) noexcept {
    flags_ = flag_mask;
    return *this;
  }

  constexpr SurfaceConfig& with_double_buffering(bool enabled = true) noexcept {
    if (enabled) {
      flags_.set(SurfaceFlag::DoubleBuffered);
    } else {
      flags_.clear(SurfaceFlag::DoubleBuffered);
    }
    return *this;
  }

  constexpr SurfaceConfig& with_sensitive_content(bool sensitive = true) noexcept {
    if (sensitive) {
      flags_.set(SurfaceFlag::SensitiveContent);
    } else {
      flags_.clear(SurfaceFlag::SensitiveContent);
    }
    return *this;
  }

  constexpr SurfaceConfig& with_placement(system::MemoryPlacement mem_placement) noexcept {
    placement_ = mem_placement;
    return *this;
  }

  SurfaceConfig& with_title(std::string_view debug_title) noexcept {
    (void)title_.assign(debug_title);
    return *this;
  }

  [[nodiscard]] constexpr Rectangle bounds() const noexcept { return bounds_; }
  [[nodiscard]] constexpr SurfaceLayer layer() const noexcept { return layer_; }
  [[nodiscard]] constexpr SurfaceFlags flags() const noexcept { return flags_; }
  [[nodiscard]] constexpr system::MemoryPlacement placement() const noexcept { return placement_; }
  [[nodiscard]] std::string_view title() const noexcept { return title_.view(); }

 private:
  Rectangle bounds_{Rectangle::full_tdeck_screen()};
  SurfaceLayer layer_{SurfaceLayer::Application};
  SurfaceFlags flags_{SurfaceFlag::DoubleBuffered | SurfaceFlag::Opaque};
  system::MemoryPlacement placement_{system::MemoryPlacement::PsramDefault};
  foundation::StaticString<23U> title_{};
};

// Move-only RAII double-buffered `system::SharedMemory`-backed window surface (`307,200` bytes in
// PSRAM for a full-screen 320x240 RGB565 double-buffered surface per DESIGN_SYSTEM.md §8).
class Surface {
 public:
  Surface() noexcept = default;

  Surface(SurfaceId assigned_id, Rectangle surface_bounds, SurfaceLayer z_layer,
          SurfaceFlags surface_flags, SharedPixelBuffer buffer_zero,
          SharedPixelBuffer buffer_one = SharedPixelBuffer{}) noexcept
      : id_(assigned_id),
        bounds_(surface_bounds),
        layer_(z_layer),
        flags_(surface_flags),
        buffers_{std::move(buffer_zero), std::move(buffer_one)},
        dirty_(Rectangle{0, 0, surface_bounds.width, surface_bounds.height}) {}

  Surface(const Surface&) = delete;
  Surface& operator=(const Surface&) = delete;

  Surface(Surface&& other) noexcept
      : id_(std::exchange(other.id_, SurfaceId::invalid())),
        bounds_(other.bounds_),
        layer_(other.layer_),
        flags_(other.flags_),
        buffers_{std::move(other.buffers_[0]), std::move(other.buffers_[1])},
        back_index_(other.back_index_),
        frame_sequence_(other.frame_sequence_),
        visible_(other.visible_),
        scroll_hint_(other.scroll_hint_),
        dirty_(other.dirty_) {}

  Surface& operator=(Surface&& other) noexcept {
    if (this != &other) {
      if (is_sensitive()) {
        scrub_sensitive_buffers();
      }
      id_ = std::exchange(other.id_, SurfaceId::invalid());
      bounds_ = other.bounds_;
      layer_ = other.layer_;
      flags_ = other.flags_;
      buffers_[0] = std::move(other.buffers_[0]);
      buffers_[1] = std::move(other.buffers_[1]);
      back_index_ = other.back_index_;
      frame_sequence_ = other.frame_sequence_;
      visible_ = other.visible_;
      scroll_hint_ = other.scroll_hint_;
      dirty_ = other.dirty_;
    }
    return *this;
  }

  ~Surface() noexcept {
    if (is_sensitive()) {
      scrub_sensitive_buffers();
    }
  }

  // Allocates a standalone SharedMemory-backed surface (useful for off-screen rendering & tests).
  [[nodiscard]] static foundation::Expected<Surface> allocate_shared(
      SurfaceId assigned_id, const SurfaceConfig& config = SurfaceConfig{}) noexcept {
    if (config.bounds().is_empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    auto first_res = SharedPixelBuffer::allocate(config.bounds().extent(), config.placement());
    if (!first_res.has_value()) {
      return foundation::unexpected(first_res.error());
    }
    SharedPixelBuffer second_buf{};
    if (config.flags().has(SurfaceFlag::DoubleBuffered)) {
      auto second_res = SharedPixelBuffer::allocate(config.bounds().extent(), config.placement());
      if (!second_res.has_value()) {
        return foundation::unexpected(second_res.error());
      }
      second_buf = std::move(second_res).value();
    }
    Surface out{assigned_id,   config.bounds(),             config.layer(),
                config.flags(), std::move(first_res).value(), std::move(second_buf)};
    out.damage_all();
    return out;
  }

  [[nodiscard]] bool is_valid() const noexcept {
    return id_.is_valid() && buffers_[0].is_valid();
  }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }

  [[nodiscard]] SurfaceId id() const noexcept { return id_; }
  [[nodiscard]] Rectangle bounds() const noexcept { return bounds_; }
  [[nodiscard]] Size extent() const noexcept { return bounds_.extent(); }
  [[nodiscard]] Rectangle local_bounds() const noexcept {
    return Rectangle{0, 0, bounds_.width, bounds_.height};
  }
  [[nodiscard]] SurfaceLayer layer() const noexcept { return layer_; }
  [[nodiscard]] SurfaceFlags flags() const noexcept { return flags_; }
  [[nodiscard]] bool is_double_buffered() const noexcept {
    return flags_.has(SurfaceFlag::DoubleBuffered) && buffers_[1].is_valid();
  }
  [[nodiscard]] bool is_sensitive() const noexcept {
    return flags_.has(SurfaceFlag::SensitiveContent);
  }
  [[nodiscard]] bool is_visible() const noexcept { return visible_; }
  void set_visible(bool visible_state) noexcept { visible_ = visible_state; }

  [[nodiscard]] std::uint64_t frame_sequence() const noexcept { return frame_sequence_; }

  [[nodiscard]] PixelBuffer back_buffer() noexcept {
    return buffers_[active_back_slot()].view();
  }

  [[nodiscard]] ConstPixelBuffer front_buffer() const noexcept {
    return buffers_[active_front_slot()].const_view();
  }

  [[nodiscard]] Painter begin_paint() noexcept { return Painter{back_buffer(), &dirty_}; }

  void damage(const Rectangle& local_rect) noexcept { dirty_.mark_dirty(local_rect); }
  void damage_all() noexcept { dirty_.mark_full_bounds(); }
  void clear_damage() noexcept { dirty_.clear(); }
  [[nodiscard]] bool has_damage() const noexcept { return !dirty_.empty(); }
  [[nodiscard]] const DirtyRegionBatch& dirty_regions() const noexcept { return dirty_; }

  [[nodiscard]] const HardwareVerticalScrollHint& hardware_vertical_scroll_hint() const noexcept {
    return scroll_hint_;
  }

  [[nodiscard]] foundation::Status set_hardware_vertical_scroll_hint(
      const HardwareVerticalScrollHint& hint) noexcept {
    if (!hint.is_valid_for_panel(bounds_.extent())) {
      return foundation::StatusCode::InvalidArgument;
    }
    scroll_hint_ = hint;
    return foundation::Status::ok();
  }

  // Swaps front/back buffers on presentation and copies only the presented dirty regions onto the
  // new back buffer so incremental partial updates stay coherent across frames (DESIGN_SYSTEM.md §8).
  void complete_present_flip(bool sync_dirty_to_next_back_buffer = true) noexcept {
    ++frame_sequence_;
    if (!is_double_buffered()) {
      dirty_.clear();
      return;
    }
    const std::uint8_t presented_slot = active_back_slot();
    back_index_ = static_cast<std::uint8_t>(presented_slot ^ 1U);
    if (sync_dirty_to_next_back_buffer && !dirty_.empty()) {
      PixelBuffer next_back = buffers_[back_index_].view();
      const ConstPixelBuffer presented_front = buffers_[presented_slot].const_view();
      for (const Rectangle& region : dirty_.regions()) {
        (void)next_back.blit(region.origin(), presented_front, region);
      }
    }
    dirty_.clear();
  }

  // Immediately wipes both front and back framebuffers (required on screen lock for Vault/TOTP/PIN).
  void scrub_sensitive_buffers() noexcept {
    buffers_[0].scrub_zero();
    buffers_[1].scrub_zero();
    dirty_.mark_full_bounds();
  }

 private:
  [[nodiscard]] std::uint8_t active_back_slot() const noexcept {
    return is_double_buffered() ? (back_index_ & 1U) : 0U;
  }

  [[nodiscard]] std::uint8_t active_front_slot() const noexcept {
    return is_double_buffered() ? static_cast<std::uint8_t>((back_index_ ^ 1U) & 1U) : 0U;
  }

  SurfaceId id_{};
  Rectangle bounds_{Rectangle::full_tdeck_screen()};
  SurfaceLayer layer_{SurfaceLayer::Application};
  SurfaceFlags flags_{};
  SharedPixelBuffer buffers_[2]{};
  std::uint8_t back_index_{0U};
  std::uint64_t frame_sequence_{0U};
  bool visible_{true};
  HardwareVerticalScrollHint scroll_hint_{};
  DirtyRegionBatch dirty_{};
};

}  // namespace gbx::api::graphics
