/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   ListView.hpp
 *
 * Virtualised list view supporting keyboard scrolling, selection, and row drawing.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/Surface.hpp"
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Api/Input/GestureRecognizer.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/VirtualListModel.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::api::user_interface {

enum class ListRowDensity : std::uint8_t {
  CompactSingleLine20Px = 0U,   // High-density 18..24 px single-line rows (Files, RSS, Nodes)
  DetailedTwoLine34Px = 1U,     // DESIGN_SYSTEM.md §2 5x34 px communicator preview rows
};

struct ListViewBookmark {
  std::size_t selected_index{0U};
  std::size_t top_visible_index{0U};
  std::size_t selection_anchor_index{0U};
  bool range_selection_active{false};
};

// High-density keyboard, optical trackball, and capacitive touch navigable list widget backed by
// `IVirtualListModel` (O(1) RAM even for 10,000+ messages).
class ListView : public Widget {
 public:
  using RowActivatedCallback = foundation::InlineFunction<void(std::size_t), 32U>;
  using SelectionChangedCallback = foundation::InlineFunction<void(std::size_t), 32U>;

  explicit ListView(WidgetId widget_id = WidgetId{10U},
                    const IVirtualListModel* data_model = nullptr,
                    ListRowDensity density = ListRowDensity::DetailedTwoLine34Px) noexcept
      : Widget(widget_id, WidgetKind::ListView,
               WidgetStateFlag::Visible | WidgetStateFlag::Enabled | WidgetStateFlag::Focusable),
        model_(data_model),
        density_(density) {}

  void set_model(const IVirtualListModel* data_model) noexcept {
    model_ = data_model;
    clamp_indices_to_model();
    invalidate();
  }

  [[nodiscard]] const IVirtualListModel* model() const noexcept { return model_; }

  void set_row_density(ListRowDensity density) noexcept {
    density_ = density;
    custom_row_height_px_ = 0U;
    invalidate();
  }

  void set_custom_row_height_px(std::uint8_t row_height_px) noexcept {
    if (row_height_px >= 16U && row_height_px <= 64U) {
      custom_row_height_px_ = row_height_px;
      invalidate();
    }
  }

  void set_vim_jk_navigation_enabled(bool enabled) noexcept { vim_jk_enabled_ = enabled; }

  void set_on_row_activated(RowActivatedCallback callback) noexcept {
    on_activated_ = std::move(callback);
  }

  void set_on_selection_changed(SelectionChangedCallback callback) noexcept {
    on_selection_changed_ = std::move(callback);
  }

  [[nodiscard]] std::size_t selected_index() const noexcept { return selected_index_; }
  [[nodiscard]] std::size_t top_visible_index() const noexcept { return top_index_; }

  [[nodiscard]] ListViewBookmark save_bookmark() const noexcept {
    return ListViewBookmark{selected_index_, top_index_, anchor_index_, range_active_};
  }

  void restore_bookmark(const ListViewBookmark& saved) noexcept {
    selected_index_ = saved.selected_index;
    top_index_ = saved.top_visible_index;
    anchor_index_ = saved.selection_anchor_index;
    range_active_ = saved.range_selection_active;
    clamp_indices_to_model();
    invalidate();
  }

  [[nodiscard]] bool is_row_in_active_range(std::size_t row_idx) const noexcept {
    if (!range_active_) {
      return row_idx == selected_index_;
    }
    const std::size_t lo = (anchor_index_ <= selected_index_) ? anchor_index_ : selected_index_;
    const std::size_t hi = (anchor_index_ >= selected_index_) ? anchor_index_ : selected_index_;
    return row_idx >= lo && row_idx <= hi;
  }

  [[nodiscard]] std::uint16_t effective_row_height(const ThemeTokens& theme) const noexcept {
    if (custom_row_height_px_ > 0U) {
      return custom_row_height_px_;
    }
    return (density_ == ListRowDensity::CompactSingleLine20Px)
               ? theme.geometry.list_compact_row_height_px
               : theme.geometry.list_two_line_row_height_px;
  }

  [[nodiscard]] std::size_t visible_row_capacity() const noexcept {
    const std::uint16_t rh = cached_row_height_px_;
    if (rh == 0U || bounds().height == 0U) {
      return 1U;
    }
    const std::size_t cap = bounds().height / rh;
    return (cap > 0U) ? cap : 1U;
  }

  // Moves selection by signed `delta_rows` (`-1` up, `+1` down, `+/-N` accelerated flick),
  // invalidating ONLY the old and new row rectangles when the viewport does not scroll
  // (DESIGN_SYSTEM.md §8: "При смене фокуса обновлять старую и новую ячейки через fb_commit(rect)").
  bool move_selection_by(std::int32_t delta_rows, bool extend_range = false) noexcept {
    const std::size_t total = (model_ != nullptr) ? model_->row_count() : 0U;
    if (total == 0U || delta_rows == 0) {
      return false;
    }
    clamp_indices_to_model();
    const std::size_t old_selected = selected_index_;
    const std::size_t old_top = top_index_;

    std::int64_t candidate =
        static_cast<std::int64_t>(selected_index_) + static_cast<std::int64_t>(delta_rows);
    if (candidate < 0) {
      candidate = 0;
    } else if (static_cast<std::size_t>(candidate) >= total) {
      candidate = static_cast<std::int64_t>(total - 1U);
    }

    std::size_t target = skip_unselectable_rows(
        static_cast<std::size_t>(candidate), (delta_rows >= 0) ? 1 : -1, total);
    if (target == old_selected) {
      return false;
    }

    if (extend_range) {
      if (!range_active_) {
        anchor_index_ = old_selected;
        range_active_ = true;
      }
    } else if (range_active_) {
      range_active_ = false;
      invalidate();
    }

    selected_index_ = target;
    const std::size_t cap = visible_row_capacity();
    if (selected_index_ < top_index_) {
      top_index_ = selected_index_;
    } else if (selected_index_ >= top_index_ + cap) {
      top_index_ = (selected_index_ + 1U) - cap;
    }

    if (top_index_ != old_top || range_active_) {
      invalidate();
    } else {
      invalidate_subrect(row_screen_rect(old_selected));
      invalidate_subrect(row_screen_rect(selected_index_));
      invalidate_subrect(scrollbar_screen_rect());
    }

    if (on_selection_changed_) {
      on_selection_changed_(selected_index_);
    }
    return true;
  }

  // Produces an ST7789 hardware vertical scroll hint when this ListView spans the full 320px width.
  [[nodiscard]] graphics::HardwareVerticalScrollHint hardware_vertical_scroll_hint(
      std::uint16_t panel_height = graphics::kTDeckDisplaySize.height) const noexcept {
    graphics::HardwareVerticalScrollHint hint{};
    if (bounds().x != 0 || bounds().width != graphics::kTDeckDisplaySize.width ||
        bounds().y < 0 || bounds().bottom() > panel_height || bounds().height == 0U) {
      return hint;
    }
    hint.enabled = true;
    hint.top_fixed_rows_px = static_cast<std::uint16_t>(bounds().y);
    hint.scroll_zone_rows_px = bounds().height;
    hint.bottom_fixed_rows_px =
        static_cast<std::uint16_t>(panel_height - static_cast<std::uint16_t>(bounds().bottom()));
    const std::uint32_t pixel_off =
        static_cast<std::uint32_t>(top_index_ * cached_row_height_px_) % bounds().height;
    hint.scroll_offset_px = static_cast<std::uint16_t>(pixel_off);
    return hint;
  }

  void layout(graphics::Rectangle assigned_bounds, const ThemeTokens& theme) noexcept override {
    cached_row_height_px_ = effective_row_height(theme);
    Widget::layout(assigned_bounds, theme);
    clamp_indices_to_model();
  }

  void paint(graphics::Painter& painter, const ThemeTokens& theme) noexcept override {
    if (!is_visible() || bounds().is_empty()) {
      return;
    }
    cached_row_height_px_ = effective_row_height(theme);
    graphics::Painter::ScopedClip clip{painter, bounds()};
    if (!clip.is_visible()) {
      return;
    }

    painter.fill_rect(bounds(), theme.colors.surface);

    const std::size_t total = (model_ != nullptr) ? model_->row_count() : 0U;
    if (total == 0U) {
      paint_empty_state(painter, theme);
      return;
    }

    const std::uint16_t rh = cached_row_height_px_;
    const bool needs_scrollbar = total > visible_row_capacity();
    const std::uint16_t row_w =
        needs_scrollbar
            ? static_cast<std::uint16_t>(bounds().width - theme.geometry.scrollbar_width_px - 1U)
            : bounds().width;

    VirtualListRow row_buf{};
    const std::size_t max_vis = (bounds().height + rh - 1U) / rh;

    for (std::size_t vis = 0U; vis < max_vis; ++vis) {
      const std::size_t idx = top_index_ + vis;
      if (idx >= total) {
        break;
      }
      const graphics::Rectangle r_box{
          bounds().x,
          graphics::Point::saturate_i16(bounds().top() + static_cast<std::int32_t>(vis * rh)),
          row_w,
          rh,
      };
      if (!r_box.intersects(painter.current_clip())) {
        continue;
      }
      row_buf.reset();
      if (!model_->fetch_row(idx, row_buf)) {
        continue;
      }
      paint_single_row(painter, theme, idx, r_box, row_buf);
    }

    if (needs_scrollbar) {
      paint_scrollbar(painter, theme, total);
    }

    // DESIGN_SYSTEM.md §6: show non-blocking `"Обновление"` tag while refreshing SD/cache.
    if (model_->is_updating_in_background() && bounds().width > 88U && bounds().height > 18U) {
      const graphics::Rectangle tag{
          static_cast<std::int16_t>(bounds().right() - 86),
          static_cast<std::int16_t>(bounds().top() + 2),
          80U,
          15U,
      };
      painter.fill_rounded_rect(tag, 2U, theme.colors.surface_elevated);
      painter.stroke_rect(tag, theme.colors.border, 1U);
      (void)painter.draw_text_ellipsized(tag, theme.typography.regular, "Обновление",
                                         theme.colors.status_accent,
                                         graphics::TextEllipsisMode::None,
                                         graphics::TextAlignment::Center);
    }
  }

  [[nodiscard]] EventOutcome on_key_event(const input::KeyboardEvent& event) noexcept override {
    if (!is_enabled() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    if (event.is_release()) {
      if (is_pressed() && (event.physical_key == input::PhysicalKeyCode::Enter ||
                           event.physical_key == input::PhysicalKeyCode::TrackballClick)) {
        set_pressed(false);
        return EventOutcome::HandledNeedsRepaint;
      }
      return EventOutcome::Ignored;
    }

    const bool shift_held = event.modifiers.is_shift_active();
    if (event.physical_key == input::PhysicalKeyCode::TrackballUp ||
        (vim_jk_enabled_ && !event.modifiers.has_command_modifier() &&
         event.physical_key == input::PhysicalKeyCode::K)) {
      return move_selection_by(-1, shift_held) ? EventOutcome::HandledNeedsRepaint
                                               : EventOutcome::Handled;
    }
    if (event.physical_key == input::PhysicalKeyCode::TrackballDown ||
        (vim_jk_enabled_ && !event.modifiers.has_command_modifier() &&
         event.physical_key == input::PhysicalKeyCode::J)) {
      return move_selection_by(1, shift_held) ? EventOutcome::HandledNeedsRepaint
                                              : EventOutcome::Handled;
    }
    if (event.physical_key == input::PhysicalKeyCode::PageUp) {
      const auto step = static_cast<std::int32_t>(visible_row_capacity());
      return move_selection_by(-step, shift_held) ? EventOutcome::HandledNeedsRepaint
                                                  : EventOutcome::Handled;
    }
    if (event.physical_key == input::PhysicalKeyCode::PageDown) {
      const auto step = static_cast<std::int32_t>(visible_row_capacity());
      return move_selection_by(step, shift_held) ? EventOutcome::HandledNeedsRepaint
                                                 : EventOutcome::Handled;
    }
    if (event.is_press() && (event.physical_key == input::PhysicalKeyCode::Enter ||
                             event.physical_key == input::PhysicalKeyCode::TrackballClick)) {
      return activate_selected_row();
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] EventOutcome on_trackball_event(
      const input::TrackballEvent& event) noexcept override {
    if (!is_enabled() || event.woke_from_sleep) {
      return EventOutcome::Ignored;
    }
    if (event.is_click_press()) {
      set_pressed(true);
      return activate_selected_row();
    }
    if (event.is_click_release()) {
      set_pressed(false);
      return EventOutcome::HandledNeedsRepaint;
    }
    const std::int32_t steps =
        (event.accelerated_steps_y != 0) ? event.accelerated_steps_y : event.delta_y;
    if (steps != 0) {
      return move_selection_by(steps, event.is_range_selection())
                 ? EventOutcome::HandledNeedsRepaint
                 : EventOutcome::Handled;
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] EventOutcome on_touch_event(const input::TouchEvent& event) noexcept override {
    if (!is_visible() || !is_enabled() || event.woke_from_sleep || model_ == nullptr ||
        model_->row_count() == 0U) {
      if (event.woke_from_sleep) {
        gesture_recognizer_.reset();
      }
      return EventOutcome::Ignored;
    }
    const auto primary = event.primary_contact();
    const bool began_inside =
        primary.has_value() && primary.value().phase == input::TouchPhase::Began &&
        bounds().contains(primary.value().position);

    const input::RecognizedGesture gesture = gesture_recognizer_.feed_touch(event);
    if (const auto* tap = gesture.get_if<input::TapGesture>(); tap != nullptr) {
      if (!bounds().contains(tap->position)) {
        return EventOutcome::Ignored;
      }
      const std::uint16_t rh = (cached_row_height_px_ > 0U) ? cached_row_height_px_ : 34U;
      const std::size_t vis_offset =
          static_cast<std::size_t>(tap->position.y - bounds().top()) / rh;
      const std::size_t tapped_idx = top_index_ + vis_offset;
      if (tapped_idx < model_->row_count()) {
        VirtualListRow probe{};
        if (model_->fetch_row(tapped_idx, probe) && !probe.section_header && probe.enabled) {
          selected_index_ = tapped_idx;
          range_active_ = false;
          invalidate();
          if (on_selection_changed_) {
            on_selection_changed_(selected_index_);
          }
          return activate_selected_row();
        }
        return EventOutcome::Handled;
      }
    } else if (const auto* swipe = gesture.get_if<input::SwipeScrollGesture>(); swipe != nullptr) {
      return apply_swipe_scroll_delta(swipe->delta_y);
    }
    return began_inside ? EventOutcome::Handled : EventOutcome::Ignored;
  }

  [[nodiscard]] bool on_timer_tick(foundation::MonotonicTime now) noexcept override {
    if (!is_visible() || !gesture_recognizer_.is_kinetic_coasting()) {
      return false;
    }
    const input::RecognizedGesture gesture = gesture_recognizer_.on_timer_tick(now);
    if (const auto* swipe = gesture.get_if<input::SwipeScrollGesture>(); swipe != nullptr) {
      return apply_swipe_scroll_delta(swipe->delta_y) == EventOutcome::HandledNeedsRepaint;
    }
    return false;
  }

  [[nodiscard]] bool has_active_animation() const noexcept override {
    return is_visible() && gesture_recognizer_.is_kinetic_coasting();
  }

 private:
  [[nodiscard]] EventOutcome apply_swipe_scroll_delta(std::int16_t delta_y) noexcept {
    pixel_scroll_accumulator_ -= delta_y;
    const auto rh = static_cast<std::int32_t>((cached_row_height_px_ > 0U) ? cached_row_height_px_
                                                                           : 34U);
    if (pixel_scroll_accumulator_ >= rh || pixel_scroll_accumulator_ <= -rh) {
      const std::int32_t row_steps = pixel_scroll_accumulator_ / rh;
      pixel_scroll_accumulator_ %= rh;
      const std::size_t prev_top = top_index_;
      scroll_viewport_by(row_steps);
      return (top_index_ != prev_top) ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
    }
    return EventOutcome::Handled;
  }

  void clamp_indices_to_model() noexcept {
    const std::size_t total = (model_ != nullptr) ? model_->row_count() : 0U;
    if (total == 0U) {
      selected_index_ = 0U;
      top_index_ = 0U;
      anchor_index_ = 0U;
      range_active_ = false;
      return;
    }
    if (selected_index_ >= total) {
      selected_index_ = total - 1U;
    }
    if (top_index_ >= total) {
      top_index_ = total - 1U;
    }
    if (anchor_index_ >= total) {
      anchor_index_ = total - 1U;
    }
  }

  void scroll_viewport_by(std::int32_t delta_rows) noexcept {
    const std::size_t total = (model_ != nullptr) ? model_->row_count() : 0U;
    const std::size_t cap = visible_row_capacity();
    if (total <= cap) {
      top_index_ = 0U;
      return;
    }
    const std::size_t max_top = total - cap;
    std::int64_t next_top =
        static_cast<std::int64_t>(top_index_) + static_cast<std::int64_t>(delta_rows);
    if (next_top < 0) {
      next_top = 0;
    } else if (static_cast<std::size_t>(next_top) > max_top) {
      next_top = static_cast<std::int64_t>(max_top);
    }
    if (static_cast<std::size_t>(next_top) != top_index_) {
      top_index_ = static_cast<std::size_t>(next_top);
      invalidate();
    }
  }

  [[nodiscard]] std::size_t skip_unselectable_rows(std::size_t start_idx, int step_dir,
                                                   std::size_t total) const noexcept {
    if (model_ == nullptr) {
      return start_idx;
    }
    VirtualListRow probe{};
    std::size_t idx = start_idx;
    for (std::size_t tries = 0U; tries < total; ++tries) {
      probe.reset();
      if (model_->fetch_row(idx, probe) && !probe.section_header && probe.enabled) {
        return idx;
      }
      if (step_dir > 0) {
        if (idx + 1U >= total) {
          break;
        }
        ++idx;
      } else {
        if (idx == 0U) {
          break;
        }
        --idx;
      }
    }
    return selected_index_;
  }

  [[nodiscard]] graphics::Rectangle row_screen_rect(std::size_t row_idx) const noexcept {
    if (row_idx < top_index_) {
      return graphics::Rectangle{};
    }
    const std::size_t rel = row_idx - top_index_;
    const std::int32_t ry =
        bounds().top() + static_cast<std::int32_t>(rel * cached_row_height_px_);
    if (ry >= bounds().bottom()) {
      return graphics::Rectangle{};
    }
    return graphics::Rectangle{bounds().x, graphics::Point::saturate_i16(ry), bounds().width,
                               cached_row_height_px_};
  }

  [[nodiscard]] graphics::Rectangle scrollbar_screen_rect() const noexcept {
    return graphics::Rectangle{
        graphics::Point::saturate_i16(bounds().right() - 4),
        bounds().y,
        4U,
        bounds().height,
    };
  }

  [[nodiscard]] EventOutcome activate_selected_row() noexcept {
    if (model_ == nullptr || selected_index_ >= model_->row_count()) {
      return EventOutcome::Ignored;
    }
    VirtualListRow row{};
    if (!model_->fetch_row(selected_index_, row) || row.section_header || !row.enabled) {
      return EventOutcome::Handled;
    }
    if (on_activated_) {
      on_activated_(selected_index_);
    }
    return EventOutcome::HandledNeedsRepaint;
  }

  void paint_empty_state(graphics::Painter& painter, const ThemeTokens& theme) const noexcept {
    const std::string_view reason =
        (model_ != nullptr) ? model_->empty_reason() : std::string_view{"Список пуст"};
    const std::string_view hint =
        (model_ != nullptr) ? model_->empty_action_prompt() : std::string_view{};
    const graphics::Rectangle mid{
        static_cast<std::int16_t>(bounds().x + 12),
        static_cast<std::int16_t>(bounds().y + (bounds().height / 2U) - 18),
        static_cast<std::uint16_t>((bounds().width > 24U) ? (bounds().width - 24U) : 0U),
        18U,
    };
    (void)painter.draw_text_ellipsized(mid, theme.typography.bold, reason, theme.colors.text_muted,
                                       graphics::TextEllipsisMode::End,
                                       graphics::TextAlignment::Center);
    if (!hint.empty()) {
      const graphics::Rectangle sub = mid.translated(0, 20);
      (void)painter.draw_text_ellipsized(sub, theme.typography.regular, hint,
                                         theme.colors.accent_link, graphics::TextEllipsisMode::End,
                                         graphics::TextAlignment::Center);
    }
  }

  void paint_single_row(graphics::Painter& painter, const ThemeTokens& theme, std::size_t idx,
                        const graphics::Rectangle& r_box,
                        const VirtualListRow& row) const noexcept {
    if (row.section_header) {
      painter.fill_rect(r_box, theme.colors.surface_elevated);
      painter.draw_hline(
          graphics::Point{r_box.x, static_cast<std::int16_t>(r_box.bottom() - 1)}, r_box.width,
          theme.colors.border);
      (void)painter.draw_text_ellipsized(r_box.inset(8, 0), theme.typography.bold,
                                         row.title.view(), theme.colors.text_muted);
      return;
    }

    const bool row_selected = is_focused() && (idx == selected_index_);
    const bool in_range = range_active_ && is_row_in_active_range(idx);

    if (row_selected) {
      painter.draw_focus_cursor(r_box, theme.colors.focus_border, theme.colors.focus_fill_top,
                                theme.colors.focus_fill_bottom, theme.colors.focus_glint,
                                is_pressed());
    } else {
      if (in_range) {
        painter.fill_rect(r_box, theme.colors.surface_elevated);
      }
      // Subtle 1px row divider (`DESIGN_SYSTEM.md` §5).
      painter.draw_hline(
          graphics::Point{r_box.x, static_cast<std::int16_t>(r_box.bottom() - 1)}, r_box.width,
          theme.colors.border);
    }

    const graphics::ColorRgb565 primary_fg =
        row_selected ? theme.colors.focus_text
                     : (row.enabled ? theme.colors.text_primary : theme.colors.text_disabled);
    const graphics::ColorRgb565 secondary_fg =
        row_selected ? theme.colors.focus_text
                     : (row.enabled ? theme.colors.text_muted : theme.colors.text_disabled);

    std::int16_t content_left =
        static_cast<std::int16_t>(r_box.x + theme.geometry.list_horizontal_padding_px);

    // Composable leading slots: 1-bit icon (`x = 40` text start per DESIGN_SYSTEM.md §2),
    // persistent selection/favorite checkmark (`✓` per §5), and unread indicator dot.
    if (!row.icon_mask_1bit.empty()) {
      const auto icon_y = static_cast<std::int16_t>(
          r_box.y + ((r_box.height > row.icon_extent.height)
                         ? ((r_box.height - row.icon_extent.height) / 2U)
                         : 0U));
      painter.draw_icon_1bit(graphics::Point{content_left, icon_y}, row.icon_mask_1bit,
                             row.icon_extent, primary_fg);
      content_left =
          static_cast<std::int16_t>(r_box.x + theme.geometry.list_icon_text_offset_x_px);
    }
    if (row.checked) {
      const auto check_y = static_cast<std::int16_t>(
          (r_box.height >= 30U && !row.subtitle.empty())
              ? (r_box.y + 2)
              : (r_box.y + ((r_box.height > theme.typography.bold.line_height())
                                ? ((r_box.height - theme.typography.bold.line_height()) / 2U)
                                : 0U)));
      (void)painter.draw_text(
          graphics::Point{content_left, check_y}, theme.typography.bold, "✓",
          row_selected ? theme.colors.focus_text : theme.colors.status_ready);
      content_left = static_cast<std::int16_t>(content_left + 11);
    }
    if (row.unread_dot) {
      const auto dot_y = static_cast<std::int16_t>(
          (r_box.height >= 30U && !row.subtitle.empty()) ? (r_box.y + 8)
                                                         : (r_box.y + (r_box.height / 2U) - 2));
      painter.fill_rect(graphics::Rectangle{content_left, dot_y, 4U, 4U},
                        row_selected ? theme.colors.focus_text : theme.colors.unread_badge_fill);
      content_left = static_cast<std::int16_t>(content_left + 8);
    }

    const std::int16_t right_pad =
        static_cast<std::int16_t>(theme.geometry.list_trailing_right_padding_px());
    std::int16_t right_cursor = static_cast<std::int16_t>(r_box.right() - right_pad);

    // Unread count red badge (`99+` expansion per `DESIGN_SYSTEM.md` §6).
    if (row.unread_count > 0U) {
      foundation::StaticString<7U> cnt_str{};
      if (row.unread_count > 99U) {
        (void)cnt_str.assign("99+");
      } else {
        (void)cnt_str.append_unsigned(row.unread_count);
      }
      const std::uint16_t badge_w =
          (row.unread_count > 99U) ? 26U : ((row.unread_count > 9U) ? 20U : 14U);
      right_cursor = static_cast<std::int16_t>(right_cursor - static_cast<std::int16_t>(badge_w));
      const graphics::Rectangle pill{right_cursor, static_cast<std::int16_t>(r_box.y + 3), badge_w,
                                     14U};
      painter.fill_rounded_rect(pill, 2U, theme.colors.unread_badge_fill);
      (void)painter.draw_text_ellipsized(pill, theme.typography.bold, cnt_str.view(),
                                         theme.colors.unread_badge_text,
                                         graphics::TextEllipsisMode::None,
                                         graphics::TextAlignment::Center);
      right_cursor = static_cast<std::int16_t>(right_cursor - 4);
    }

    // Right-aligned metadata (`x = 313` in DESIGN_SYSTEM.md §2).
    if (!row.trailing_metadata.empty()) {
      const graphics::TextMeasurement meta_m = graphics::TextShaper::measure_single_line(
          theme.typography.regular, row.trailing_metadata.view(), 96U);
      const std::uint16_t meta_w = static_cast<std::uint16_t>(meta_m.width_px + 2U);
      right_cursor = static_cast<std::int16_t>(right_cursor - static_cast<std::int16_t>(meta_w));
      const graphics::Rectangle meta_box{right_cursor, static_cast<std::int16_t>(r_box.y + 2),
                                         meta_w, 16U};
      (void)painter.draw_text_ellipsized(meta_box, theme.typography.regular,
                                         row.trailing_metadata.view(), secondary_fg,
                                         graphics::TextEllipsisMode::None,
                                         graphics::TextAlignment::Right);
      right_cursor = static_cast<std::int16_t>(right_cursor - 4);
    }

    std::int16_t title_left = content_left;
    // Optional dual-LoRa / queue protocol pill (`"MC"`, `"MT"`, `"↑"`).
    if (!row.protocol_pill.empty()) {
      const std::string_view p_sv = row.protocol_pill.view();
      const graphics::TextMeasurement pm =
          graphics::TextShaper::measure_single_line(theme.typography.bold, p_sv, 42U);
      const std::uint16_t pw = static_cast<std::uint16_t>(
          (pm.width_px + 6U < 16U) ? 16U : ((pm.width_px + 6U > 48U) ? 48U : (pm.width_px + 6U)));
      if (right_cursor > static_cast<std::int32_t>(title_left) + static_cast<std::int32_t>(pw) + 8) {
        graphics::ColorRgb565 pill_bg = theme.colors.status_accent;
        graphics::ColorRgb565 pill_fg = graphics::colors::kBlack;
        if (p_sv == "MC") {
          pill_bg = theme.colors.meshcore_badge_fill;
          pill_fg = theme.colors.meshcore_badge_text;
        } else if (p_sv == "MT") {
          pill_bg = theme.colors.meshtastic_badge_fill;
          pill_fg = theme.colors.meshtastic_badge_text;
        } else if (!p_sv.empty() && p_sv[0] == '!') {
          pill_bg = theme.colors.error_accent;
          pill_fg = graphics::colors::kWhite;
        }
        const auto pill_y = static_cast<std::int16_t>(
            (r_box.height >= 30U && !row.subtitle.empty())
                ? (r_box.y + 3)
                : (r_box.y + ((r_box.height > 14U) ? ((r_box.height - 14U) / 2U) : 0U)));
        const graphics::Rectangle proto_box{title_left, pill_y, pw, 14U};
        painter.fill_rounded_rect(proto_box, 2U, pill_bg);
        (void)painter.draw_text_ellipsized(proto_box, theme.typography.bold, p_sv, pill_fg,
                                           graphics::TextEllipsisMode::None,
                                           graphics::TextAlignment::Center);
        title_left = static_cast<std::int16_t>(title_left + static_cast<std::int16_t>(pw) + 4);
      }
    }

    const std::uint16_t avail_title_w =
        (right_cursor > title_left) ? static_cast<std::uint16_t>(right_cursor - title_left) : 0U;

    if (r_box.height >= 30U && !row.subtitle.empty()) {
      // Two-line communicator row (`DESIGN_SYSTEM.md` §2: line 1 at `y+2`, line 2 at `y+17`).
      const graphics::Rectangle line1{title_left, static_cast<std::int16_t>(r_box.y + 2),
                                      avail_title_w, 16U};
      const std::uint16_t sub_w =
          (r_box.right() - right_pad > content_left)
              ? static_cast<std::uint16_t>((r_box.right() - right_pad) - content_left)
              : 0U;
      const graphics::Rectangle line2{content_left, static_cast<std::int16_t>(r_box.y + 17), sub_w,
                                      16U};
      (void)painter.draw_text_ellipsized(
          line1, (row.unread_count > 0U || row.unread_dot) ? theme.typography.bold
                                                           : theme.typography.regular,
          row.title.view(), primary_fg, row.title_ellipsis, graphics::TextAlignment::Left,
          graphics::VerticalTextAlignment::Top);
      (void)painter.draw_text_ellipsized(line2, theme.typography.regular, row.subtitle.view(),
                                         secondary_fg, graphics::TextEllipsisMode::End,
                                         graphics::TextAlignment::Left,
                                         graphics::VerticalTextAlignment::Top);
    } else {
      const graphics::Rectangle single_box{title_left, r_box.y, avail_title_w, r_box.height};
      (void)painter.draw_text_ellipsized(single_box, theme.typography.regular, row.title.view(),
                                         primary_fg, row.title_ellipsis);
    }
  }

  // Renders the 3px right scrollbar with minimum 8px thumb height (`DESIGN_SYSTEM.md` §2).
  void paint_scrollbar(graphics::Painter& painter, const ThemeTokens& theme,
                       std::size_t total_rows) const noexcept {
    const std::uint8_t sb_w = theme.geometry.scrollbar_width_px;
    const graphics::Rectangle track{
        static_cast<std::int16_t>(bounds().right() - sb_w),
        bounds().y,
        sb_w,
        bounds().height,
    };
    painter.fill_rect(track, theme.colors.surface_elevated);

    const std::size_t vis = visible_row_capacity();
    const std::uint32_t raw_thumb_h =
        (static_cast<std::uint32_t>(bounds().height) * static_cast<std::uint32_t>(vis)) /
        static_cast<std::uint32_t>(total_rows);
    const std::uint16_t min_th = theme.geometry.scrollbar_min_thumb_height_px;
    const std::uint16_t thumb_h =
        (raw_thumb_h < min_th)
            ? min_th
            : ((raw_thumb_h > bounds().height) ? bounds().height
                                               : static_cast<std::uint16_t>(raw_thumb_h));

    const std::size_t max_top = (total_rows > vis) ? (total_rows - vis) : 1U;
    const std::uint32_t travel_px =
        (bounds().height > thumb_h) ? (bounds().height - thumb_h) : 0U;
    const auto thumb_offset_y = static_cast<std::int16_t>(
        (travel_px * static_cast<std::uint32_t>((top_index_ <= max_top) ? top_index_ : max_top)) /
        static_cast<std::uint32_t>(max_top));

    painter.fill_rect(
        graphics::Rectangle{track.x, static_cast<std::int16_t>(track.y + thumb_offset_y), sb_w,
                            thumb_h},
        is_focused() ? theme.colors.focus_fill_top : theme.colors.text_muted);
  }

  const IVirtualListModel* model_{nullptr};
  ListRowDensity density_{ListRowDensity::DetailedTwoLine34Px};
  std::uint8_t custom_row_height_px_{0U};
  std::uint16_t cached_row_height_px_{34U};

  std::size_t selected_index_{0U};
  std::size_t top_index_{0U};
  std::size_t anchor_index_{0U};
  bool range_active_{false};
  bool vim_jk_enabled_{true};

  std::int32_t pixel_scroll_accumulator_{0};
  input::GestureRecognizer gesture_recognizer_{};
  RowActivatedCallback on_activated_{};
  SelectionChangedCallback on_selection_changed_{};
};

}  // namespace gbx::api::user_interface
