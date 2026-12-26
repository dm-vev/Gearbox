/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   DisplayCompositorService.hpp
 *
 * World1 display compositor daemon managing client surfaces, dirty-region
 * coalescing, status bar/toast overlays, and RGB565 frame submission.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Fixed surface table; compositing operates without heap churn.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/DirtyRegionBatch.hpp"
#include "gbx/Api/Graphics/DisplaySession.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/PixelBuffer.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/Surface.hpp"
#include "gbx/Api/Input/InputMethodEngine.hpp"
#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardLayout.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/RpcServer.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Api/UserInterface/StatusBarModel.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/ToastOverlay.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::environment::display_compositor {

enum class PanelPowerState : std::uint8_t {
  PoweredActive = 0U,
  DimmedIdle = 1U,
  BlankedSleep = 2U,
};

struct RegisteredSurfaceEntry {
  api::graphics::SurfaceId surface_id{};
  api::system::ProcessId owner_process_id{};
  api::graphics::SurfaceLayer z_layer{api::graphics::SurfaceLayer::Application};
  api::graphics::Rectangle screen_bounds{api::graphics::Rectangle::full_tdeck_screen()};
  api::graphics::SurfaceFlags flags{};
  std::uint32_t stacking_generation{0U};
  bool visible{true};
};

struct CompositorTelemetry {
  std::uint64_t frames_committed{0ULL};
  std::uint64_t partial_dma_windows_pushed{0ULL};
  std::uint64_t total_pixels_transferred{0ULL};
  std::uint32_t active_surface_count{0U};
  std::uint16_t backlight_permille{650U};
  PanelPowerState panel_state{PanelPowerState::PoweredActive};
  bool screen_locked{false};
};

class DisplayCompositorConfig {
 public:
  constexpr DisplayCompositorConfig() noexcept = default;

  constexpr DisplayCompositorConfig& with_panel_resolution(
      api::graphics::Size resolution) noexcept {
    panel_resolution_ = resolution;
    return *this;
  }

  constexpr DisplayCompositorConfig& with_initial_backlight_permille(
      std::uint16_t permille) noexcept {
    initial_backlight_permille_ = (permille <= 1000U) ? permille : 1000U;
    return *this;
  }

  constexpr DisplayCompositorConfig& with_initial_theme(
      api::user_interface::ThemeVariant variant) noexcept {
    initial_theme_ = variant;
    return *this;
  }

  constexpr DisplayCompositorConfig& with_dirty_merge_allowance_px(
      std::uint32_t allowance_px) noexcept {
    merge_allowance_px_ = allowance_px;
    return *this;
  }

  [[nodiscard]] constexpr api::graphics::Size panel_resolution() const noexcept {
    return panel_resolution_;
  }
  [[nodiscard]] constexpr std::uint16_t initial_backlight_permille() const noexcept {
    return initial_backlight_permille_;
  }
  [[nodiscard]] constexpr api::user_interface::ThemeVariant initial_theme() const noexcept {
    return initial_theme_;
  }
  [[nodiscard]] constexpr std::uint32_t dirty_merge_allowance_px() const noexcept {
    return merge_allowance_px_;
  }

 private:
  api::graphics::Size panel_resolution_{api::graphics::kTDeckDisplaySize};
  std::uint16_t initial_backlight_permille_{650U};
  api::user_interface::ThemeVariant initial_theme_{
      api::user_interface::ThemeVariant::NightObsidianAmber};
  std::uint32_t merge_allowance_px_{api::graphics::DirtyRegionBatch::kDefaultMergeAreaAllowancePx};
};

// World1 320x240 RGB565 Z-layer surface compositor daemon:
//   - Manages up to 16 client `api::graphics::Surface` layers ordered by `(SurfaceLayer, generation)`
//   - Coalesces client + chrome dirty rectangles via `api::graphics::DirtyRegionBatch`
//   - Renders the persistent 18px `StatusBarModel` (`0, 0, 320, 18`) and non-focus-stealing
//     `ToastOverlay` banners (`0, 204, 320, 18`)
//   - Enforces `SurfaceFlag::SensitiveContent` scrubbing on lock and redaction on screenshot capture
//   - Never schedules continuous idle redraws when `!has_pending_damage()`
class DisplayCompositorService {
 public:
  static constexpr std::size_t kMaxSurfaces = 16U;
  static constexpr std::string_view kServiceName = "gbx.env.display_compositor";

  explicit DisplayCompositorService(
      const DisplayCompositorConfig& config = DisplayCompositorConfig{}) noexcept
      : config_(config),
        event_loop_(frame_pool_),
        theme_(api::user_interface::ThemeTokens::for_variant(config.initial_theme())),
        accumulated_damage_(
            api::graphics::Rectangle{0, 0, config.panel_resolution().width,
                                     config.panel_resolution().height},
            config.dirty_merge_allowance_px()),
        backlight_permille_(config.initial_backlight_permille()) {
    relayout_system_chrome();
    accumulated_damage_.mark_full_bounds();
  }

  DisplayCompositorService(const DisplayCompositorService&) = delete;
  DisplayCompositorService& operator=(const DisplayCompositorService&) = delete;
  ~DisplayCompositorService() noexcept = default;

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] api::user_interface::StatusBarModel& status_bar() noexcept { return status_bar_; }
  [[nodiscard]] const api::user_interface::StatusBarModel& status_bar() const noexcept {
    return status_bar_;
  }
  [[nodiscard]] api::user_interface::ToastOverlay& toast_overlay() noexcept {
    return toast_overlay_;
  }
  [[nodiscard]] const api::user_interface::ThemeTokens& active_theme() const noexcept {
    return theme_;
  }
  [[nodiscard]] const api::graphics::HardwareVerticalScrollHint&
  active_hardware_vertical_scroll_hint() const noexcept {
    return active_hw_scroll_hint_;
  }

  // Allocates and registers a double-buffered `Surface` owned by `owner_pid`.
  [[nodiscard]] foundation::Expected<api::graphics::SurfaceId> create_client_surface(
      api::system::ProcessId owner_pid,
      const api::graphics::SurfaceConfig& surface_cfg) noexcept {
    SurfaceSlot* free_slot = nullptr;
    for (auto& slot : surfaces_) {
      if (!slot.occupied) {
        free_slot = &slot;
        break;
      }
    }
    if (free_slot == nullptr) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
    }

    const api::graphics::SurfaceId assigned_id{next_surface_id_++};
    auto allocated = api::graphics::Surface::allocate_shared(assigned_id, surface_cfg);
    if (!allocated.has_value()) {
      return foundation::unexpected(allocated.error());
    }

    free_slot->occupied = true;
    free_slot->surface = std::move(allocated).value();
    free_slot->meta = RegisteredSurfaceEntry{
        assigned_id,
        owner_pid,
        surface_cfg.layer(),
        surface_cfg.bounds(),
        surface_cfg.flags(),
        ++stacking_clock_,
        true,
    };
    accumulated_damage_.mark_dirty(surface_cfg.bounds());
    return assigned_id;
  }

  [[nodiscard]] foundation::Status destroy_client_surface(
      api::graphics::SurfaceId surface_id) noexcept {
    SurfaceSlot* slot = find_slot_mut(surface_id);
    if (slot == nullptr) {
      return foundation::StatusCode::NotFound;
    }
    const api::graphics::Rectangle damaged_bounds = slot->meta.screen_bounds;
    if (slot->surface.is_sensitive()) {
      slot->surface.scrub_sensitive_buffers();
    }
    slot->surface = api::graphics::Surface{};
    slot->meta = RegisteredSurfaceEntry{};
    slot->occupied = false;
    accumulated_damage_.mark_dirty(damaged_bounds);
    return foundation::Status::ok();
  }

  // Reaps all surfaces owned by an exited or faulted World1 process, scrubbing sensitive buffers.
  std::size_t reap_surfaces_for_process(api::system::ProcessId exited_pid) noexcept {
    std::size_t reaped = 0U;
    for (auto& slot : surfaces_) {
      if (slot.occupied && slot.meta.owner_process_id == exited_pid) {
        const api::graphics::Rectangle damaged_bounds = slot.meta.screen_bounds;
        if (slot.surface.is_sensitive()) {
          slot.surface.scrub_sensitive_buffers();
        }
        slot.surface = api::graphics::Surface{};
        slot.meta = RegisteredSurfaceEntry{};
        slot.occupied = false;
        accumulated_damage_.mark_dirty(damaged_bounds);
        ++reaped;
      }
    }
    return reaped;
  }

  // Applies a validated ST7789 hardware vertical scroll (`VSCRDEF` / `VSCRSADD`) hint on a surface.
  [[nodiscard]] foundation::Status set_surface_hardware_vertical_scroll_hint(
      api::graphics::SurfaceId surface_id,
      const api::graphics::HardwareVerticalScrollHint& hint) noexcept {
    SurfaceSlot* slot = find_slot_mut(surface_id);
    if (slot == nullptr) {
      return foundation::StatusCode::NotFound;
    }
    if (!hint.is_valid_for_panel(config_.panel_resolution())) {
      return foundation::StatusCode::InvalidArgument;
    }
    const foundation::Status st = slot->surface.set_hardware_vertical_scroll_hint(hint);
    if (!st.is_ok()) {
      return st;
    }
    accumulated_damage_.mark_dirty(slot->meta.screen_bounds);
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status raise_surface(api::graphics::SurfaceId surface_id) noexcept {
    SurfaceSlot* slot = find_slot_mut(surface_id);
    if (slot == nullptr) {
      return foundation::StatusCode::NotFound;
    }
    slot->meta.stacking_generation = ++stacking_clock_;
    slot->meta.visible = true;
    slot->surface.set_visible(true);
    accumulated_damage_.mark_dirty(slot->meta.screen_bounds);
    return foundation::Status::ok();
  }

  void update_status_bar(const api::user_interface::StatusBarSnapshot& next_snapshot) noexcept {
    status_bar_.update_snapshot(next_snapshot);
    if (status_bar_.is_dirty()) {
      accumulated_damage_.mark_dirty(status_bar_.pending_dirty_rect());
    }
  }

  // Synchronizes live IME modifier and EN/RU layout pills into the persistent system StatusBar.
  void sync_ime_indicator(api::input::KeyboardLayoutId active_layout,
                          api::input::KeyModifiers effective_modifiers) noexcept {
    status_bar_.set_keyboard_indicator(active_layout, effective_modifiers);
    if (status_bar_.is_dirty()) {
      accumulated_damage_.mark_dirty(status_bar_.pending_dirty_rect());
    }
  }

  void sync_ime_state(const api::input::InputMethodStateNotification& ime_state) noexcept {
    sync_ime_indicator(ime_state.active_layout, ime_state.effective_modifiers);
  }

  void post_system_toast(api::user_interface::ToastPriority priority,
                         std::string_view text_utf8,
                         foundation::MonotonicTime now,
                         std::uint32_t coalesce_key = 0U) noexcept {
    toast_overlay_.post_toast(priority, text_utf8, now, coalesce_key);
    accumulated_damage_.mark_dirty(toast_overlay_.bounds());
  }

  void set_theme_variant(api::user_interface::ThemeVariant variant) noexcept {
    theme_ = api::user_interface::ThemeTokens::for_variant(variant);
    relayout_system_chrome();
    accumulated_damage_.mark_full_bounds();
  }

  // Enforces immediate zero-scrubbing of sensitive PIN / TOTP / Vault framebuffers on lock.
  void set_screen_locked(bool locked) noexcept {
    if (screen_locked_ == locked) {
      return;
    }
    screen_locked_ = locked;
    toast_overlay_.set_screen_locked(locked);
    if (locked) {
      for (auto& slot : surfaces_) {
        if (slot.occupied && slot.surface.is_sensitive()) {
          slot.surface.scrub_sensitive_buffers();
        }
      }
    }
    accumulated_damage_.mark_full_bounds();
  }

  [[nodiscard]] foundation::Status set_backlight_permille(std::uint16_t permille) noexcept {
    if (permille > api::graphics::DisplaySession::kMaxBacklightPermille) {
      return foundation::StatusCode::OutOfRange;
    }
    backlight_permille_ = permille;
    return foundation::Status::ok();
  }

  void set_panel_power_state(PanelPowerState target_state) noexcept {
    panel_state_ = target_state;
    if (panel_state_ == PanelPowerState::PoweredActive) {
      accumulated_damage_.mark_full_bounds();
    }
  }

  // Coalesces dirty regions from a client surface flip into the frame's partial DMA batch.
  [[nodiscard]] foundation::Status submit_surface_damage(
      api::graphics::SurfaceId surface_id,
      const api::graphics::DirtyRegionBatch& client_damage) noexcept {
    SurfaceSlot* slot = find_slot_mut(surface_id);
    if (slot == nullptr) {
      return foundation::StatusCode::NotFound;
    }
    for (const api::graphics::Rectangle& local_rect : client_damage.regions()) {
      const api::graphics::Rectangle screen_rect =
          local_rect.translated(slot->meta.screen_bounds.x, slot->meta.screen_bounds.y);
      accumulated_damage_.mark_dirty(screen_rect);
    }
    slot->surface.complete_present_flip(true);
    return foundation::Status::ok();
  }

  [[nodiscard]] bool has_pending_damage() const noexcept { return !accumulated_damage_.empty(); }

  // Composites ONLY the coalesced `DirtyRegionBatch` rectangles in ascending Z-layer order into
  // `scanout_target` (or masks out `SensitiveContent` surfaces when `redact_sensitive` is true
  // for `capture_screenshot`), returning a `PresentReceipt` with exact DMA transfer metrics.
  [[nodiscard]] foundation::Expected<api::graphics::PresentReceipt> composite_dirty_into(
      api::graphics::PixelBuffer scanout_target,
      foundation::MonotonicTime now,
      bool redact_sensitive = false) noexcept {
    if (scanout_target.empty() ||
        scanout_target.extent() != config_.panel_resolution()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }

    if (toast_overlay_.expire_due(now)) {
      accumulated_damage_.mark_dirty(toast_overlay_.bounds());
    }
    if (status_bar_.is_dirty()) {
      accumulated_damage_.mark_dirty(status_bar_.pending_dirty_rect());
    }

    api::graphics::PresentReceipt receipt{};
    receipt.presented_at = now;
    if (accumulated_damage_.empty() || panel_state_ == PanelPowerState::BlankedSleep) {
      receipt.frame_sequence = telemetry_.frames_committed;
      return receipt;
    }

    std::array<const SurfaceSlot*, kMaxSurfaces> sorted_layers{};
    const std::size_t visible_count = collect_z_ordered_surfaces(sorted_layers);

    // Resolve ST7789 hardware vertical scroll hint from the topmost visible workspace surface
    // (disabled whenever the screen is locked).
    active_hw_scroll_hint_ = api::graphics::HardwareVerticalScrollHint{};
    if (!screen_locked_) {
      for (std::size_t rev = visible_count; rev > 0U; --rev) {
        const SurfaceSlot& cand = *sorted_layers[rev - 1U];
        if (cand.meta.z_layer >= api::graphics::SurfaceLayer::StatusBar) {
          continue;
        }
        const auto& hint = cand.surface.hardware_vertical_scroll_hint();
        if (cand.meta.flags.has(api::graphics::SurfaceFlag::HardwareVerticalScroll) &&
            hint.enabled && hint.is_valid_for_panel(config_.panel_resolution())) {
          active_hw_scroll_hint_ = hint;
          break;
        }
      }
    }

    auto blit_layer_slot = [&](const SurfaceSlot& layer_slot,
                               const api::graphics::Rectangle& dirty_rect,
                               api::graphics::Painter& target_painter) noexcept {
      const api::graphics::Rectangle overlap =
          dirty_rect.intersection(layer_slot.meta.screen_bounds);
      if (overlap.is_empty()) {
        return;
      }
      if (redact_sensitive && layer_slot.surface.is_sensitive()) {
        target_painter.fill_rect(overlap, api::graphics::colors::kBlack);
        return;
      }
      const auto& scroll_hint = layer_slot.surface.hardware_vertical_scroll_hint();
      const bool apply_hw_vscroll =
          layer_slot.meta.flags.has(api::graphics::SurfaceFlag::HardwareVerticalScroll) &&
          scroll_hint.enabled && scroll_hint.scroll_offset_px > 0U &&
          scroll_hint.is_valid_for_panel(layer_slot.meta.screen_bounds.extent());
      if (apply_hw_vscroll) {
        blit_with_vertical_scroll_hint(scanout_target, layer_slot, overlap, scroll_hint);
        return;
      }
      const api::graphics::Rectangle local_src = overlap.translated(
          static_cast<std::int16_t>(-layer_slot.meta.screen_bounds.x),
          static_cast<std::int16_t>(-layer_slot.meta.screen_bounds.y));
      (void)scanout_target.blit(overlap.origin(), layer_slot.surface.front_buffer(), local_src);
    };

    api::graphics::Painter painter{scanout_target, nullptr};
    for (const api::graphics::Rectangle& dirty_rect : accumulated_damage_.regions()) {
      api::graphics::Painter::ScopedClip clip{painter, dirty_rect};
      if (!clip.is_visible()) {
        continue;
      }
      painter.fill_rect(dirty_rect, theme_.colors.surface);

      if (!screen_locked_) {
        // 1. Workspace layers strictly below StatusBar (`Background`, `Application`, `SplitPane`).
        for (std::size_t idx = 0U; idx < visible_count; ++idx) {
          const SurfaceSlot& layer_slot = *sorted_layers[idx];
          if (layer_slot.meta.z_layer < api::graphics::SurfaceLayer::StatusBar) {
            blit_layer_slot(layer_slot, dirty_rect, painter);
          }
        }
      }

      // 2. Persistent system StatusBar chrome (`SurfaceLayer::StatusBar` tier).
      if (status_bar_.bounds().intersects(dirty_rect)) {
        status_bar_.paint(painter, theme_);
      }

      if (!screen_locked_) {
        // 3. Overlays above StatusBar and below LockScreen (`StatusBar` .. `NotificationToast`).
        for (std::size_t idx = 0U; idx < visible_count; ++idx) {
          const SurfaceSlot& layer_slot = *sorted_layers[idx];
          if (layer_slot.meta.z_layer >= api::graphics::SurfaceLayer::StatusBar &&
              layer_slot.meta.z_layer < api::graphics::SurfaceLayer::LockScreen) {
            blit_layer_slot(layer_slot, dirty_rect, painter);
          }
        }
        // 4. Non-focus-stealing system ToastOverlay (`NotificationToast` tier).
        if (toast_overlay_.has_active_toast() && toast_overlay_.bounds().intersects(dirty_rect)) {
          toast_overlay_.paint(painter, theme_);
        }
      }

      // 5. `SurfaceLayer::LockScreen` ALWAYS renders strictly on top above StatusBar/Toasts and
      //    completely occludes underlying workspace content when locked.
      for (std::size_t idx = 0U; idx < visible_count; ++idx) {
        const SurfaceSlot& layer_slot = *sorted_layers[idx];
        if (layer_slot.meta.z_layer == api::graphics::SurfaceLayer::LockScreen) {
          blit_layer_slot(layer_slot, dirty_rect, painter);
        }
      }

      ++receipt.dirty_region_count;
      receipt.transferred_pixels += dirty_rect.area();
      ++receipt.spi_dma_transactions;
    }

    status_bar_.clear_dirty();
    toast_overlay_.clear_dirty();
    if (!redact_sensitive) {
      accumulated_damage_.clear();
      ++telemetry_.frames_committed;
      telemetry_.partial_dma_windows_pushed += receipt.dirty_region_count;
      telemetry_.total_pixels_transferred += receipt.transferred_pixels;
    }
    receipt.frame_sequence = telemetry_.frames_committed;
    return receipt;
  }

  // Commits accumulated dirty regions to the hardware ST7789 scanout driver via SPI DMA.
  [[nodiscard]] foundation::Expected<api::graphics::PresentReceipt> commit_pending_dma_frame(
      foundation::MonotonicTime now) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<api::graphics::PresentReceipt>>
  async_commit_pending_dma_frame(foundation::MonotonicTime now) noexcept {
    co_await event_loop_.schedule();
    co_return commit_pending_dma_frame(now);
  }

  [[nodiscard]] CompositorTelemetry telemetry() const noexcept {
    CompositorTelemetry snap = telemetry_;
    std::uint32_t live = 0U;
    for (const auto& slot : surfaces_) {
      if (slot.occupied) {
        ++live;
      }
    }
    snap.active_surface_count = live;
    snap.backlight_permille = backlight_permille_;
    snap.panel_state = panel_state_;
    snap.screen_locked = screen_locked_;
    return snap;
  }

  [[nodiscard]] coroutines::Task<foundation::Status> run_service_loop(
      api::ipc::ServiceDirectory& directory,
      api::ipc::EventBusClient& event_bus) noexcept;

 private:
  struct SurfaceSlot {
    bool occupied{false};
    RegisteredSurfaceEntry meta{};
    api::graphics::Surface surface{};
  };

  void relayout_system_chrome() noexcept {
    const std::uint16_t panel_w = config_.panel_resolution().width;
    const std::uint16_t panel_h = config_.panel_resolution().height;
    const api::user_interface::ChromeGeometryTokens& geom = theme_.geometry;

    status_bar_.layout(api::graphics::Rectangle{0, 0, panel_w, geom.status_bar_height_px}, theme_);

    const std::uint16_t bottom_reserved =
        static_cast<std::uint16_t>(geom.soft_key_bar_height_px + geom.toast_banner_height_px);
    const std::int16_t toast_y =
        (panel_h >= bottom_reserved) ? static_cast<std::int16_t>(panel_h - bottom_reserved) : 0;
    toast_overlay_.layout(
        api::graphics::Rectangle{0, toast_y, panel_w, geom.toast_banner_height_px}, theme_);
  }

  // Emulates ST7789 circular vertical scroll (`VSCRDEF` / `VSCRSADD`) across `[top_fixed,
  // top_fixed + scroll_zone)` during software/host scanout composition.
  static void blit_with_vertical_scroll_hint(
      api::graphics::PixelBuffer& dst,
      const SurfaceSlot& layer_slot,
      const api::graphics::Rectangle& overlap,
      const api::graphics::HardwareVerticalScrollHint& hint) noexcept {
    const api::graphics::ConstPixelBuffer src = layer_slot.surface.front_buffer();
    const std::int16_t surf_x = layer_slot.meta.screen_bounds.x;
    const std::int16_t surf_y = layer_slot.meta.screen_bounds.y;
    const std::uint16_t zone_top = hint.top_fixed_rows_px;
    const std::uint16_t zone_h = hint.scroll_zone_rows_px;
    const std::uint16_t zone_bottom = static_cast<std::uint16_t>(zone_top + zone_h);
    const std::int16_t local_x = static_cast<std::int16_t>(overlap.x - surf_x);

    for (std::uint16_t row = 0U; row < overlap.height; ++row) {
      const std::int16_t screen_y = static_cast<std::int16_t>(overlap.y + static_cast<std::int16_t>(row));
      const auto local_y = static_cast<std::uint16_t>(screen_y - surf_y);
      std::uint16_t src_row_y = local_y;
      if (local_y >= zone_top && local_y < zone_bottom) {
        const std::uint16_t rel = static_cast<std::uint16_t>(local_y - zone_top);
        src_row_y = static_cast<std::uint16_t>(zone_top + ((rel + hint.scroll_offset_px) % zone_h));
      }
      (void)dst.blit(api::graphics::Point{overlap.x, screen_y}, src,
                     api::graphics::Rectangle{local_x, static_cast<std::int16_t>(src_row_y),
                                              overlap.width, 1U});
    }
  }

  [[nodiscard]] SurfaceSlot* find_slot_mut(api::graphics::SurfaceId target_id) noexcept {
    for (auto& slot : surfaces_) {
      if (slot.occupied && slot.meta.surface_id == target_id) {
        return &slot;
      }
    }
    return nullptr;
  }

  [[nodiscard]] std::size_t collect_z_ordered_surfaces(
      std::span<const SurfaceSlot*, kMaxSurfaces> out_sorted) const noexcept {
    std::size_t count = 0U;
    for (const auto& slot : surfaces_) {
      if (slot.occupied && slot.meta.visible && slot.surface.is_valid()) {
        out_sorted[count++] = &slot;
      }
    }
    for (std::size_t i = 1U; i < count; ++i) {
      const SurfaceSlot* key = out_sorted[i];
      std::size_t j = i;
      while (j > 0U && precedes_in_z_order(*key, *out_sorted[j - 1U])) {
        out_sorted[j] = out_sorted[j - 1U];
        --j;
      }
      out_sorted[j] = key;
    }
    return count;
  }

  [[nodiscard]] static constexpr bool precedes_in_z_order(const SurfaceSlot& lhs,
                                                          const SurfaceSlot& rhs) noexcept {
    if (lhs.meta.z_layer != rhs.meta.z_layer) {
      return static_cast<std::uint8_t>(lhs.meta.z_layer) <
             static_cast<std::uint8_t>(rhs.meta.z_layer);
    }
    return lhs.meta.stacking_generation < rhs.meta.stacking_generation;
  }

  DisplayCompositorConfig config_{};
  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  api::user_interface::ThemeTokens theme_{};
  api::user_interface::StatusBarModel status_bar_{};
  api::user_interface::ToastOverlay toast_overlay_{};
  api::graphics::DirtyRegionBatch accumulated_damage_{};

  std::array<SurfaceSlot, kMaxSurfaces> surfaces_{};
  std::uint32_t next_surface_id_{1U};
  std::uint32_t stacking_clock_{0U};
  std::uint16_t backlight_permille_{650U};
  PanelPowerState panel_state_{PanelPowerState::PoweredActive};
  api::graphics::HardwareVerticalScrollHint active_hw_scroll_hint_{};
  bool screen_locked_{false};
  CompositorTelemetry telemetry_{};
};

}  // namespace gbx::environment::display_compositor
