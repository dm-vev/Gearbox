/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   TrackballEvent.hpp
 *
 * Layer 2 keyboard, trackball, touch, hotkey, and IME input API header for trackball event.
 * Primary types: FocusDirection, TrackballClickAction, TrackballEvent, TrackballBallistics.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>

#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::input {

enum class FocusDirection : std::uint8_t {
  None = 0U,
  Up = 1U,
  Down = 2U,
  Left = 3U,
  Right = 4U,
  Activate = 5U,
};

enum class TrackballClickAction : std::uint8_t {
  None = 0U,
  Press = 1U,
  Release = 2U,
};

// 4-way optical trackball movement & push-click event for the LilyGO T-Deck Plus.
// Carries both raw pulse counts (`delta_x`, `delta_y`) and velocity-curved steps
// (`accelerated_steps_x`, `accelerated_steps_y`) for instant precision navigation or fast scrolling.
struct TrackballEvent {
  std::int8_t delta_x{0};
  std::int8_t delta_y{0};
  std::int16_t accelerated_steps_x{0};
  std::int16_t accelerated_steps_y{0};
  TrackballClickAction click_action{TrackballClickAction::None};
  KeyModifiers modifiers{};
  // DESIGN_SYSTEM.md §1: first wake-up pulse wakes screen without moving or activating cursor.
  bool woke_from_sleep{false};
  foundation::MonotonicTime timestamp{};

  [[nodiscard]] constexpr bool has_motion() const noexcept {
    return delta_x != 0 || delta_y != 0;
  }

  [[nodiscard]] constexpr bool is_click_press() const noexcept {
    return click_action == TrackballClickAction::Press;
  }

  [[nodiscard]] constexpr bool is_click_release() const noexcept {
    return click_action == TrackballClickAction::Release;
  }

  // DESIGN_SYSTEM.md §5: `Shift + trackball` extends list/text range selection.
  [[nodiscard]] constexpr bool is_range_selection() const noexcept {
    return modifiers.is_shift_active();
  }

  [[nodiscard]] constexpr FocusDirection dominant_direction() const noexcept {
    if (click_action == TrackballClickAction::Press) {
      return FocusDirection::Activate;
    }
    const int abs_x = (delta_x < 0) ? -static_cast<int>(delta_x) : static_cast<int>(delta_x);
    const int abs_y = (delta_y < 0) ? -static_cast<int>(delta_y) : static_cast<int>(delta_y);
    if (abs_x == 0 && abs_y == 0) {
      return FocusDirection::None;
    }
    if (abs_y >= abs_x) {
      return (delta_y < 0) ? FocusDirection::Up : FocusDirection::Down;
    }
    return (delta_x < 0) ? FocusDirection::Left : FocusDirection::Right;
  }
};

// Deterministic integer velocity curve & false-click suppressor for T-Deck optical trackball GPIO
// pulses (DESIGN_SYSTEM.md §8: prevents accidental clicks during rapid flick scrolling).
class TrackballBallistics {
 public:
  static constexpr foundation::Duration kFastPulseThreshold =
      foundation::Duration::from_milliseconds(35);
  static constexpr foundation::Duration kMediumPulseThreshold =
      foundation::Duration::from_milliseconds(85);
  static constexpr foundation::Duration kFalseClickGuardWindow =
      foundation::Duration::from_milliseconds(65);

  constexpr TrackballBallistics() noexcept = default;

  [[nodiscard]] constexpr TrackballEvent transform_raw(
      std::int8_t raw_dx, std::int8_t raw_dy, TrackballClickAction click, KeyModifiers mods,
      foundation::MonotonicTime now, bool woke_from_sleep = false) noexcept {
    TrackballEvent ev{};
    ev.delta_x = raw_dx;
    ev.delta_y = raw_dy;
    ev.modifiers = mods;
    ev.woke_from_sleep = woke_from_sleep;
    ev.timestamp = now;

    if (raw_dx != 0 || raw_dy != 0) {
      const foundation::Duration dt = now - last_motion_time_;
      std::int16_t multiplier = 1;
      if (last_motion_time_.nanoseconds() > 0ULL) {
        if (dt <= kFastPulseThreshold) {
          streak_ = (streak_ < 6U) ? static_cast<std::uint8_t>(streak_ + 1U) : 6U;
          multiplier = static_cast<std::int16_t>(2 + (streak_ / 2U));  // 2x..5x
        } else if (dt <= kMediumPulseThreshold) {
          streak_ = 1U;
          multiplier = 2;
        } else {
          streak_ = 0U;
        }
      }
      last_motion_time_ = now;
      ev.accelerated_steps_x = static_cast<std::int16_t>(raw_dx * multiplier);
      ev.accelerated_steps_y = static_cast<std::int16_t>(raw_dy * multiplier);
    }

    if (click == TrackballClickAction::Press && last_motion_time_.nanoseconds() > 0ULL &&
        streak_ >= 3U && (now - last_motion_time_) < kFalseClickGuardWindow) {
      // Suppress unintentional click immediately following a high-speed flick roll.
      suppressed_press_ = true;
      ev.click_action = TrackballClickAction::None;
    } else if (click == TrackballClickAction::Release && suppressed_press_) {
      suppressed_press_ = false;
      ev.click_action = TrackballClickAction::None;
    } else {
      ev.click_action = click;
    }
    return ev;
  }

 private:
  foundation::MonotonicTime last_motion_time_{};
  std::uint8_t streak_{0U};
  bool suppressed_press_{false};
};

}  // namespace gbx::api::input
