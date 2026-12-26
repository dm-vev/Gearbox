/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   Container.hpp
 *
 * Hierarchical widget container managing child bounds, layout, and event routing.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/DirtyRegionBatch.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/UserInterface/LayoutConstraints.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::user_interface {

// Bounded zero-heap parent widget composing up to 16 child `Widget*` nodes in a vertical or
// horizontal flex stack (`VerticalStack` / `HorizontalStack`).
class Container : public Widget {
 public:
  static constexpr std::size_t kMaxChildren = 16U;

  struct ChildSlot {
    Widget* widget{nullptr};
    std::uint8_t flex_weight{0U};
  };

  explicit constexpr Container(
      WidgetId widget_id = WidgetId{1U}, StackDirection stack_dir = StackDirection::Vertical,
      std::uint8_t gap_px = 0U, EdgeInsets inner_padding = EdgeInsets::zero(),
      CrossAxisAlignment cross_alignment = CrossAxisAlignment::Stretch) noexcept
      : Widget(widget_id, WidgetKind::Container,
               WidgetStateFlag::Visible | WidgetStateFlag::Enabled | WidgetStateFlag::Focusable),
        direction_(stack_dir),
        gap_px_(gap_px),
        padding_(inner_padding),
        cross_align_(cross_alignment) {}

  Container(const Container&) = delete;
  Container& operator=(const Container&) = delete;

  constexpr Container(Container&& other) noexcept
      : Widget(std::move(other)),
        direction_(other.direction_),
        gap_px_(other.gap_px_),
        padding_(other.padding_),
        cross_align_(other.cross_align_),
        background_override_(other.background_override_),
        children_(other.children_),
        child_count_(std::exchange(other.child_count_, 0U)),
        active_child_index_(other.active_child_index_),
        touch_capture_child_(std::exchange(other.touch_capture_child_, nullptr)) {
    rebind_all_parent_links();
  }

  constexpr Container& operator=(Container&& other) noexcept {
    if (this != &other) {
      detach_all_parent_links();
      Widget::operator=(std::move(other));
      direction_ = other.direction_;
      gap_px_ = other.gap_px_;
      padding_ = other.padding_;
      cross_align_ = other.cross_align_;
      background_override_ = other.background_override_;
      children_ = other.children_;
      child_count_ = std::exchange(other.child_count_, 0U);
      active_child_index_ = other.active_child_index_;
      touch_capture_child_ = std::exchange(other.touch_capture_child_, nullptr);
      rebind_all_parent_links();
    }
    return *this;
  }

  constexpr ~Container() noexcept override { detach_all_parent_links(); }

  [[nodiscard]] static constexpr Container vertical_stack(
      WidgetId widget_id, std::uint8_t gap_px = 0U,
      EdgeInsets inner_padding = EdgeInsets::zero()) noexcept {
    return Container{widget_id, StackDirection::Vertical, gap_px, inner_padding};
  }

  [[nodiscard]] static constexpr Container horizontal_stack(
      WidgetId widget_id, std::uint8_t gap_px = 0U,
      EdgeInsets inner_padding = EdgeInsets::zero()) noexcept {
    return Container{widget_id, StackDirection::Horizontal, gap_px, inner_padding};
  }

  void set_background_override(
      foundation::Optional<graphics::ColorRgb565> bg_color) noexcept {
    background_override_ = bg_color;
    invalidate();
  }

  [[nodiscard]] bool add_child(Widget* child_widget, std::uint8_t flex_weight = 0U) noexcept {
    if (child_widget == nullptr || child_count_ >= kMaxChildren) {
      return false;
    }
    child_widget->set_parent(this);
    children_[child_count_++] = ChildSlot{child_widget, flex_weight};
    invalidate();
    return true;
  }

  void clear_children() noexcept {
    detach_all_parent_links();
    child_count_ = 0U;
    active_child_index_ = 0U;
    touch_capture_child_ = nullptr;
    invalidate();
  }

  [[nodiscard]] std::span<const ChildSlot> children() const noexcept {
    return std::span<const ChildSlot>{children_.data(), child_count_};
  }

  [[nodiscard]] std::size_t active_child_index() const noexcept { return active_child_index_; }

  bool set_active_child_index(std::size_t idx) noexcept {
    if (idx >= child_count_ || children_[idx].widget == nullptr ||
        !is_child_interactive(children_[idx].widget)) {
      return false;
    }
    active_child_index_ = idx;
    if (is_focused() || has_focused_descendant()) {
      for (std::size_t i = 0U; i < child_count_; ++i) {
        if (i != idx && children_[i].widget != nullptr) {
          children_[i].widget->clear_subtree_focus();
        }
      }
      children_[idx].widget->assign_focus_state(true);
    }
    return true;
  }

  void collect_dirty_regions(graphics::DirtyRegionBatch& out_batch) const noexcept override {
    Widget::collect_dirty_regions(out_batch);
    if (!is_visible()) {
      return;
    }
    for (std::size_t i = 0U; i < child_count_; ++i) {
      const Widget* child = children_[i].widget;
      if (child != nullptr) {
        child->collect_dirty_regions(out_batch);
      }
    }
  }

  void clear_tree_dirty() noexcept override {
    clear_dirty();
    for (std::size_t i = 0U; i < child_count_; ++i) {
      if (children_[i].widget != nullptr) {
        children_[i].widget->clear_tree_dirty();
      }
    }
  }

  [[nodiscard]] bool has_focused_descendant() const noexcept override {
    if (is_focused()) {
      return true;
    }
    for (std::size_t i = 0U; i < child_count_; ++i) {
      const Widget* child = children_[i].widget;
      if (child != nullptr && child->is_visible() && child->has_focused_descendant()) {
        return true;
      }
    }
    return false;
  }

  void clear_subtree_focus() noexcept override {
    assign_focus_state(false);
    for (std::size_t i = 0U; i < child_count_; ++i) {
      if (children_[i].widget != nullptr) {
        children_[i].widget->clear_subtree_focus();
      }
    }
  }

  void notify_descendant_focused(Widget* direct_child) noexcept override {
    for (std::size_t i = 0U; i < child_count_; ++i) {
      if (children_[i].widget == direct_child) {
        active_child_index_ = i;
        for (std::size_t j = 0U; j < child_count_; ++j) {
          if (j != i && children_[j].widget != nullptr) {
            children_[j].widget->clear_subtree_focus();
          }
        }
        return;
      }
    }
  }

  [[nodiscard]] bool captures_text_input() const noexcept override {
    if (!is_visible() || !is_enabled()) {
      return false;
    }
    if (const Widget* active = active_focus_child();
        active != nullptr && active->captures_text_input()) {
      return true;
    }
    for (std::size_t i = 0U; i < child_count_; ++i) {
      const Widget* child = children_[i].widget;
      if (child != nullptr && child->is_visible() && child->is_enabled() &&
          child->captures_text_input()) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] graphics::Size measure(BoxConstraints constraints,
                                       const ThemeTokens& theme) noexcept override {
    const BoxConstraints inner_c = constraints.deflate(padding_);
    std::uint32_t main_sum = 0U;
    std::uint16_t cross_max = 0U;
    std::size_t vis_count = 0U;

    for (std::size_t i = 0U; i < child_count_; ++i) {
      Widget* child = children_[i].widget;
      if (child == nullptr || !child->is_visible()) {
        continue;
      }
      ++vis_count;
      const graphics::Size sz = child->measure(BoxConstraints::loose(inner_c.biggest()), theme);
      if (direction_ == StackDirection::Vertical) {
        main_sum += sz.height;
        if (sz.width > cross_max) {
          cross_max = sz.width;
        }
      } else {
        main_sum += sz.width;
        if (sz.height > cross_max) {
          cross_max = sz.height;
        }
      }
    }

    if (vis_count > 1U) {
      main_sum += static_cast<std::uint32_t>(vis_count - 1U) * gap_px_;
    }
    const auto clamped_main =
        static_cast<std::uint16_t>((main_sum > 0xFFFFU) ? 0xFFFFU : main_sum);
    const graphics::Size content_sz = (direction_ == StackDirection::Vertical)
                                          ? graphics::Size{cross_max, clamped_main}
                                          : graphics::Size{clamped_main, cross_max};
    return constraints.constrain(padding_.inflate_size(content_sz));
  }

  void layout(graphics::Rectangle assigned_bounds, const ThemeTokens& theme) noexcept override {
    Widget::layout(assigned_bounds, theme);
    const graphics::Rectangle content_area = padding_.deflate_rect(assigned_bounds);

    std::array<FlexItemInput, kMaxChildren> inputs{};
    std::array<graphics::Rectangle, kMaxChildren> solved{};

    for (std::size_t i = 0U; i < child_count_; ++i) {
      Widget* child = children_[i].widget;
      if (child == nullptr || !child->is_visible()) {
        inputs[i].visible = false;
        continue;
      }
      inputs[i].visible = true;
      inputs[i].flex_weight = children_[i].flex_weight;
      if (children_[i].flex_weight == 0U) {
        inputs[i].measured_size =
            child->measure(BoxConstraints::loose(content_area.extent()), theme);
      } else {
        inputs[i].measured_size = graphics::Size{content_area.width, content_area.height};
      }
    }

    LayoutSolver::solve_stack(
        content_area, direction_, gap_px_, cross_align_,
        std::span<const FlexItemInput>{inputs.data(), child_count_},
        std::span<graphics::Rectangle>{solved.data(), child_count_});

    for (std::size_t i = 0U; i < child_count_; ++i) {
      if (children_[i].widget != nullptr && children_[i].widget->is_visible()) {
        children_[i].widget->layout(solved[i], theme);
      }
    }
  }

  void paint(graphics::Painter& painter, const ThemeTokens& theme) noexcept override {
    if (!is_visible() || bounds().is_empty()) {
      return;
    }
    graphics::Painter::ScopedClip clip_guard{painter, bounds()};
    if (!clip_guard.is_visible()) {
      return;
    }
    painter.fill_rect(
        bounds(),
        background_override_.has_value() ? background_override_.value() : theme.colors.surface);
    for (std::size_t i = 0U; i < child_count_; ++i) {
      Widget* child = children_[i].widget;
      if (child != nullptr && child->is_visible() &&
          child->bounds().intersects(painter.current_clip())) {
        child->paint(painter, theme);
      }
    }
  }

  [[nodiscard]] EventOutcome on_key_event(const input::KeyboardEvent& event) noexcept override {
    if (!is_visible() || !is_enabled() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    if (Widget* target = active_focus_child(); target != nullptr) {
      if (!target->has_focused_descendant() && is_focused()) {
        target->assign_focus_state(true);
      }
      const EventOutcome res = target->on_key_event(event);
      if (res != EventOutcome::Ignored) {
        return res;
      }
    }
    if (is_focused()) {
      return step_child_focus_for_key(event);
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] EventOutcome on_trackball_event(
      const input::TrackballEvent& event) noexcept override {
    if (!is_visible() || !is_enabled() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    if (Widget* target = active_focus_child(); target != nullptr) {
      if (!target->has_focused_descendant() && is_focused()) {
        target->assign_focus_state(true);
      }
      const EventOutcome res = target->on_trackball_event(event);
      if (res != EventOutcome::Ignored) {
        return res;
      }
    }
    if (is_focused()) {
      return step_child_focus_for_trackball(event);
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] EventOutcome on_ancestor_key_event(const input::KeyboardEvent& event,
                                                   Widget* /*origin_child*/) noexcept override {
    if (!is_visible() || !is_enabled() || !is_focused()) {
      return EventOutcome::Ignored;
    }
    return step_child_focus_for_key(event);
  }

  [[nodiscard]] EventOutcome on_ancestor_trackball_event(
      const input::TrackballEvent& event, Widget* /*origin_child*/) noexcept override {
    if (!is_visible() || !is_enabled() || !is_focused()) {
      return EventOutcome::Ignored;
    }
    return step_child_focus_for_trackball(event);
  }

  [[nodiscard]] Widget* hit_test_touch_target(graphics::Point screen_pt) noexcept override {
    if (!is_visible() || !is_enabled() || !bounds().contains(screen_pt)) {
      return nullptr;
    }
    for (std::size_t i = child_count_; i > 0U; --i) {
      Widget* child = children_[i - 1U].widget;
      if (child != nullptr) {
        if (Widget* hit = child->hit_test_touch_target(screen_pt); hit != nullptr) {
          return hit;
        }
      }
    }
    return nullptr;
  }

  [[nodiscard]] EventOutcome on_touch_event(const input::TouchEvent& event) noexcept override {
    if (!is_visible() || !is_enabled() || event.woke_from_sleep) {
      touch_capture_child_ = nullptr;
      return EventOutcome::Ignored;
    }
    const auto primary = event.primary_contact();
    if (!primary.has_value()) {
      touch_capture_child_ = nullptr;
      return EventOutcome::Ignored;
    }

    if (primary.value().phase == input::TouchPhase::Began) {
      touch_capture_child_ = nullptr;
      if (!bounds().contains(primary.value().position)) {
        return EventOutcome::Ignored;
      }
      for (std::size_t i = child_count_; i > 0U; --i) {
        const std::size_t slot_idx = i - 1U;
        Widget* child = children_[slot_idx].widget;
        if (child != nullptr && child->is_visible() && child->is_enabled() &&
            child->bounds().contains(primary.value().position)) {
          (void)set_active_child_index(slot_idx);
          const EventOutcome res = child->on_touch_event(event);
          if (res != EventOutcome::Ignored) {
            touch_capture_child_ = child;
            return res;
          }
        }
      }
      return EventOutcome::Ignored;
    }

    if (touch_capture_child_ != nullptr) {
      Widget* captured = touch_capture_child_;
      if (event.down_contact_count() == 0U ||
          primary.value().phase == input::TouchPhase::Ended ||
          primary.value().phase == input::TouchPhase::Cancelled) {
        touch_capture_child_ = nullptr;
      }
      return captured->on_touch_event(event);
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] bool on_timer_tick(foundation::MonotonicTime now) noexcept override {
    if (!is_visible()) {
      return false;
    }
    bool any_changed = false;
    for (std::size_t i = 0U; i < child_count_; ++i) {
      Widget* child = children_[i].widget;
      if (child != nullptr && child->is_visible()) {
        if (child->on_timer_tick(now)) {
          any_changed = true;
        }
      }
    }
    return any_changed;
  }

  [[nodiscard]] bool has_active_animation() const noexcept override {
    if (!is_visible()) {
      return false;
    }
    for (std::size_t i = 0U; i < child_count_; ++i) {
      const Widget* child = children_[i].widget;
      if (child != nullptr && child->is_visible() && child->has_active_animation()) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] graphics::Rectangle collect_descendant_dirty_union() const noexcept {
    graphics::DirtyRegionBatch batch{bounds()};
    collect_dirty_regions(batch);
    return batch.bounding_box();
  }

 protected:
  void on_focus_changed(bool gained_focus) noexcept override {
    if (!gained_focus) {
      for (std::size_t i = 0U; i < child_count_; ++i) {
        if (children_[i].widget != nullptr) {
          children_[i].widget->clear_subtree_focus();
        }
      }
      return;
    }
    if (Widget* target = active_focus_child(); target != nullptr) {
      for (std::size_t i = 0U; i < child_count_; ++i) {
        if (children_[i].widget != nullptr && children_[i].widget != target) {
          children_[i].widget->clear_subtree_focus();
        }
      }
      target->assign_focus_state(true);
    }
  }

 private:
  constexpr void detach_all_parent_links() noexcept {
    for (std::size_t i = 0U; i < child_count_; ++i) {
      if (children_[i].widget != nullptr && children_[i].widget->parent() == this) {
        children_[i].widget->set_parent(nullptr);
      }
    }
  }

  constexpr void rebind_all_parent_links() noexcept {
    for (std::size_t i = 0U; i < child_count_; ++i) {
      if (children_[i].widget != nullptr) {
        children_[i].widget->set_parent(this);
      }
    }
  }

  [[nodiscard]] static bool is_child_interactive(const Widget* child) noexcept {
    return child != nullptr && child->is_visible() && child->is_enabled() &&
           (child->is_focusable() || child->kind() == WidgetKind::Container ||
            child->kind() == WidgetKind::SplitPane);
  }

  [[nodiscard]] Widget* active_focus_child() const noexcept {
    for (std::size_t i = 0U; i < child_count_; ++i) {
      Widget* child = children_[i].widget;
      if (is_child_interactive(child) && child->has_focused_descendant()) {
        return child;
      }
    }
    if (active_child_index_ < child_count_ &&
        is_child_interactive(children_[active_child_index_].widget)) {
      return children_[active_child_index_].widget;
    }
    for (std::size_t i = 0U; i < child_count_; ++i) {
      if (is_child_interactive(children_[i].widget)) {
        return children_[i].widget;
      }
    }
    return nullptr;
  }

  [[nodiscard]] bool step_active_child(int delta, bool wrap) noexcept {
    if (child_count_ <= 1U) {
      return false;
    }
    std::size_t cur = active_child_index_;
    if (cur >= child_count_) {
      cur = 0U;
    }
    for (std::size_t step = 1U; step < child_count_; ++step) {
      std::size_t candidate = 0U;
      if (delta > 0) {
        if (!wrap && (cur + step) >= child_count_) {
          return false;
        }
        candidate = (cur + step) % child_count_;
      } else {
        if (!wrap && step > cur) {
          return false;
        }
        candidate = (cur + child_count_ - step) % child_count_;
      }
      if (is_child_interactive(children_[candidate].widget)) {
        return set_active_child_index(candidate);
      }
    }
    return false;
  }

  [[nodiscard]] EventOutcome step_child_focus_for_key(
      const input::KeyboardEvent& event) noexcept {
    if (!event.is_press_or_repeat()) {
      return EventOutcome::Ignored;
    }
    if (event.is_press() && event.physical_key == input::PhysicalKeyCode::Tab) {
      return step_active_child(event.modifiers.is_shift_active() ? -1 : 1, true)
                 ? EventOutcome::HandledNeedsRepaint
                 : EventOutcome::Ignored;
    }
    if (direction_ == StackDirection::Vertical) {
      if (event.physical_key == input::PhysicalKeyCode::TrackballUp) {
        return step_active_child(-1, false) ? EventOutcome::HandledNeedsRepaint
                                            : EventOutcome::Ignored;
      }
      if (event.physical_key == input::PhysicalKeyCode::TrackballDown) {
        return step_active_child(1, false) ? EventOutcome::HandledNeedsRepaint
                                           : EventOutcome::Ignored;
      }
    } else {
      if (event.physical_key == input::PhysicalKeyCode::TrackballLeft && !captures_text_input()) {
        return step_active_child(-1, false) ? EventOutcome::HandledNeedsRepaint
                                            : EventOutcome::Ignored;
      }
      if (event.physical_key == input::PhysicalKeyCode::TrackballRight && !captures_text_input()) {
        return step_active_child(1, false) ? EventOutcome::HandledNeedsRepaint
                                           : EventOutcome::Ignored;
      }
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] EventOutcome step_child_focus_for_trackball(
      const input::TrackballEvent& event) noexcept {
    if (direction_ == StackDirection::Vertical && event.delta_y != 0) {
      return step_active_child((event.delta_y > 0) ? 1 : -1, false)
                 ? EventOutcome::HandledNeedsRepaint
                 : EventOutcome::Ignored;
    }
    if (direction_ == StackDirection::Horizontal && event.delta_x != 0 && !captures_text_input()) {
      return step_active_child((event.delta_x > 0) ? 1 : -1, false)
                 ? EventOutcome::HandledNeedsRepaint
                 : EventOutcome::Ignored;
    }
    return EventOutcome::Ignored;
  }

  StackDirection direction_{StackDirection::Vertical};
  std::uint8_t gap_px_{0U};
  EdgeInsets padding_{};
  CrossAxisAlignment cross_align_{CrossAxisAlignment::Stretch};
  foundation::Optional<graphics::ColorRgb565> background_override_{foundation::kNullOpt};
  std::array<ChildSlot, kMaxChildren> children_{};
  std::size_t child_count_{0U};
  std::size_t active_child_index_{0U};
  Widget* touch_capture_child_{nullptr};
};

using VerticalStack = Container;
using HorizontalStack = Container;

}  // namespace gbx::api::user_interface
