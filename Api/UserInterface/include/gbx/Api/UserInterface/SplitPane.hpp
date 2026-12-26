/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   SplitPane.hpp
 *
 * Dual-region horizontal or vertical split container with configurable divider.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstdint>
#include <utility>

#include "gbx/Api/Graphics/DirtyRegionBatch.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"

namespace gbx::api::user_interface {

enum class ActiveSplitSide : std::uint8_t {
  MasterLeft = 0U,
  DetailRight = 1U,
};

// Nokia E90 Communicator horizontal master-detail split pane (`320 px` divided by default into
// `112 px` left master folder/contact/node list + `1 px` crisp border + `207 px` right conversation
// or Markdown preview pane). Supports collapsible full-width detail mode and `Tab` / `Alt+Left/Right`
// keyboard pane switching.
class SplitPane : public Widget {
 public:
  explicit SplitPane(WidgetId widget_id = WidgetId{31U}, Widget* master_pane = nullptr,
                     Widget* detail_pane = nullptr, std::uint16_t master_width_px = 112U) noexcept
      : Widget(widget_id, WidgetKind::SplitPane,
               WidgetStateFlag::Visible | WidgetStateFlag::Enabled | WidgetStateFlag::Focusable),
        master_(master_pane),
        detail_(detail_pane),
        master_width_px_(master_width_px) {
    if (master_ != nullptr) {
      master_->set_parent(this);
    }
    if (detail_ != nullptr) {
      detail_->set_parent(this);
    }
  }

  SplitPane(const SplitPane&) = delete;
  SplitPane& operator=(const SplitPane&) = delete;

  SplitPane(SplitPane&& other) noexcept
      : Widget(std::move(other)),
        master_(std::exchange(other.master_, nullptr)),
        detail_(std::exchange(other.detail_, nullptr)),
        touch_capture_pane_(std::exchange(other.touch_capture_pane_, nullptr)),
        master_width_px_(other.master_width_px_),
        divider_x_(other.divider_x_),
        active_side_(other.active_side_),
        master_collapsed_(other.master_collapsed_) {
    if (master_ != nullptr) {
      master_->set_parent(this);
    }
    if (detail_ != nullptr) {
      detail_->set_parent(this);
    }
  }

  SplitPane& operator=(SplitPane&& other) noexcept {
    if (this != &other) {
      if (master_ != nullptr && master_->parent() == this) {
        master_->set_parent(nullptr);
      }
      if (detail_ != nullptr && detail_->parent() == this) {
        detail_->set_parent(nullptr);
      }
      Widget::operator=(std::move(other));
      master_ = std::exchange(other.master_, nullptr);
      detail_ = std::exchange(other.detail_, nullptr);
      touch_capture_pane_ = std::exchange(other.touch_capture_pane_, nullptr);
      master_width_px_ = other.master_width_px_;
      divider_x_ = other.divider_x_;
      active_side_ = other.active_side_;
      master_collapsed_ = other.master_collapsed_;
      if (master_ != nullptr) {
        master_->set_parent(this);
      }
      if (detail_ != nullptr) {
        detail_->set_parent(this);
      }
    }
    return *this;
  }

  ~SplitPane() noexcept override {
    if (master_ != nullptr && master_->parent() == this) {
      master_->set_parent(nullptr);
    }
    if (detail_ != nullptr && detail_->parent() == this) {
      detail_->set_parent(nullptr);
    }
  }

  void set_panes(Widget* master_pane, Widget* detail_pane) noexcept {
    if (master_ != nullptr && master_ != master_pane && master_->parent() == this) {
      master_->set_parent(nullptr);
    }
    if (detail_ != nullptr && detail_ != detail_pane && detail_->parent() == this) {
      detail_->set_parent(nullptr);
    }
    master_ = master_pane;
    detail_ = detail_pane;
    if (master_ != nullptr) {
      master_->set_parent(this);
    }
    if (detail_ != nullptr) {
      detail_->set_parent(this);
    }
    touch_capture_pane_ = nullptr;
    invalidate();
  }

  [[nodiscard]] Widget* master_pane() const noexcept { return master_; }
  [[nodiscard]] Widget* detail_pane() const noexcept { return detail_; }
  [[nodiscard]] Widget* active_pane() const noexcept { return active_child(); }

  void set_master_width_px(std::uint16_t width_px) noexcept {
    master_width_px_ = width_px;
    invalidate();
  }
  [[nodiscard]] std::uint16_t master_width_px() const noexcept { return master_width_px_; }

  void set_master_collapsed(bool collapsed) noexcept {
    if (master_collapsed_ != collapsed) {
      master_collapsed_ = collapsed;
      if (collapsed) {
        active_side_ = ActiveSplitSide::DetailRight;
      }
      sync_child_focus();
      invalidate();
    }
  }
  [[nodiscard]] bool is_master_collapsed() const noexcept { return master_collapsed_; }

  [[nodiscard]] ActiveSplitSide active_side() const noexcept { return active_side_; }

  void set_active_side(ActiveSplitSide side) noexcept {
    if (master_collapsed_ && side == ActiveSplitSide::MasterLeft) {
      return;
    }
    if (active_side_ != side) {
      active_side_ = side;
      if (active_side_ == ActiveSplitSide::MasterLeft && detail_ != nullptr) {
        detail_->clear_subtree_focus();
      } else if (active_side_ == ActiveSplitSide::DetailRight && master_ != nullptr) {
        master_->clear_subtree_focus();
      }
      sync_child_focus();
      invalidate();
    }
  }

  void toggle_active_side() noexcept {
    set_active_side((active_side_ == ActiveSplitSide::MasterLeft) ? ActiveSplitSide::DetailRight
                                                                  : ActiveSplitSide::MasterLeft);
  }

  void collect_dirty_regions(graphics::DirtyRegionBatch& out_batch) const noexcept override {
    Widget::collect_dirty_regions(out_batch);
    if (!is_visible()) {
      return;
    }
    if (!master_collapsed_ && master_ != nullptr) {
      master_->collect_dirty_regions(out_batch);
    }
    if (detail_ != nullptr) {
      detail_->collect_dirty_regions(out_batch);
    }
  }

  void clear_tree_dirty() noexcept override {
    clear_dirty();
    if (master_ != nullptr) {
      master_->clear_tree_dirty();
    }
    if (detail_ != nullptr) {
      detail_->clear_tree_dirty();
    }
  }

  [[nodiscard]] bool has_focused_descendant() const noexcept override {
    if (is_focused()) {
      return true;
    }
    if (!master_collapsed_ && master_ != nullptr && master_->has_focused_descendant()) {
      return true;
    }
    return detail_ != nullptr && detail_->has_focused_descendant();
  }

  void clear_subtree_focus() noexcept override {
    assign_focus_state(false);
    if (master_ != nullptr) {
      master_->clear_subtree_focus();
    }
    if (detail_ != nullptr) {
      detail_->clear_subtree_focus();
    }
  }

  void notify_descendant_focused(Widget* direct_child) noexcept override {
    if (direct_child == master_ && !master_collapsed_) {
      if (active_side_ != ActiveSplitSide::MasterLeft) {
        active_side_ = ActiveSplitSide::MasterLeft;
        invalidate();
      }
      if (detail_ != nullptr) {
        detail_->clear_subtree_focus();
      }
    } else if (direct_child == detail_) {
      if (active_side_ != ActiveSplitSide::DetailRight) {
        active_side_ = ActiveSplitSide::DetailRight;
        invalidate();
      }
      if (master_ != nullptr) {
        master_->clear_subtree_focus();
      }
    }
  }

  [[nodiscard]] bool captures_text_input() const noexcept override {
    const Widget* active = active_child();
    return (active != nullptr) ? active->captures_text_input() : false;
  }

  void layout(graphics::Rectangle assigned_bounds, const ThemeTokens& theme) noexcept override {
    Widget::layout(assigned_bounds, theme);
    if (master_collapsed_ || master_ == nullptr) {
      divider_x_ = assigned_bounds.x;
      if (detail_ != nullptr) {
        detail_->layout(assigned_bounds, theme);
      }
      sync_child_focus();
      return;
    }

    const std::uint16_t target_master_w =
        (master_width_px_ > 0U) ? master_width_px_ : theme.geometry.split_pane_master_width_px;
    const std::uint16_t clamped_master_w =
        (target_master_w + 16U < assigned_bounds.width)
            ? target_master_w
            : static_cast<std::uint16_t>(assigned_bounds.width / 2U);

    graphics::Rectangle remaining = assigned_bounds;
    const graphics::Rectangle left_rect = remaining.take_left(clamped_master_w);
    const graphics::Rectangle divider_rect = remaining.take_left(1U);
    divider_x_ = divider_rect.x;

    master_->layout(left_rect, theme);
    if (detail_ != nullptr) {
      detail_->layout(remaining, theme);
    }
    sync_child_focus();
  }

  void paint(graphics::Painter& painter, const ThemeTokens& theme) noexcept override {
    if (!is_visible() || bounds().is_empty()) {
      return;
    }
    graphics::Painter::ScopedClip clip{painter, bounds()};
    if (!clip.is_visible()) {
      return;
    }

    if (!master_collapsed_ && master_ != nullptr && master_->is_visible()) {
      if (master_->bounds().intersects(painter.current_clip())) {
        master_->paint(painter, theme);
      }
      painter.draw_vline(graphics::Point{divider_x_, bounds().y}, bounds().height,
                         theme.colors.border);
    }
    if (detail_ != nullptr && detail_->is_visible() &&
        detail_->bounds().intersects(painter.current_clip())) {
      detail_->paint(painter, theme);
    }
  }

  [[nodiscard]] EventOutcome on_key_event(const input::KeyboardEvent& event) noexcept override {
    if (!is_enabled() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    if (event.is_press() && !master_collapsed_) {
      if (event.physical_key == input::PhysicalKeyCode::Tab ||
          (event.modifiers.is_alt_active() &&
           (event.physical_key == input::PhysicalKeyCode::TrackballLeft ||
            event.physical_key == input::PhysicalKeyCode::TrackballRight))) {
        if (event.physical_key == input::PhysicalKeyCode::TrackballLeft) {
          set_active_side(ActiveSplitSide::MasterLeft);
        } else if (event.physical_key == input::PhysicalKeyCode::TrackballRight) {
          set_active_side(ActiveSplitSide::DetailRight);
        } else {
          toggle_active_side();
        }
        return EventOutcome::HandledNeedsRepaint;
      }
    }

    if (Widget* target = active_child(); target != nullptr && target->is_enabled()) {
      const EventOutcome res = target->on_key_event(event);
      if (res != EventOutcome::Ignored) {
        return res;
      }
    }

    // Horizontal trackball pulse not consumed by child switches master <-> detail naturally.
    return handle_unhandled_pane_switch_key(event);
  }

  [[nodiscard]] EventOutcome on_trackball_event(
      const input::TrackballEvent& event) noexcept override {
    if (!is_enabled() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    if (Widget* target = active_child(); target != nullptr && target->is_enabled()) {
      const EventOutcome res = target->on_trackball_event(event);
      if (res != EventOutcome::Ignored) {
        return res;
      }
    }
    return handle_unhandled_pane_switch_trackball(event);
  }

  [[nodiscard]] EventOutcome on_ancestor_key_event(const input::KeyboardEvent& event,
                                                   Widget* /*origin_child*/) noexcept override {
    if (!is_enabled() || event.woke_from_sleep || master_collapsed_) {
      return EventOutcome::Ignored;
    }
    if (event.is_press() && event.modifiers.is_alt_active() &&
        (event.physical_key == input::PhysicalKeyCode::TrackballLeft ||
         event.physical_key == input::PhysicalKeyCode::TrackballRight)) {
      const ActiveSplitSide target_side =
          (event.physical_key == input::PhysicalKeyCode::TrackballLeft)
              ? ActiveSplitSide::MasterLeft
              : ActiveSplitSide::DetailRight;
      if (active_side_ != target_side) {
        set_active_side(target_side);
        return EventOutcome::HandledNeedsRepaint;
      }
      return EventOutcome::Handled;
    }
    return handle_unhandled_pane_switch_key(event);
  }

  [[nodiscard]] EventOutcome on_ancestor_trackball_event(
      const input::TrackballEvent& event, Widget* /*origin_child*/) noexcept override {
    if (!is_enabled() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    return handle_unhandled_pane_switch_trackball(event);
  }

  [[nodiscard]] Widget* hit_test_touch_target(graphics::Point screen_pt) noexcept override {
    if (!is_visible() || !is_enabled() || !bounds().contains(screen_pt)) {
      return nullptr;
    }
    if (!master_collapsed_ && master_ != nullptr && master_->bounds().contains(screen_pt)) {
      if (Widget* hit = master_->hit_test_touch_target(screen_pt); hit != nullptr) {
        return hit;
      }
    }
    if (detail_ != nullptr && detail_->bounds().contains(screen_pt)) {
      if (Widget* hit = detail_->hit_test_touch_target(screen_pt); hit != nullptr) {
        return hit;
      }
    }
    return nullptr;
  }

  [[nodiscard]] EventOutcome on_touch_event(const input::TouchEvent& event) noexcept override {
    const auto primary = event.primary_contact();
    if (!is_enabled() || event.woke_from_sleep || !primary.has_value()) {
      touch_capture_pane_ = nullptr;
      return EventOutcome::Ignored;
    }
    if (primary.value().phase == input::TouchPhase::Began) {
      touch_capture_pane_ = nullptr;
      if (!master_collapsed_ && master_ != nullptr &&
          master_->bounds().contains(primary.value().position)) {
        set_active_side(ActiveSplitSide::MasterLeft);
        const EventOutcome res = master_->on_touch_event(event);
        if (res != EventOutcome::Ignored) {
          touch_capture_pane_ = master_;
        }
        return res;
      }
      if (detail_ != nullptr && detail_->bounds().contains(primary.value().position)) {
        set_active_side(ActiveSplitSide::DetailRight);
        const EventOutcome res = detail_->on_touch_event(event);
        if (res != EventOutcome::Ignored) {
          touch_capture_pane_ = detail_;
        }
        return res;
      }
      return EventOutcome::Ignored;
    }

    if (touch_capture_pane_ != nullptr) {
      Widget* captured = touch_capture_pane_;
      if (event.down_contact_count() == 0U ||
          primary.value().phase == input::TouchPhase::Ended ||
          primary.value().phase == input::TouchPhase::Cancelled) {
        touch_capture_pane_ = nullptr;
      }
      return captured->on_touch_event(event);
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] bool on_timer_tick(foundation::MonotonicTime now) noexcept override {
    if (!is_visible()) {
      return false;
    }
    bool changed = false;
    if (!master_collapsed_ && master_ != nullptr && master_->is_visible()) {
      if (master_->on_timer_tick(now)) {
        changed = true;
      }
    }
    if (detail_ != nullptr && detail_->is_visible()) {
      if (detail_->on_timer_tick(now)) {
        changed = true;
      }
    }
    return changed;
  }

  [[nodiscard]] bool has_active_animation() const noexcept override {
    if (!is_visible()) {
      return false;
    }
    if (!master_collapsed_ && master_ != nullptr && master_->is_visible() &&
        master_->has_active_animation()) {
      return true;
    }
    return detail_ != nullptr && detail_->is_visible() && detail_->has_active_animation();
  }

 protected:
  void on_focus_changed(bool gained_focus) noexcept override {
    if (!gained_focus) {
      if (master_ != nullptr) {
        master_->clear_subtree_focus();
      }
      if (detail_ != nullptr) {
        detail_->clear_subtree_focus();
      }
    } else {
      sync_child_focus();
    }
  }

 private:
  [[nodiscard]] EventOutcome handle_unhandled_pane_switch_key(
      const input::KeyboardEvent& event) noexcept {
    if (event.is_press() && !master_collapsed_ && !captures_text_input()) {
      if (event.physical_key == input::PhysicalKeyCode::TrackballLeft &&
          active_side_ == ActiveSplitSide::DetailRight) {
        set_active_side(ActiveSplitSide::MasterLeft);
        return EventOutcome::HandledNeedsRepaint;
      }
      if (event.physical_key == input::PhysicalKeyCode::TrackballRight &&
          active_side_ == ActiveSplitSide::MasterLeft) {
        set_active_side(ActiveSplitSide::DetailRight);
        return EventOutcome::HandledNeedsRepaint;
      }
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] EventOutcome handle_unhandled_pane_switch_trackball(
      const input::TrackballEvent& event) noexcept {
    if (!master_collapsed_ && event.delta_x != 0 && !captures_text_input()) {
      const ActiveSplitSide target_side =
          (event.delta_x < 0) ? ActiveSplitSide::MasterLeft : ActiveSplitSide::DetailRight;
      if (active_side_ != target_side) {
        set_active_side(target_side);
        return EventOutcome::HandledNeedsRepaint;
      }
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] Widget* active_child() const noexcept {
    if (master_collapsed_ || active_side_ == ActiveSplitSide::DetailRight) {
      return (detail_ != nullptr) ? detail_ : master_;
    }
    return (master_ != nullptr) ? master_ : detail_;
  }

  void sync_child_focus() noexcept {
    if (is_focused()) {
      if (master_ != nullptr) {
        if (!master_collapsed_ && active_side_ == ActiveSplitSide::MasterLeft) {
          master_->assign_focus_state(true);
        } else {
          master_->clear_subtree_focus();
        }
      }
      if (detail_ != nullptr) {
        if (master_collapsed_ || active_side_ == ActiveSplitSide::DetailRight) {
          detail_->assign_focus_state(true);
        } else {
          detail_->clear_subtree_focus();
        }
      }
    }
  }

  Widget* master_{nullptr};
  Widget* detail_{nullptr};
  Widget* touch_capture_pane_{nullptr};
  std::uint16_t master_width_px_{112U};
  std::int16_t divider_x_{112};
  ActiveSplitSide active_side_{ActiveSplitSide::MasterLeft};
  bool master_collapsed_{false};
};

}  // namespace gbx::api::user_interface
