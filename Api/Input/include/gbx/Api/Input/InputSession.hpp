/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   InputSession.hpp
 *
 * Layer 2 keyboard, trackball, touch, hotkey, and IME input API header for input session.
 * Primary types: InputFocusNotification, LayoutChangedNotification, InputSessionConfig, InputSession.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Input/InputMethodEngine.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/KeyboardLayout.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Variant.hpp"

namespace gbx::api::input {

struct InputFocusNotification {
  bool focused{false};
  bool screen_locked{false};
  foundation::MonotonicTime timestamp{};
};

struct LayoutChangedNotification {
  KeyboardLayoutId active_layout{KeyboardLayoutId::EnglishQwerty};
  KeyboardLayoutId preferred_russian_layout{KeyboardLayoutId::RussianJcuken};
  foundation::MonotonicTime timestamp{};
};

// Unified typed event variant delivered to World1 applications over `InputSession`.
using InputEvent =
    foundation::Variant<KeyboardEvent, TrackballEvent, TouchEvent, InputFocusNotification,
                        LayoutChangedNotification, InputMethodStateNotification>;

class InputSessionConfig {
 public:
  constexpr InputSessionConfig() noexcept = default;

  InputSessionConfig& with_client_name(std::string_view app_name) noexcept {
    (void)client_name_.assign(app_name);
    return *this;
  }

  constexpr InputSessionConfig& with_touch_events(bool receive_touch = true) noexcept {
    receive_touch_ = receive_touch;
    return *this;
  }

  constexpr InputSessionConfig& with_raw_terminal_mode(bool raw_mode = true) noexcept {
    raw_terminal_mode_ = raw_mode;
    return *this;
  }

  [[nodiscard]] std::string_view client_name() const noexcept { return client_name_.view(); }
  [[nodiscard]] constexpr bool receive_touch() const noexcept { return receive_touch_; }
  [[nodiscard]] constexpr bool raw_terminal_mode() const noexcept { return raw_terminal_mode_; }

 private:
  foundation::StaticString<31U> client_name_{};
  bool receive_touch_{true};
  bool raw_terminal_mode_{false};
};

// Move-only RAII application input stream delivering hardware keyboard, optical trackball, and
// GT911 capacitive touch events, plus keyboard layout switching and keypad backlight control.
class InputSession {
 public:
  static constexpr std::uint16_t kMaxBacklightPermille = 1000U;

  InputSession() noexcept = default;

  InputSession(system::DescriptorHandle ipc_channel,
               KeyboardLayoutId initial_layout = KeyboardLayoutId::EnglishQwerty,
               KeyboardLayoutId russian_layout = KeyboardLayoutId::RussianJcuken) noexcept
      : channel_(std::move(ipc_channel)), ime_(initial_layout, russian_layout) {}

  InputSession(const InputSession&) = delete;
  InputSession& operator=(const InputSession&) = delete;
  InputSession(InputSession&&) noexcept = default;
  InputSession& operator=(InputSession&&) noexcept = default;
  ~InputSession() noexcept = default;

  [[nodiscard]] static foundation::Expected<InputSession> connect(
      const InputSessionConfig& config = InputSessionConfig{}) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<InputSession>> async_connect(
      const InputSessionConfig& config = InputSessionConfig{},
      coroutines::IAsyncExecutor* executor = nullptr) noexcept;

  [[nodiscard]] bool is_connected() const noexcept { return channel_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle channel_handle() const noexcept { return channel_.borrow(); }

  // Non-blocking poll returning `kNullOpt` immediately when the input ring is empty.
  [[nodiscard]] foundation::Expected<foundation::Optional<InputEvent>> poll_event() noexcept;

  // Blocking wait with optional deadline.
  [[nodiscard]] foundation::Expected<InputEvent> wait_next_event(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Tickless C++20 coroutine awaiter resuming when a keyboard, trackball, or touch event arrives.
  [[nodiscard]] coroutines::Task<foundation::Expected<InputEvent>> async_next_event(
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) noexcept;

  [[nodiscard]] KeyboardLayoutId active_layout() const noexcept { return ime_.active_layout(); }

  [[nodiscard]] foundation::Status set_active_layout(KeyboardLayoutId layout_id) noexcept;

  [[nodiscard]] KeyboardLayoutId preferred_russian_layout() const noexcept {
    return ime_.preferred_russian_layout();
  }

  [[nodiscard]] foundation::Status set_preferred_russian_layout(
      KeyboardLayoutId russian_layout) noexcept;

  // Controls the T-Deck physical QWERTY keypad backlight LED PWM in `[0, 1000]` permille.
  [[nodiscard]] foundation::Status set_keyboard_backlight_permille(std::uint16_t permille) noexcept;

  [[nodiscard]] foundation::Expected<std::uint16_t> query_keyboard_backlight_permille()
      const noexcept;

  [[nodiscard]] InputMethodEngine& input_method() noexcept { return ime_; }
  [[nodiscard]] const InputMethodEngine& input_method() const noexcept { return ime_; }

 private:
  system::DescriptorHandle channel_{};
  InputMethodEngine ime_{};
};

}  // namespace gbx::api::input
