/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   GestureRecognizer.hpp
 *
 * Layer 2 keyboard, trackball, touch, hotkey, and IME input API header for gesture recognizer.
 * Primary types: TapGesture, LongPressGesture, SwipeScrollGesture, PinchZoomGesture.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>

#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Variant.hpp"

namespace gbx::api::input {

struct TapGesture {
  graphics::Point position{0, 0};
  foundation::MonotonicTime timestamp{};
};

struct LongPressGesture {
  graphics::Point position{0, 0};
  foundation::Duration hold_duration{};
};

struct SwipeScrollGesture {
  graphics::Point origin{0, 0};
  graphics::Point current_position{0, 0};
  std::int16_t delta_x{0};
  std::int16_t delta_y{0};
  std::int32_t velocity_x_px_per_sec{0};
  std::int32_t velocity_y_px_per_sec{0};
  bool is_kinetic_inertia{false};
  bool finished{false};
};

// Two-finger pinch-zoom + pan gesture for Offline Maps (`scale_permille == 1000` -> `1.000x`).
struct PinchZoomGesture {
  graphics::Point focal_center{0, 0};
  std::uint16_t initial_span_px{1U};
  std::uint16_t current_span_px{1U};
  std::uint32_t scale_permille{1000U};
  std::int16_t pan_delta_x{0};
  std::int16_t pan_delta_y{0};
  bool finished{false};
};

using RecognizedGesture =
    foundation::Variant<foundation::Monostate, TapGesture, LongPressGesture, SwipeScrollGesture,
                        PinchZoomGesture>;

// Zero-heap integer touch gesture recognizer implementing DESIGN_SYSTEM.md §5:
//   - Tap fires strictly on release if cumulative drift stayed within `<= 7 px`.
//   - Drift `> 7 px` cancels tap and transitions smoothly into `SwipeScrollGesture` with kinetic
//     inertia on release.
//   - Two active contacts transition into `PinchZoomGesture` for Offline Maps zooming & panning.
class GestureRecognizer {
 public:
  static constexpr std::uint16_t kDefaultTouchSlopPx = 7U;
  static constexpr foundation::Duration kDefaultLongPressDelay =
      foundation::Duration::from_milliseconds(500);
  static constexpr std::int32_t kMinInertiaVelocityPxPerSec = 45;

  constexpr GestureRecognizer() noexcept = default;

  constexpr explicit GestureRecognizer(
      std::uint16_t touch_slop_px,
      foundation::Duration long_press_delay = kDefaultLongPressDelay) noexcept
      : slop_px_(touch_slop_px), long_press_delay_(long_press_delay) {}

  constexpr void reset() noexcept {
    state_ = State::Idle;
    kinetic_active_ = false;
    vel_x_px_s_ = 0;
    vel_y_px_s_ = 0;
  }

  [[nodiscard]] constexpr bool is_kinetic_coasting() const noexcept { return kinetic_active_; }

  [[nodiscard]] RecognizedGesture feed_touch(const TouchEvent& touch) noexcept {
    if (touch.woke_from_sleep) {
      reset();
      return RecognizedGesture{};
    }
    if (touch.contact_count == 0U) {
      return RecognizedGesture{};
    }

    // Any new finger touch immediately halts previous kinetic coasting.
    for (const TouchContact& c : touch.active_contacts()) {
      if (c.phase == TouchPhase::Began) {
        kinetic_active_ = false;
      }
      if (c.phase == TouchPhase::Cancelled) {
        reset();
        return RecognizedGesture{};
      }
    }

    // Two-finger pinch-zoom path for Offline Maps.
    if (touch.contact_count >= 2U && touch.contacts[0].is_active_down() &&
        touch.contacts[1].is_active_down()) {
      return handle_two_finger_pinch(touch.contacts[0], touch.contacts[1]);
    }

    if (state_ == State::Pinching) {
      state_ = State::Idle;
      return RecognizedGesture{PinchZoomGesture{
          last_pinch_center_, initial_pinch_span_px_, last_pinch_span_px_,
          compute_scale_permille(initial_pinch_span_px_, last_pinch_span_px_), 0, 0, true}};
    }

    const TouchContact& primary = touch.contacts[0];
    switch (primary.phase) {
      case TouchPhase::Began: {
        state_ = State::PendingTapOrLongPress;
        primary_id_ = primary.contact_id;
        down_origin_ = primary.position;
        last_pos_ = primary.position;
        down_time_ = touch.timestamp;
        last_move_time_ = touch.timestamp;
        vel_x_px_s_ = 0;
        vel_y_px_s_ = 0;
        return RecognizedGesture{};
      }

      case TouchPhase::Moved:
      case TouchPhase::Stationary: {
        if (state_ == State::Idle || primary.contact_id != primary_id_) {
          return RecognizedGesture{};
        }
        const std::uint64_t dist_sq = down_origin_.distance_squared(primary.position);
        const std::uint64_t slop_sq =
            static_cast<std::uint64_t>(slop_px_) * static_cast<std::uint64_t>(slop_px_);

        if (state_ == State::PendingTapOrLongPress && dist_sq > slop_sq) {
          state_ = State::Dragging;
        }

        if (state_ == State::Dragging) {
          const auto dx = static_cast<std::int16_t>(primary.position.x - last_pos_.x);
          const auto dy = static_cast<std::int16_t>(primary.position.y - last_pos_.y);
          update_velocity(dx, dy, touch.timestamp);
          last_pos_ = primary.position;
          last_move_time_ = touch.timestamp;
          if (dx == 0 && dy == 0) {
            return RecognizedGesture{};
          }
          return RecognizedGesture{SwipeScrollGesture{
              down_origin_, primary.position, dx, dy, vel_x_px_s_, vel_y_px_s_, false, false}};
        }

        if (state_ == State::PendingTapOrLongPress &&
            (touch.timestamp - down_time_) >= long_press_delay_) {
          state_ = State::LongPressFired;
          return RecognizedGesture{LongPressGesture{primary.position, touch.timestamp - down_time_}};
        }
        return RecognizedGesture{};
      }

      case TouchPhase::Ended: {
        if (primary.contact_id != primary_id_) {
          return RecognizedGesture{};
        }
        if (state_ == State::PendingTapOrLongPress) {
          state_ = State::Idle;
          const std::uint64_t dist_sq = down_origin_.distance_squared(primary.position);
          const std::uint64_t slop_sq =
              static_cast<std::uint64_t>(slop_px_) * static_cast<std::uint64_t>(slop_px_);
          if (dist_sq <= slop_sq) {
            return RecognizedGesture{TapGesture{primary.position, touch.timestamp}};
          }
        } else if (state_ == State::Dragging) {
          state_ = State::Idle;
          const std::int32_t abs_vx = (vel_x_px_s_ < 0) ? -vel_x_px_s_ : vel_x_px_s_;
          const std::int32_t abs_vy = (vel_y_px_s_ < 0) ? -vel_y_px_s_ : vel_y_px_s_;
          if (abs_vx >= kMinInertiaVelocityPxPerSec || abs_vy >= kMinInertiaVelocityPxPerSec) {
            kinetic_active_ = true;
            last_inertia_time_ = touch.timestamp;
            return RecognizedGesture{SwipeScrollGesture{
                down_origin_, primary.position, 0, 0, vel_x_px_s_, vel_y_px_s_, true, false}};
          }
          return RecognizedGesture{SwipeScrollGesture{
              down_origin_, primary.position, 0, 0, 0, 0, false, true}};
        }
        state_ = State::Idle;
        return RecognizedGesture{};
      }

      case TouchPhase::Cancelled:
        reset();
        return RecognizedGesture{};
    }
    return RecognizedGesture{};
  }

  // Advances long-press detection while stationary and steps exponential-decay kinetic scroll inertia.
  [[nodiscard]] RecognizedGesture on_timer_tick(foundation::MonotonicTime now) noexcept {
    if (state_ == State::PendingTapOrLongPress && (now - down_time_) >= long_press_delay_) {
      state_ = State::LongPressFired;
      return RecognizedGesture{LongPressGesture{last_pos_, now - down_time_}};
    }

    if (!kinetic_active_) {
      return RecognizedGesture{};
    }
    const std::int64_t dt_ms = (now - last_inertia_time_).milliseconds();
    if (dt_ms <= 0) {
      return RecognizedGesture{};
    }
    last_inertia_time_ = now;

    const auto step_dx =
        graphics::Point::saturate_i16(static_cast<std::int32_t>((vel_x_px_s_ * dt_ms) / 1000LL));
    const auto step_dy =
        graphics::Point::saturate_i16(static_cast<std::int32_t>((vel_y_px_s_ * dt_ms) / 1000LL));

    // Friction decay (~12% damping per tick).
    vel_x_px_s_ = (vel_x_px_s_ * 220) / 256;
    vel_y_px_s_ = (vel_y_px_s_ * 220) / 256;

    const std::int32_t abs_vx = (vel_x_px_s_ < 0) ? -vel_x_px_s_ : vel_x_px_s_;
    const std::int32_t abs_vy = (vel_y_px_s_ < 0) ? -vel_y_px_s_ : vel_y_px_s_;
    if (abs_vx < kMinInertiaVelocityPxPerSec && abs_vy < kMinInertiaVelocityPxPerSec) {
      kinetic_active_ = false;
      vel_x_px_s_ = 0;
      vel_y_px_s_ = 0;
      return RecognizedGesture{
          SwipeScrollGesture{down_origin_, last_pos_, step_dx, step_dy, 0, 0, true, true}};
    }

    last_pos_ = last_pos_.translated(step_dx, step_dy);
    return RecognizedGesture{SwipeScrollGesture{
        down_origin_, last_pos_, step_dx, step_dy, vel_x_px_s_, vel_y_px_s_, true, false}};
  }

 private:
  enum class State : std::uint8_t {
    Idle = 0U,
    PendingTapOrLongPress = 1U,
    LongPressFired = 2U,
    Dragging = 3U,
    Pinching = 4U,
  };

  [[nodiscard]] static constexpr std::uint16_t integer_sqrt_u64(std::uint64_t value) noexcept {
    if (value == 0ULL) {
      return 0U;
    }
    std::uint64_t x = value;
    std::uint64_t y = (x + 1ULL) >> 1U;
    while (y < x) {
      x = y;
      y = (x + (value / x)) >> 1U;
    }
    return (x > 0xFFFFULL) ? static_cast<std::uint16_t>(0xFFFFU) : static_cast<std::uint16_t>(x);
  }

  [[nodiscard]] static constexpr std::uint32_t compute_scale_permille(
      std::uint16_t initial_span, std::uint16_t current_span) noexcept {
    const std::uint32_t denom = (initial_span > 0U) ? initial_span : 1U;
    return (static_cast<std::uint32_t>(current_span) * 1000U) / denom;
  }

  constexpr void update_velocity(std::int16_t dx, std::int16_t dy,
                                 foundation::MonotonicTime now) noexcept {
    const std::int64_t dt_us = (now - last_move_time_).microseconds();
    if (dt_us <= 0) {
      return;
    }
    const auto inst_vx = static_cast<std::int32_t>((static_cast<std::int64_t>(dx) * 1'000'000LL) / dt_us);
    const auto inst_vy = static_cast<std::int32_t>((static_cast<std::int64_t>(dy) * 1'000'000LL) / dt_us);
    vel_x_px_s_ = (vel_x_px_s_ + inst_vx * 3) / 4;
    vel_y_px_s_ = (vel_y_px_s_ + inst_vy * 3) / 4;
  }

  [[nodiscard]] RecognizedGesture handle_two_finger_pinch(
      const TouchContact& first, const TouchContact& second) noexcept {
    const graphics::Point center{
        static_cast<std::int16_t>((static_cast<std::int32_t>(first.position.x) +
                                   static_cast<std::int32_t>(second.position.x)) /
                                  2),
        static_cast<std::int16_t>((static_cast<std::int32_t>(first.position.y) +
                                   static_cast<std::int32_t>(second.position.y)) /
                                  2),
    };
    const std::uint16_t span_px =
        integer_sqrt_u64(first.position.distance_squared(second.position));
    const std::uint16_t safe_span = (span_px > 0U) ? span_px : 1U;

    if (state_ != State::Pinching) {
      state_ = State::Pinching;
      initial_pinch_span_px_ = safe_span;
      last_pinch_span_px_ = safe_span;
      last_pinch_center_ = center;
      return RecognizedGesture{
          PinchZoomGesture{center, safe_span, safe_span, 1000U, 0, 0, false}};
    }

    const auto pan_dx = static_cast<std::int16_t>(center.x - last_pinch_center_.x);
    const auto pan_dy = static_cast<std::int16_t>(center.y - last_pinch_center_.y);
    last_pinch_center_ = center;
    last_pinch_span_px_ = safe_span;
    return RecognizedGesture{PinchZoomGesture{
        center, initial_pinch_span_px_, safe_span,
        compute_scale_permille(initial_pinch_span_px_, safe_span), pan_dx, pan_dy, false}};
  }

  std::uint16_t slop_px_{kDefaultTouchSlopPx};
  foundation::Duration long_press_delay_{kDefaultLongPressDelay};
  State state_{State::Idle};
  std::uint8_t primary_id_{0U};
  graphics::Point down_origin_{0, 0};
  graphics::Point last_pos_{0, 0};
  foundation::MonotonicTime down_time_{};
  foundation::MonotonicTime last_move_time_{};
  std::int32_t vel_x_px_s_{0};
  std::int32_t vel_y_px_s_{0};

  bool kinetic_active_{false};
  foundation::MonotonicTime last_inertia_time_{};

  std::uint16_t initial_pinch_span_px_{1U};
  std::uint16_t last_pinch_span_px_{1U};
  graphics::Point last_pinch_center_{0, 0};
};

}  // namespace gbx::api::input
