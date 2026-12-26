/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   FocusNavigator.hpp
 *
 * Deterministic D-pad/tab focus traversal across interactive widget trees.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"

namespace gbx::api::user_interface {

enum class FocusTraversal : std::uint8_t {
  Next = 0U,
  Previous = 1U,
  Up = 2U,
  Down = 3U,
  Left = 4U,
  Right = 5U,
};

// BlackBerry / Symbian 100% keyboard + optical trackball operable focus ring manager:
//   - Linear ring traversal (`Next` / `Previous`) and spatial 2D geometry traversal (`Up`/`Down`/`Left`/`Right`)
//   - Skips hidden and disabled widgets automatically (`Widget::can_receive_focus()`)
//   - Invalidates strictly the old and new focused widget rectangles (`fb_commit(rect)`)
//   - Modal focus-trap stack (`push_modal_trap` / `pop_modal_trap`) restoring exact prior focus
class FocusNavigator {
 public:
  static constexpr std::size_t kMaxRegisteredWidgets = 32U;
  static constexpr std::size_t kMaxModalTrapDepth = 4U;

  constexpr FocusNavigator() noexcept = default;

  void clear() noexcept {
    if (Widget* current = focused_widget(); current != nullptr) {
      current->assign_focus_state(false);
    }
    ring_count_ = 0U;
    focused_id_ = WidgetId::invalid();
    trap_depth_ = 0U;
  }

  [[nodiscard]] bool register_widget(Widget* candidate) noexcept {
    if (candidate == nullptr || !candidate->id().is_valid()) {
      return false;
    }
    for (std::size_t i = 0U; i < ring_count_; ++i) {
      if (ring_[i]->id() == candidate->id()) {
        ring_[i] = candidate;
        return true;
      }
    }
    if (ring_count_ >= kMaxRegisteredWidgets) {
      return false;
    }
    ring_[ring_count_++] = candidate;
    if (!focused_id_.is_valid() && candidate->can_receive_focus() && trap_depth_ == 0U) {
      return request_focus(candidate->id());
    }
    return true;
  }

  bool unregister_widget(WidgetId target_id) noexcept {
    for (std::size_t i = 0U; i < ring_count_; ++i) {
      if (ring_[i]->id() == target_id) {
        if (focused_id_ == target_id) {
          ring_[i]->assign_focus_state(false);
          focused_id_ = WidgetId::invalid();
        }
        for (std::size_t j = i + 1U; j < ring_count_; ++j) {
          ring_[j - 1U] = ring_[j];
        }
        --ring_count_;
        (void)ensure_valid_focus();
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] WidgetId focused_id() const noexcept { return focused_id_; }

  [[nodiscard]] Widget* focused_widget() const noexcept {
    if (!focused_id_.is_valid()) {
      return nullptr;
    }
    for (Widget* w : active_scope()) {
      if (w != nullptr && w->id() == focused_id_) {
        return w;
      }
    }
    return nullptr;
  }

  [[nodiscard]] bool request_focus(WidgetId target_id) noexcept {
    const std::span<Widget* const> scope = active_scope();
    Widget* next_target = nullptr;
    for (Widget* w : scope) {
      if (w != nullptr && w->id() == target_id && w->can_receive_focus()) {
        next_target = w;
        break;
      }
    }
    if (next_target == nullptr) {
      return false;
    }
    if (focused_id_ == target_id) {
      next_target->assign_focus_state(true);
      return true;
    }
    if (Widget* prev = focused_widget(); prev != nullptr) {
      prev->assign_focus_state(false);
    }
    focused_id_ = target_id;
    next_target->assign_focus_state(true);
    return true;
  }

  [[nodiscard]] bool is_registered_in_active_scope(WidgetId target_id) const noexcept {
    if (!target_id.is_valid()) {
      return false;
    }
    for (const Widget* w : active_scope()) {
      if (w != nullptr && w->id() == target_id) {
        return true;
      }
    }
    return false;
  }

  // Finds the first focusable registered widget in `active_scope()` belonging to `subtree_root`.
  [[nodiscard]] Widget* find_focusable_in_subtree(const Widget* subtree_root) const noexcept {
    if (subtree_root == nullptr) {
      return nullptr;
    }
    for (Widget* w : active_scope()) {
      if (w != nullptr && w->can_receive_focus() &&
          (w == subtree_root || subtree_root->is_ancestor_of(w))) {
        return w;
      }
    }
    return nullptr;
  }

  // Focuses `target` if registered in `active_scope()`, or walks up `parent()` to focus the
  // nearest registered composite owner (e.g. `SplitPane` or `Container`) for touch continuity.
  [[nodiscard]] bool request_focus_for_target_or_ancestor(Widget* target) noexcept {
    Widget* cur = target;
    for (std::size_t depth = 0U; cur != nullptr && depth < Widget::kMaxHierarchyDepth;
         cur = cur->parent(), ++depth) {
      if (request_focus(cur->id())) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] bool ensure_valid_focus() noexcept {
    if (Widget* cur = focused_widget(); cur != nullptr && cur->can_receive_focus()) {
      return true;
    }
    if (Widget* cur = focused_widget(); cur != nullptr) {
      cur->assign_focus_state(false);
    }
    focused_id_ = WidgetId::invalid();
    for (Widget* w : active_scope()) {
      if (w != nullptr && w->can_receive_focus()) {
        focused_id_ = w->id();
        w->assign_focus_state(true);
        return true;
      }
    }
    return false;
  }

  // Traverses focus in linear ring order (`Next`/`Previous`) or 2D spatial direction (`Up`/`Down`/`Left`/`Right`).
  [[nodiscard]] bool move_focus(FocusTraversal direction, bool wrap_around = true) noexcept {
    const std::span<Widget* const> scope = active_scope();
    if (scope.empty()) {
      return false;
    }
    if (!ensure_valid_focus()) {
      return false;
    }

    if (direction == FocusTraversal::Next || direction == FocusTraversal::Previous) {
      return step_linear(scope, direction == FocusTraversal::Next, wrap_around);
    }
    return step_spatial_2d(scope, direction, wrap_around);
  }

  [[nodiscard]] bool move_for_trackball_direction(input::FocusDirection dir,
                                                  bool wrap_around = false) noexcept {
    switch (dir) {
      case input::FocusDirection::Up:
        return move_focus(FocusTraversal::Up, wrap_around);
      case input::FocusDirection::Down:
        return move_focus(FocusTraversal::Down, wrap_around);
      case input::FocusDirection::Left:
        return move_focus(FocusTraversal::Left, wrap_around);
      case input::FocusDirection::Right:
        return move_focus(FocusTraversal::Right, wrap_around);
      default:
        return false;
    }
  }

  // Focuses and returns the widget matching single-letter `mnemonic_key` (if enabled & visible).
  [[nodiscard]] Widget* focus_by_mnemonic(char ascii_letter) noexcept {
    const char upper =
        (ascii_letter >= 'a' && ascii_letter <= 'z')
            ? static_cast<char>(ascii_letter - ('a' - 'A'))
            : ascii_letter;
    if (upper == '\0') {
      return nullptr;
    }
    for (Widget* w : active_scope()) {
      if (w != nullptr && w->can_receive_focus() && w->mnemonic_key() == upper) {
        (void)request_focus(w->id());
        return w;
      }
    }
    return nullptr;
  }

  // Pushes a modal focus trap (`DESIGN_SYSTEM.md` §6: dialog captures focus until closed, then
  // restores the previously focused widget).
  [[nodiscard]] bool push_modal_trap(std::span<Widget* const> trapped_widgets,
                                     WidgetId initial_modal_focus = WidgetId::invalid()) noexcept {
    if (trap_depth_ >= kMaxModalTrapDepth || trapped_widgets.empty()) {
      return false;
    }
    if (Widget* prev = focused_widget(); prev != nullptr) {
      prev->assign_focus_state(false);
    }
    ModalTrapFrame& frame = traps_[trap_depth_];
    frame.saved_focus_id = focused_id_;
    frame.count = (trapped_widgets.size() <= kMaxModalTrapWidgets) ? trapped_widgets.size()
                                                                   : kMaxModalTrapWidgets;
    for (std::size_t i = 0U; i < frame.count; ++i) {
      frame.widgets[i] = trapped_widgets[i];
    }
    ++trap_depth_;
    focused_id_ = WidgetId::invalid();

    if (initial_modal_focus.is_valid() && request_focus(initial_modal_focus)) {
      return true;
    }
    return ensure_valid_focus();
  }

  void pop_modal_trap() noexcept {
    if (trap_depth_ == 0U) {
      return;
    }
    if (Widget* modal_cur = focused_widget(); modal_cur != nullptr) {
      modal_cur->assign_focus_state(false);
    }
    --trap_depth_;
    const WidgetId saved = traps_[trap_depth_].saved_focus_id;
    focused_id_ = WidgetId::invalid();
    if (!saved.is_valid() || !request_focus(saved)) {
      (void)ensure_valid_focus();
    }
  }

  [[nodiscard]] constexpr bool is_modal_trapped() const noexcept { return trap_depth_ > 0U; }
  [[nodiscard]] constexpr std::size_t modal_trap_depth() const noexcept { return trap_depth_; }

 private:
  static constexpr std::size_t kMaxModalTrapWidgets = 12U;

  struct ModalTrapFrame {
    WidgetId saved_focus_id{};
    std::array<Widget*, kMaxModalTrapWidgets> widgets{};
    std::size_t count{0U};
  };

  [[nodiscard]] std::span<Widget* const> active_scope() const noexcept {
    if (trap_depth_ > 0U) {
      const ModalTrapFrame& top = traps_[trap_depth_ - 1U];
      return std::span<Widget* const>{top.widgets.data(), top.count};
    }
    return std::span<Widget* const>{ring_.data(), ring_count_};
  }

  [[nodiscard]] bool step_linear(std::span<Widget* const> scope, bool forward,
                                 bool wrap_around) noexcept {
    std::size_t current_idx = scope.size();
    for (std::size_t i = 0U; i < scope.size(); ++i) {
      if (scope[i] != nullptr && scope[i]->id() == focused_id_) {
        current_idx = i;
        break;
      }
    }
    if (current_idx >= scope.size()) {
      return ensure_valid_focus();
    }

    for (std::size_t step = 1U; step < scope.size(); ++step) {
      std::size_t idx = 0U;
      if (forward) {
        if (!wrap_around && (current_idx + step) >= scope.size()) {
          return false;
        }
        idx = (current_idx + step) % scope.size();
      } else {
        if (!wrap_around && step > current_idx) {
          return false;
        }
        idx = (current_idx + scope.size() - step) % scope.size();
      }
      if (scope[idx] != nullptr && scope[idx]->can_receive_focus()) {
        return request_focus(scope[idx]->id());
      }
    }
    return false;
  }

  [[nodiscard]] bool step_spatial_2d(std::span<Widget* const> scope, FocusTraversal dir,
                                     bool fallback_linear_wrap) noexcept {
    const Widget* origin_widget = focused_widget();
    if (origin_widget == nullptr) {
      return ensure_valid_focus();
    }
    const graphics::Point origin_pt = origin_widget->bounds().center();

    Widget* best_candidate = nullptr;
    std::int64_t best_score = 0x7FFFFFFFFFFFFFFFLL;

    for (Widget* candidate : scope) {
      if (candidate == nullptr || candidate == origin_widget || !candidate->can_receive_focus()) {
        continue;
      }
      const graphics::Point target_pt = candidate->bounds().center();
      const std::int64_t dx = static_cast<std::int64_t>(target_pt.x) - origin_pt.x;
      const std::int64_t dy = static_cast<std::int64_t>(target_pt.y) - origin_pt.y;

      std::int64_t primary = 0;
      std::int64_t orthogonal = 0;
      switch (dir) {
        case FocusTraversal::Up:
          primary = -dy;
          orthogonal = (dx < 0) ? -dx : dx;
          break;
        case FocusTraversal::Down:
          primary = dy;
          orthogonal = (dx < 0) ? -dx : dx;
          break;
        case FocusTraversal::Left:
          primary = -dx;
          orthogonal = (dy < 0) ? -dy : dy;
          break;
        case FocusTraversal::Right:
          primary = dx;
          orthogonal = (dy < 0) ? -dy : dy;
          break;
        default:
          break;
      }

      if (primary <= 0) {
        continue;
      }
      // Heavily penalize off-axis drift so grid & split-pane trackball navigation stays intuitive.
      const std::int64_t score = primary + (orthogonal * 3LL);
      if (score < best_score) {
        best_score = score;
        best_candidate = candidate;
      }
    }

    if (best_candidate != nullptr) {
      return request_focus(best_candidate->id());
    }
    if (fallback_linear_wrap) {
      const bool forward = (dir == FocusTraversal::Down || dir == FocusTraversal::Right);
      return step_linear(scope, forward, true);
    }
    return false;
  }

  std::array<Widget*, kMaxRegisteredWidgets> ring_{};
  std::size_t ring_count_{0U};
  WidgetId focused_id_{};

  std::array<ModalTrapFrame, kMaxModalTrapDepth> traps_{};
  std::size_t trap_depth_{0U};
};

}  // namespace gbx::api::user_interface
