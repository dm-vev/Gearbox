/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   DisplaySession.hpp
 *
 * RAII-style display commit session wrapping framebuffer locks and dirty flush.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Graphics/PixelBuffer.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/Surface.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/Event.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::graphics {

struct DisplayPanelInfo {
  Size resolution{kTDeckDisplaySize};
  std::uint32_t refresh_millihertz{60000U};
  std::uint16_t backlight_permille{650U};
  bool panel_powered_on{true};
  bool hardware_scroll_supported{true};
};

struct PresentReceipt {
  std::uint64_t frame_sequence{0U};
  std::uint32_t dirty_region_count{0U};
  std::uint32_t transferred_pixels{0U};
  std::uint32_t spi_dma_transactions{0U};
  foundation::MonotonicTime presented_at{};
};

class DisplaySessionConfig {
 public:
  constexpr DisplaySessionConfig() noexcept = default;

  DisplaySessionConfig& with_client_name(std::string_view app_name) noexcept {
    (void)client_name_.assign(app_name);
    return *this;
  }

  constexpr DisplaySessionConfig& with_connect_timeout(foundation::Duration timeout) noexcept {
    connect_timeout_ = timeout;
    return *this;
  }

  [[nodiscard]] std::string_view client_name() const noexcept { return client_name_.view(); }
  [[nodiscard]] constexpr foundation::Duration connect_timeout() const noexcept {
    return connect_timeout_;
  }

 private:
  foundation::StaticString<31U> client_name_{};
  foundation::Duration connect_timeout_{foundation::Duration::from_milliseconds(1000)};
};

// Move-only RAII client session to the Environment Display Compositor (`fb_commit(rect)` over
// zero-copy `system::SharedMemory` framebuffers). Never wakes or repaints in idle rest
// (DESIGN_SYSTEM.md §8: "Не запускать непрерывную перерисовку в покое").
class DisplaySession {
 public:
  static constexpr std::uint16_t kMaxBacklightPermille = 1000U;

  DisplaySession() noexcept = default;

  DisplaySession(system::DescriptorHandle ipc_channel, system::Event vsync_signal,
                 DisplayPanelInfo initial_panel_info) noexcept
      : channel_(std::move(ipc_channel)),
        vsync_event_(std::move(vsync_signal)),
        panel_info_(initial_panel_info) {}

  DisplaySession(const DisplaySession&) = delete;
  DisplaySession& operator=(const DisplaySession&) = delete;
  DisplaySession(DisplaySession&&) noexcept = default;
  DisplaySession& operator=(DisplaySession&&) noexcept = default;
  ~DisplaySession() noexcept = default;

  // Synchronous and C++20 coroutine connection factories to the system display compositor.
  [[nodiscard]] static foundation::Expected<DisplaySession> connect(
      const DisplaySessionConfig& config = DisplaySessionConfig{}) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<DisplaySession>> async_connect(
      const DisplaySessionConfig& config = DisplaySessionConfig{},
      coroutines::IAsyncExecutor* executor = nullptr) noexcept;

  [[nodiscard]] bool is_connected() const noexcept { return channel_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }

  [[nodiscard]] system::BorrowedHandle channel_handle() const noexcept { return channel_.borrow(); }
  [[nodiscard]] system::BorrowedHandle vsync_handle() const noexcept {
    return vsync_event_.handle();
  }
  [[nodiscard]] const DisplayPanelInfo& panel_info() const noexcept { return panel_info_; }

  // Allocates a double-buffered `system::SharedMemory` window surface registered with the compositor.
  [[nodiscard]] foundation::Expected<Surface> create_surface(
      const SurfaceConfig& config = SurfaceConfig{}) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<Surface>> async_create_surface(
      const SurfaceConfig& config = SurfaceConfig{},
      coroutines::IAsyncExecutor* executor = nullptr) noexcept;

  [[nodiscard]] foundation::Status destroy_surface(SurfaceId surface_id) noexcept;

  [[nodiscard]] foundation::Status set_surface_visibility(SurfaceId surface_id,
                                                          bool visible) noexcept;

  [[nodiscard]] foundation::Status raise_surface(SurfaceId surface_id) noexcept;

  // Commits accumulated `surface.dirty_regions()` to the ST7789 SPI DMA queue (`fb_commit(rect)`).
  // No-ops cleanly with zero SPI transactions when `!surface.has_damage()`.
  [[nodiscard]] foundation::Expected<PresentReceipt> present(Surface& surface) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<PresentReceipt>> async_present(
      Surface& surface,
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) noexcept;

  // Waits for the next panel refresh / SPI frame-complete signal without busy-polling.
  [[nodiscard]] foundation::Status wait_vsync(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!vsync_event_.is_valid()) {
      return foundation::StatusCode::InvalidState;
    }
    return vsync_event_.wait(deadline);
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_wait_vsync(
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept {
    return vsync_event_.async_wait(deadline, executor);
  }

  // Adjusts IPS TFT backlight brightness in permille `[0, 1000]` (independent of Day/Night theme
  // per DESIGN_SYSTEM.md §3).
  [[nodiscard]] foundation::Status set_backlight_permille(std::uint16_t permille) noexcept;

  [[nodiscard]] foundation::Expected<std::uint16_t> query_backlight_permille() const noexcept;

  // Captures the composited 320x240 RGB565 frame into `destination` for host UI testing & QA.
  // Surfaces tagged `SurfaceFlag::SensitiveContent` (PIN / TOTP / Vault) are masked out by policy.
  [[nodiscard]] foundation::Status capture_screenshot(PixelBuffer destination) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_capture_screenshot(
      PixelBuffer destination,
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept;

 private:
  system::DescriptorHandle channel_{};
  system::Event vsync_event_{};
  DisplayPanelInfo panel_info_{};
};

}  // namespace gbx::api::graphics
