/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   TouchEvent.hpp
 *
 * Layer 2 keyboard, trackball, touch, hotkey, and IME input API header for touch event.
 * Primary types: TouchPhase, TouchContact, TouchEvent, TapSlopTracker.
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
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::input {

enum class TouchPhase : std::uint8_t {
  Began = 0U,
  Moved = 1U,
  Stationary = 2U,
  Ended = 3U,
  Cancelled = 4U,
};

struct TouchContact {
  std::uint8_t contact_id{0U};
  TouchPhase phase{TouchPhase::Began};
  graphics::Point position{0, 0};
  std::uint8_t touch_radius_px{4U};

  [[nodiscard]] constexpr bool is_active_down() const noexcept {
    return phase == TouchPhase::Began || phase == TouchPhase::Moved ||
           phase == TouchPhase::Stationary;
  }
};

// Capacitive multi-touch frame from the T-Deck Plus GT911 touch controller (up to 5 simultaneous
// contacts clamped to the 320x240 physical display viewport).
struct TouchEvent {
  static constexpr std::size_t kMaxContacts = 5U;

  std::array<TouchContact, kMaxContacts> contacts{};
  std::uint8_t contact_count{0U};
  KeyModifiers modifiers{};
  // DESIGN_SYSTEM.md §1: first wake-up touch event wakes display without activating hit targets.
  bool woke_from_sleep{false};
  foundation::MonotonicTime timestamp{};

  [[nodiscard]] static constexpr TouchEvent single(
      std::uint8_t id, TouchPhase phase, graphics::Point pt,
      foundation::MonotonicTime event_time = foundation::MonotonicTime{},
      bool wake_event = false) noexcept {
    TouchEvent ev{};
    const graphics::Point clamped = pt.clamped(
        0, 0, static_cast<std::int16_t>(graphics::kTDeckDisplaySize.width - 1U),
        static_cast<std::int16_t>(graphics::kTDeckDisplaySize.height - 1U));
    ev.contacts[0] = TouchContact{id, phase, clamped, 4U};
    ev.contact_count = 1U;
    ev.woke_from_sleep = wake_event;
    ev.timestamp = event_time;
    return ev;
  }

  [[nodiscard]] constexpr std::span<const TouchContact> active_contacts() const noexcept {
    const std::size_t n = (contact_count <= kMaxContacts) ? contact_count : kMaxContacts;
    return std::span<const TouchContact>{contacts.data(), n};
  }

  [[nodiscard]] constexpr foundation::Optional<TouchContact> primary_contact() const noexcept {
    if (contact_count == 0U) {
      return foundation::kNullOpt;
    }
    return contacts[0];
  }

  [[nodiscard]] constexpr foundation::Optional<TouchContact> find_contact(
      std::uint8_t target_id) const noexcept {
    for (const TouchContact& c : active_contacts()) {
      if (c.contact_id == target_id) {
        return c;
      }
    }
    return foundation::kNullOpt;
  }

  [[nodiscard]] constexpr std::uint8_t down_contact_count() const noexcept {
    std::uint8_t down = 0U;
    for (const TouchContact& c : active_contacts()) {
      if (c.is_active_down()) {
        ++down;
      }
    }
    return down;
  }
};

// Zero-heap touch-slop tap validator implementing DESIGN_SYSTEM.md §5:
//   - Requires an explicit `TouchPhase::Began` inside `valid_region`
//   - Permanently cancels tap activation if cumulative drift exceeds `7 px` or multi-touch begins
//   - Rejects wake-from-sleep events (`woke_from_sleep == true`)
//   - Emits the release `Point` strictly on `TouchPhase::Ended` inside `valid_region`
class TapSlopTracker {
 public:
  static constexpr std::uint16_t kTouchSlopPx = 7U;

  constexpr TapSlopTracker() noexcept = default;

  constexpr void reset() noexcept {
    active_ = false;
    cancelled_ = false;
  }

  [[nodiscard]] constexpr graphics::Point origin() const noexcept { return origin_; }
  [[nodiscard]] constexpr bool is_tracking() const noexcept { return active_; }
  [[nodiscard]] constexpr bool is_pressing() const noexcept { return active_ && !cancelled_; }

  [[nodiscard]] constexpr bool try_feed(const TouchEvent& event,
                                        const graphics::Rectangle& valid_region,
                                        graphics::Point& out_tap_point,
                                        bool* out_tracking = nullptr) noexcept {
    if (event.woke_from_sleep || event.contact_count == 0U) {
      reset();
      if (out_tracking != nullptr) {
        *out_tracking = false;
      }
      return false;
    }
    if (event.contact_count > 1U) {
      cancelled_ = true;
    }

    const TouchContact* matched = nullptr;
    if (active_) {
      for (const TouchContact& c : event.active_contacts()) {
        if (c.contact_id == contact_id_) {
          matched = &c;
          break;
        }
      }
    } else if (event.contact_count > 0U) {
      matched = &event.contacts[0];
    }

    if (matched == nullptr) {
      if (event.down_contact_count() == 0U) {
        reset();
      }
      if (out_tracking != nullptr) {
        *out_tracking = active_;
      }
      return false;
    }

    const TouchContact& contact = *matched;
    constexpr std::uint64_t kSlopSq =
        static_cast<std::uint64_t>(kTouchSlopPx) * static_cast<std::uint64_t>(kTouchSlopPx);

    switch (contact.phase) {
      case TouchPhase::Began:
        if (!valid_region.contains(contact.position)) {
          reset();
          if (out_tracking != nullptr) {
            *out_tracking = false;
          }
          return false;
        }
        active_ = true;
        cancelled_ = (event.contact_count > 1U);
        contact_id_ = contact.contact_id;
        origin_ = contact.position;
        if (out_tracking != nullptr) {
          *out_tracking = true;
        }
        return false;

      case TouchPhase::Moved:
      case TouchPhase::Stationary:
        if (active_ && origin_.distance_squared(contact.position) > kSlopSq) {
          cancelled_ = true;
        }
        if (out_tracking != nullptr) {
          *out_tracking = active_;
        }
        return false;

      case TouchPhase::Ended: {
        const bool tap_valid = active_ && !cancelled_ &&
                               (origin_.distance_squared(contact.position) <= kSlopSq) &&
                               valid_region.contains(contact.position);
        reset();
        if (out_tracking != nullptr) {
          *out_tracking = false;
        }
        if (tap_valid) {
          out_tap_point = contact.position;
          return true;
        }
        return false;
      }

      case TouchPhase::Cancelled:
        reset();
        if (out_tracking != nullptr) {
          *out_tracking = false;
        }
        return false;
    }
    return false;
  }

  [[nodiscard]] foundation::Optional<graphics::Point> feed(
      const TouchEvent& event, const graphics::Rectangle& valid_region,
      bool* out_tracking = nullptr) noexcept {
    graphics::Point pt{};
    if (try_feed(event, valid_region, pt, out_tracking)) {
      return pt;
    }
    return foundation::kNullOpt;
  }

 private:
  graphics::Point origin_{0, 0};
  std::uint8_t contact_id_{0U};
  bool active_{false};
  bool cancelled_{false};
};

namespace detail {

[[nodiscard]] constexpr bool verify_tap_slop_tracker() noexcept {
  const graphics::Rectangle box{0, 0, 100U, 40U};
  TapSlopTracker tracker{};
  graphics::Point pt{};
  // Ended without Began must not fire.
  if (tracker.try_feed(TouchEvent::single(0U, TouchPhase::Ended, graphics::Point{20, 20}), box,
                       pt)) {
    return false;
  }
  // Began -> drift > 7px -> move back -> Ended must stay cancelled.
  (void)tracker.try_feed(TouchEvent::single(0U, TouchPhase::Began, graphics::Point{20, 20}), box,
                         pt);
  (void)tracker.try_feed(TouchEvent::single(0U, TouchPhase::Moved, graphics::Point{30, 20}), box,
                         pt);
  (void)tracker.try_feed(TouchEvent::single(0U, TouchPhase::Moved, graphics::Point{21, 20}), box,
                         pt);
  if (tracker.try_feed(TouchEvent::single(0U, TouchPhase::Ended, graphics::Point{21, 20}), box,
                       pt)) {
    return false;
  }
  // Began -> drift <= 7px -> Ended fires cleanly.
  (void)tracker.try_feed(TouchEvent::single(0U, TouchPhase::Began, graphics::Point{20, 20}), box,
                         pt);
  (void)tracker.try_feed(TouchEvent::single(0U, TouchPhase::Moved, graphics::Point{25, 24}), box,
                         pt);
  return tracker.try_feed(TouchEvent::single(0U, TouchPhase::Ended, graphics::Point{25, 24}), box,
                          pt) &&
         pt == graphics::Point{25, 24};
}

}  // namespace detail

static_assert(detail::verify_tap_slop_tracker());

}  // namespace gbx::api::input
