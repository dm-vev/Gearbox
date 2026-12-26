/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   Widget.hpp
 * Base widget contract for bounds, focus, invalidation, input, and rendering.
 */
#pragma once

#include <cstddef>
#include <cstdint>

#include "gbx/Api/Graphics/DirtyRegionBatch.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/UserInterface/LayoutConstraints.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::user_interface {

struct WidgetIdTag {};
using WidgetId = foundation::StrongId<WidgetIdTag, std::uint32_t>;

// Explicit compile-time widget taxonomy replacing RTTI (`-fno-rtti`).
enum class WidgetKind : std::uint8_t {
  Custom = 0U,
  Container = 1U,
  StatusBar = 2U,
  SoftKeyBar = 3U,
  ListView = 4U,
  TextField = 5U,
  TextArea = 6U,
  TabStrip = 7U,
  SplitPane = 8U,
  ModalDialog = 9U,
  ToastOverlay = 10U,
  SymSymbolPicker = 11U,
};

enum class EventOutcome : std::uint8_t {
  Ignored = 0U,
  Handled = 1U,
  HandledNeedsRepaint = 2U,
};

enum class WidgetStateFlag : std::uint32_t {
  None = 0U,
  Visible = (1U << 0),
  Enabled = (1U << 1),
  Focusable = (1U << 2),
  Focused = (1U << 3),
  Pressed = (1U << 4),
  Dirty = (1U << 5),
};

using WidgetStateFlags = foundation::Flags<WidgetStateFlag>;

[[nodiscard]] constexpr WidgetStateFlags operator|(WidgetStateFlag lhs,
                                                   WidgetStateFlag rhs) noexcept {
  return WidgetStateFlags{lhs} | WidgetStateFlags{rhs};
}

// Base zero-RTTI, zero-heap UI widget node in World1.
// Bounds are stored in parent/window screen coordinates so `FocusNavigator` can perform spatial
// 2D trackball traversal and `Window` can dispatch incremental `fb_commit(rect)` damage rects.
class Widget {
 public:
  static constexpr std::size_t kMaxHierarchyDepth = 24U;

  explicit constexpr Widget(
      WidgetId widget_id = WidgetId{1U}, WidgetKind widget_kind = WidgetKind::Custom,
      WidgetStateFlags initial_flags = WidgetStateFlag::Visible | WidgetStateFlag::Enabled) noexcept
      : id_(widget_id),
        kind_(widget_kind),
        flags_(initial_flags.has(WidgetStateFlag::Visible)
                   ? (initial_flags | WidgetStateFlag::Dirty)
                   : initial_flags) {}

  Widget(const Widget&) = delete;
  Widget& operator=(const Widget&) = delete;
  constexpr Widget(Widget&&) noexcept = default;
  constexpr Widget& operator=(Widget&&) noexcept = default;
  constexpr virtual ~Widget() noexcept = default;

  [[nodiscard]] constexpr WidgetId id() const noexcept { return id_; }
  constexpr void set_id(WidgetId new_id) noexcept { id_ = new_id; }

  [[nodiscard]] constexpr WidgetKind kind() const noexcept { return kind_; }

  [[nodiscard]] constexpr Widget* parent() const noexcept { return parent_; }
  constexpr void set_parent(Widget* parent_widget) noexcept { parent_ = parent_widget; }

  [[nodiscard]] bool is_ancestor_of(const Widget* candidate) const noexcept {
    const Widget* cur = (candidate != nullptr) ? candidate->parent() : nullptr;
    for (std::size_t depth = 0U; cur != nullptr && depth < kMaxHierarchyDepth;
         cur = cur->parent(), ++depth) {
      if (cur == this) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] constexpr graphics::Rectangle bounds() const noexcept { return bounds_; }

  [[nodiscard]] constexpr bool is_visible() const noexcept {
    return flags_.has(WidgetStateFlag::Visible);
  }
  void set_visible(bool visible_state) noexcept {
    if (is_visible() != visible_state) {
      if (visible_state) {
        flags_.set(WidgetStateFlag::Visible);
        invalidate();
      } else {
        // Record the vacated visible bounds as dirty before clearing `Visible` so the next
        // `Window::render_damaged` pass repaints the uncovered background cleanly.
        invalidate();
        flags_.clear(WidgetStateFlag::Visible);
        flags_.clear(WidgetStateFlag::Pressed);
      }
    }
  }

  [[nodiscard]] constexpr bool is_enabled() const noexcept {
    return flags_.has(WidgetStateFlag::Enabled);
  }
  void set_enabled(bool enabled_state) noexcept {
    if (is_enabled() != enabled_state) {
      if (enabled_state) {
        flags_.set(WidgetStateFlag::Enabled);
      } else {
        flags_.clear(WidgetStateFlag::Enabled);
        flags_.clear(WidgetStateFlag::Pressed);
      }
      invalidate();
    }
  }

  [[nodiscard]] constexpr bool is_focusable() const noexcept {
    return flags_.has(WidgetStateFlag::Focusable);
  }
  constexpr void set_focusable(bool focusable_state) noexcept {
    if (focusable_state) {
      flags_.set(WidgetStateFlag::Focusable);
    } else {
      flags_.clear(WidgetStateFlag::Focusable);
    }
  }

  // DESIGN_SYSTEM.md §5: disabled or hidden widgets are skipped during focus traversal.
  [[nodiscard]] constexpr bool can_receive_focus() const noexcept {
    return is_visible() && is_enabled() && is_focusable();
  }

  [[nodiscard]] constexpr bool is_focused() const noexcept {
    return flags_.has(WidgetStateFlag::Focused);
  }

  [[nodiscard]] constexpr bool is_pressed() const noexcept {
    return flags_.has(WidgetStateFlag::Pressed);
  }
  void set_pressed(bool pressed_state) noexcept {
    if (is_pressed() != pressed_state) {
      if (pressed_state) {
        flags_.set(WidgetStateFlag::Pressed);
      } else {
        flags_.clear(WidgetStateFlag::Pressed);
      }
      invalidate();
    }
  }

  [[nodiscard]] constexpr char mnemonic_key() const noexcept { return mnemonic_ascii_upper_; }
  constexpr void set_mnemonic_key(char ascii_letter) noexcept {
    if (ascii_letter >= 'a' && ascii_letter <= 'z') {
      mnemonic_ascii_upper_ = static_cast<char>(ascii_letter - ('a' - 'A'));
    } else {
      mnemonic_ascii_upper_ = ascii_letter;
    }
  }

  // Marks the entire widget bounds dirty for the next `Window::render_damaged` pass.
  void invalidate() noexcept {
    if (!is_visible()) {
      return;
    }
    flags_.set(WidgetStateFlag::Dirty);
    dirty_rect_ = dirty_rect_.bounding_union(bounds_);
  }

  void invalidate_subrect(const graphics::Rectangle& screen_subrect) noexcept {
    if (!is_visible()) {
      return;
    }
    const graphics::Rectangle clipped = screen_subrect.intersection(bounds_);
    if (!clipped.is_empty()) {
      flags_.set(WidgetStateFlag::Dirty);
      dirty_rect_ = dirty_rect_.bounding_union(clipped);
    }
  }

  [[nodiscard]] constexpr bool is_dirty() const noexcept {
    return flags_.has(WidgetStateFlag::Dirty);
  }

  [[nodiscard]] constexpr graphics::Rectangle pending_dirty_rect() const noexcept {
    return is_dirty() ? (dirty_rect_.is_empty() ? bounds_ : dirty_rect_) : graphics::Rectangle{};
  }

  void clear_dirty() noexcept {
    flags_.clear(WidgetStateFlag::Dirty);
    dirty_rect_ = graphics::Rectangle{};
  }

  // Recursively collects dirty rectangles across this widget and any composite descendants.
  virtual void collect_dirty_regions(graphics::DirtyRegionBatch& out_batch) const noexcept {
    if (is_dirty()) {
      const graphics::Rectangle rect = pending_dirty_rect();
      if (!rect.is_empty()) {
        out_batch.mark_dirty(rect);
      }
    }
  }

  // Recursively clears dirty flags across this widget and all composite descendants.
  virtual void clear_tree_dirty() noexcept { clear_dirty(); }

  [[nodiscard]] virtual bool has_focused_descendant() const noexcept { return is_focused(); }

  virtual void clear_subtree_focus() noexcept { assign_focus_state(false); }

  virtual void notify_descendant_focused(Widget* /*direct_child*/) noexcept {}

  // True when this widget is actively consuming plain letter/space typing (e.g. `TextField`,
  // `TextArea` in edit mode, or Shell terminal), suppressing single-letter screen shortcuts
  // and `Alt+1..5` tab switches per DESIGN_SYSTEM.md §5.
  [[nodiscard]] virtual bool captures_text_input() const noexcept { return false; }

  [[nodiscard]] virtual graphics::Size measure(BoxConstraints constraints,
                                               const ThemeTokens& /*theme*/) noexcept {
    return constraints.constrain(bounds_.extent());
  }

  virtual void layout(graphics::Rectangle assigned_bounds, const ThemeTokens& /*theme*/) noexcept {
    if (bounds_ != assigned_bounds) {
      if (is_visible()) {
        dirty_rect_ = dirty_rect_.bounding_union(bounds_).bounding_union(assigned_bounds);
        flags_.set(WidgetStateFlag::Dirty);
      }
      bounds_ = assigned_bounds;
    }
  }

  virtual void paint(graphics::Painter& painter, const ThemeTokens& theme) noexcept = 0;

  [[nodiscard]] virtual EventOutcome on_key_event(const input::KeyboardEvent& /*event*/) noexcept {
    return EventOutcome::Ignored;
  }

  [[nodiscard]] virtual EventOutcome on_trackball_event(
      const input::TrackballEvent& /*event*/) noexcept {
    return EventOutcome::Ignored;
  }

  [[nodiscard]] virtual EventOutcome on_touch_event(const input::TouchEvent& /*event*/) noexcept {
    return EventOutcome::Ignored;
  }

  // Ancestor bubbling hooks invoked when a focused leaf descendant returns `EventOutcome::Ignored`
  // (e.g. `SplitPane` handling `Alt+Left/Right` or horizontal trackball pane switching).
  [[nodiscard]] virtual EventOutcome on_ancestor_key_event(
      const input::KeyboardEvent& /*event*/, Widget* /*origin_child*/) noexcept {
    return EventOutcome::Ignored;
  }

  [[nodiscard]] virtual EventOutcome on_ancestor_trackball_event(
      const input::TrackballEvent& /*event*/, Widget* /*origin_child*/) noexcept {
    return EventOutcome::Ignored;
  }

  // Resolves the deepest visible, enabled widget containing `screen_pt` for touch target capture.
  [[nodiscard]] virtual Widget* hit_test_touch_target(graphics::Point screen_pt) noexcept {
    return (is_visible() && is_enabled() && bounds().contains(screen_pt)) ? this : nullptr;
  }

  // Steps kinetic touch scroll inertia or stationary long-press recognition; returns `true` only
  // when visual state changed (strictly zero idle wakeups per DESIGN_SYSTEM.md §8).
  [[nodiscard]] virtual bool on_timer_tick(foundation::MonotonicTime /*now*/) noexcept {
    return false;
  }

  [[nodiscard]] virtual bool has_active_animation() const noexcept { return false; }

  void assign_focus_state(bool focused_now) noexcept {
    if (is_focused() != focused_now) {
      if (focused_now) {
        flags_.set(WidgetStateFlag::Focused);
      } else {
        flags_.clear(WidgetStateFlag::Focused);
        flags_.clear(WidgetStateFlag::Pressed);
      }
      invalidate();
      on_focus_changed(focused_now);
      if (focused_now) {
        Widget* branch = this;
        std::size_t depth = 0U;
        for (Widget* anc = parent_; anc != nullptr && depth < kMaxHierarchyDepth;
             branch = anc, anc = anc->parent_, ++depth) {
          anc->notify_descendant_focused(branch);
        }
      }
    }
  }

 protected:
  void hide_with_dirty_subrect(const graphics::Rectangle& screen_subrect) noexcept {
    if (is_visible()) {
      invalidate_subrect(screen_subrect);
      flags_.clear(WidgetStateFlag::Visible);
      flags_.clear(WidgetStateFlag::Pressed);
    }
  }

  virtual void on_focus_changed(bool /*gained_focus*/) noexcept {}

 private:
  Widget* parent_{nullptr};
  WidgetId id_{1U};
  WidgetKind kind_{WidgetKind::Custom};
  char mnemonic_ascii_upper_{'\0'};
  WidgetStateFlags flags_{WidgetStateFlag::Visible | WidgetStateFlag::Enabled |
                          WidgetStateFlag::Dirty};
  graphics::Rectangle bounds_{};
  graphics::Rectangle dirty_rect_{};
};

}  // namespace gbx::api::user_interface
