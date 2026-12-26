/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   Window.hpp
 *
 * Top-level window container binding status bar, content root, and soft keys.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>

#include "gbx/Api/Graphics/DirtyRegionBatch.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Surface.hpp"
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Api/Graphics/TextShaper.hpp"
#include "gbx/Api/Input/InputMethodEngine.hpp"
#include "gbx/Api/Input/InputSession.hpp"
#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/KeyboardLayout.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/UserInterface/ClipboardBuffer.hpp"
#include "gbx/Api/UserInterface/Container.hpp"
#include "gbx/Api/UserInterface/FocusNavigator.hpp"
#include "gbx/Api/UserInterface/ModalDialog.hpp"
#include "gbx/Api/UserInterface/ShortcutTable.hpp"
#include "gbx/Api/UserInterface/SoftKeyBar.hpp"
#include "gbx/Api/UserInterface/SplitPane.hpp"
#include "gbx/Api/UserInterface/StatusBarModel.hpp"
#include "gbx/Api/UserInterface/SymSymbolPicker.hpp"
#include "gbx/Api/UserInterface/TabStrip.hpp"
#include "gbx/Api/UserInterface/TextField.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/ToastOverlay.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::user_interface {

// Top-level 320x240 communicator application window binding:
//   - `graphics::Surface` (double-buffered SharedMemory framebuffer + `DirtyRegionBatch`)
//   - `StatusBarModel` (18px stationary top bar)
//   - Optional 26px application title bar (reserving right metadata width first per DESIGN_SYSTEM.md §2)
//   - Optional `TabStrip` (24px communicator tab bar)
//   - Content root `Widget*` (with recursive dirty collection, ancestor event bubbling, touch target
//     capture, and kinetic touch scroll timer ticking)
//   - `SymSymbolPicker` (28-symbol hardware `Sym` grid + `Sym`-hold layer hint strip)
//   - `ModalDialog` overlay (with re-entrancy-safe `FocusNavigator` focus trapping & partial card
//     repainting without dimming `SoftKeyBar`)
//   - `ToastOverlay` (non-focus-stealing banner directly above `SoftKeyBar`)
//   - `SoftKeyBar` (22px Nokia E-series 3-slot bottom command bar)
//   - `FocusNavigator` + `ShortcutTable`
class Window {
 public:
  explicit Window(ThemeTokens initial_theme = ThemeTokens::night_obsidian_amber()) noexcept
      : theme_(initial_theme) {
    modal_.bind_window_lifecycle_hook([this](bool now_open) noexcept {
      on_modal_lifecycle_changed(now_open);
    });
    sym_picker_.set_on_symbol_selected([this](char32_t chosen_cp) noexcept {
      commit_picked_symbol(chosen_cp);
    });
    sym_picker_.set_on_dismissed([this]() noexcept {
      active_modifiers_.clear(input::KeyModifierFlag::Sym);
      active_modifiers_.clear(input::KeyModifierFlag::SymLocked);
      sync_ime_chrome_indicators();
    });
    recompute_layout();
  }

  Window(const Window&) = delete;
  Window& operator=(const Window&) = delete;

  void attach_surface(graphics::Surface* target_surface) noexcept {
    surface_ = target_surface;
    full_repaint_pending_ = true;
    recompute_layout();
  }

  [[nodiscard]] graphics::Surface* surface() const noexcept { return surface_; }

  void set_theme(const ThemeTokens& next_theme) noexcept {
    theme_ = next_theme;
    full_repaint_pending_ = true;
    recompute_layout();
  }
  [[nodiscard]] const ThemeTokens& theme() const noexcept { return theme_; }

  void set_title(std::string_view title_utf8, std::string_view right_metadata_utf8 = {}) noexcept {
    if (title_.view() != title_utf8 || title_metadata_.view() != right_metadata_utf8) {
      (void)title_.assign(title_utf8);
      (void)title_metadata_.assign(right_metadata_utf8);
      title_dirty_ = true;
    }
  }

  void set_title_bar_visible(bool show_title) noexcept {
    if (show_title_bar_ != show_title) {
      show_title_bar_ = show_title;
      full_repaint_pending_ = true;
      recompute_layout();
    }
  }

  void set_status_bar_visible(bool show_status) noexcept {
    if (status_bar_.is_visible() != show_status) {
      status_bar_.set_visible(show_status);
      full_repaint_pending_ = true;
      recompute_layout();
    }
  }

  void set_soft_key_bar_visible(bool show_soft_keys) noexcept {
    if (soft_key_bar_.is_visible() != show_soft_keys) {
      soft_key_bar_.set_visible(show_soft_keys);
      full_repaint_pending_ = true;
      recompute_layout();
    }
  }

  void set_tab_strip(TabStrip* optional_tabs) noexcept {
    tab_strip_ = optional_tabs;
    touch_capture_target_ = nullptr;
    full_repaint_pending_ = true;
    recompute_layout();
  }

  void set_content_root(Widget* root_widget) noexcept {
    if (root_widget != nullptr) {
      root_widget->set_parent(nullptr);
    }
    content_root_ = root_widget;
    touch_capture_target_ = nullptr;
    full_repaint_pending_ = true;
    recompute_layout();
    sync_ime_chrome_indicators();
  }

  [[nodiscard]] Widget* content_root() const noexcept { return content_root_; }
  [[nodiscard]] StatusBarModel& status_bar() noexcept { return status_bar_; }
  [[nodiscard]] const StatusBarModel& status_bar() const noexcept { return status_bar_; }
  [[nodiscard]] SoftKeyBar& soft_key_bar() noexcept { return soft_key_bar_; }
  [[nodiscard]] const SoftKeyBar& soft_key_bar() const noexcept { return soft_key_bar_; }
  [[nodiscard]] ModalDialog& modal_dialog() noexcept { return modal_; }
  [[nodiscard]] const ModalDialog& modal_dialog() const noexcept { return modal_; }
  [[nodiscard]] SymSymbolPicker& sym_symbol_picker() noexcept { return sym_picker_; }
  [[nodiscard]] const SymSymbolPicker& sym_symbol_picker() const noexcept { return sym_picker_; }
  [[nodiscard]] ToastOverlay& toast_overlay() noexcept { return toast_; }
  [[nodiscard]] const ToastOverlay& toast_overlay() const noexcept { return toast_; }
  [[nodiscard]] FocusNavigator& focus_navigator() noexcept { return focus_; }
  [[nodiscard]] const FocusNavigator& focus_navigator() const noexcept { return focus_; }
  [[nodiscard]] ShortcutTable& shortcuts() noexcept { return shortcuts_; }
  [[nodiscard]] const ShortcutTable& shortcuts() const noexcept { return shortcuts_; }

  void set_screen_locked(bool locked) noexcept {
    if (screen_locked_ != locked) {
      screen_locked_ = locked;
      touch_capture_target_ = nullptr;
      toast_.set_screen_locked(locked);
      if (locked) {
        sym_picker_.dismiss_silent();
        sym_picker_.set_layer_hint(false, active_layout_, false);
        active_modifiers_ = input::KeyModifiers{};
        ClipboardBuffer::scrub_zero();
        if (surface_ != nullptr && surface_->is_sensitive()) {
          surface_->scrub_sensitive_buffers();
        }
      }
      sync_ime_chrome_indicators();
      full_repaint_pending_ = true;
    }
  }
  [[nodiscard]] bool is_screen_locked() const noexcept { return screen_locked_; }

  void open_modal_dialog(std::size_t initial_selection = 0U) noexcept {
    modal_.open(initial_selection);
  }

  void close_modal_dialog() noexcept { modal_.dismiss(); }

  void open_sym_symbol_picker(std::size_t initial_index = 0U) noexcept {
    if (!modal_.is_open() && !screen_locked_) {
      touch_capture_target_ = nullptr;
      sym_picker_.open_picker(initial_index);
    }
  }

  void close_sym_symbol_picker() noexcept { sym_picker_.dismiss_picker(); }

  void recompute_layout() noexcept {
    const graphics::Rectangle screen = (surface_ != nullptr) ? surface_->local_bounds()
                                                             : theme_.geometry.screen_bounds();
    graphics::Rectangle remaining = screen;

    if (status_bar_.is_visible()) {
      const graphics::Rectangle sb_rect =
          remaining.take_top(theme_.geometry.status_bar_height_px);
      status_bar_.layout(sb_rect, theme_);
    }

    if (soft_key_bar_.is_visible()) {
      const graphics::Rectangle sk_rect =
          remaining.take_bottom(theme_.geometry.soft_key_bar_height_px);
      soft_key_bar_.layout(sk_rect, theme_);
    }

    // Modal & Sym picker dim strictly the workspace between `StatusBar` and `SoftKeyBar`
    // (`DESIGN_SYSTEM.md` §3 & §6: system bars remain un-dimmed).
    modal_.layout(remaining, theme_);
    sym_picker_.layout(remaining, theme_);

    // Non-focus-stealing toast sits immediately above `SoftKeyBar` (`DESIGN_SYSTEM.md` §6).
    const std::uint16_t toast_h =
        (theme_.geometry.toast_banner_height_px <= remaining.height)
            ? theme_.geometry.toast_banner_height_px
            : remaining.height;
    const auto toast_y =
        static_cast<std::int16_t>(remaining.bottom() - static_cast<std::int32_t>(toast_h));
    toast_.layout(graphics::Rectangle{remaining.x, toast_y, remaining.width, toast_h}, theme_);

    if (show_title_bar_) {
      title_bar_rect_ = remaining.take_top(theme_.geometry.title_header_height_px);
      title_dirty_ = true;
    } else {
      title_bar_rect_ = graphics::Rectangle{};
    }

    if (tab_strip_ != nullptr && tab_strip_->is_visible()) {
      const graphics::Rectangle tab_rect = remaining.take_top(theme_.geometry.tab_strip_height_px);
      tab_strip_->layout(tab_rect, theme_);
    }

    content_rect_ = remaining;
    if (content_root_ != nullptr) {
      content_root_->layout(content_rect_, theme_);
    }
    (void)focus_.ensure_valid_focus();
    sync_ime_chrome_indicators();
  }

  // Enforces the exact DESIGN_SYSTEM.md §5 event dispatch priority chain:
  //   1. Wake-from-sleep guard (consumes wake event without activating)
  //   2. Lock guard
  //   3. Modal dialog / Sym symbol picker trap
  //   4. Focused text editor `Sym+A/C/X/V` clipboard chords & system `ShortcutTable` chords
  //      (`Alt+1..5` TabStrip shortcuts suppressed while a text editor is active!)
  //   5. Active focused widget + ancestor bubbling (`Container` -> `SplitPane`)
  //   6. Screen single-letter `ShortcutTable` commands & `FocusNavigator` traversal
  [[nodiscard]] bool dispatch_input_event(const input::InputEvent& event) noexcept {
    bool needs_repaint = false;
    event.visit([&](const auto& concrete) noexcept {
      using EventType = std::decay_t<decltype(concrete)>;
      if constexpr (std::is_same_v<EventType, input::KeyboardEvent>) {
        if (!concrete.woke_from_sleep && !concrete.is_release()) {
          active_modifiers_ = concrete.modifiers;
        }
        const EventOutcome out = handle_key_event(concrete);
        needs_repaint = (out == EventOutcome::HandledNeedsRepaint) || has_pending_damage();
      } else if constexpr (std::is_same_v<EventType, input::TrackballEvent>) {
        const EventOutcome out = handle_trackball_event(concrete);
        needs_repaint = (out == EventOutcome::HandledNeedsRepaint) || has_pending_damage();
      } else if constexpr (std::is_same_v<EventType, input::TouchEvent>) {
        const EventOutcome out = handle_touch_event(concrete);
        needs_repaint = (out == EventOutcome::HandledNeedsRepaint) || has_pending_damage();
      } else if constexpr (std::is_same_v<EventType, input::LayoutChangedNotification>) {
        active_layout_ = concrete.active_layout;
        sync_ime_chrome_indicators();
        sym_picker_.set_layer_hint(sym_picker_.is_layer_hint_visible(), active_layout_,
                                   is_text_editor_active());
        needs_repaint = has_pending_damage();
      } else if constexpr (std::is_same_v<EventType, input::InputMethodStateNotification>) {
        active_layout_ = concrete.active_layout;
        active_modifiers_ = concrete.effective_modifiers;
        const bool editor_on = is_text_editor_active();
        sym_picker_.set_layer_hint(concrete.sym_layer_hint_visible, active_layout_, editor_on);
        if (concrete.sym_picker_toggled) {
          if (concrete.sym_picker_open && editor_on && !modal_.is_open() && !screen_locked_) {
            open_sym_symbol_picker(0U);
          } else if (!concrete.sym_picker_open && sym_picker_.is_picker_open()) {
            sym_picker_.dismiss_silent();
          }
        }
        sync_ime_chrome_indicators();
        needs_repaint = has_pending_damage();
      } else if constexpr (std::is_same_v<EventType, input::InputFocusNotification>) {
        set_screen_locked(concrete.screen_locked);
        needs_repaint = has_pending_damage();
      }
    });
    return needs_repaint;
  }

  [[nodiscard]] EventOutcome handle_key_event(const input::KeyboardEvent& event) noexcept {
    // 1. First wake event only lights screen, never activates commands (`DESIGN_SYSTEM.md` §1).
    if (event.woke_from_sleep) {
      return EventOutcome::Handled;
    }
    // 2. Screen lock blocks normal application input.
    if (screen_locked_) {
      return EventOutcome::Handled;
    }
    // 3. Modal dialog & Sym 28-symbol picker trap all keys while open (`DESIGN_SYSTEM.md` §5 & §6).
    if (modal_.is_open()) {
      return modal_.on_key_event(event);
    }
    if (sym_picker_.is_picker_open()) {
      return sym_picker_.on_key_event(event);
    }

    reconcile_split_pane_focus();
    const bool editor_capturing = is_text_editor_active();

    // 4a. Text selection/clipboard chords (`Sym+A/C/X/V`) go straight to focused text widgets
    //     before screen `ShortcutTable` chords (e.g. `Sym+V` SplitPane collapse).
    if (Widget* focused = focus_.focused_widget();
        focused != nullptr && focused->is_enabled() && is_clipboard_or_select_all_chord(event) &&
        (editor_capturing || focused->kind() == WidgetKind::TextField ||
         focused->kind() == WidgetKind::TextArea)) {
      const EventOutcome clip_res = focused->on_key_event(event);
      if (clip_res != EventOutcome::Ignored) {
        sync_ime_chrome_indicators();
        return clip_res;
      }
    }

    // 4b. `Alt+1..5` tab shortcuts are ONLY evaluated when no text editor is capturing input so
    //     digits `1..5` and `#`, `(`, `)` remain typable via `Alt+keycap` on T-Deck's 35-key matrix!
    if (!editor_capturing && tab_strip_ != nullptr && tab_strip_->is_visible() &&
        tab_strip_->handle_alt_number_shortcut(event)) {
      reconcile_split_pane_focus();
      sync_ime_chrome_indicators();
      return EventOutcome::HandledNeedsRepaint;
    }

    // 4c. System / chord shortcuts (`Sym+...`, `Alt+M` menu) & `SoftKeyBar` keys.
    if (event.is_shortcut_chord() && shortcuts_.dispatch_key_event(event, editor_capturing)) {
      reconcile_split_pane_focus();
      sync_ime_chrome_indicators();
      return EventOutcome::HandledNeedsRepaint;
    }
    if (soft_key_bar_.is_visible()) {
      const EventOutcome sk_res = soft_key_bar_.on_key_event(event);
      if (sk_res != EventOutcome::Ignored) {
        reconcile_split_pane_focus();
        sync_ime_chrome_indicators();
        return EventOutcome::HandledNeedsRepaint;
      }
    }

    // 5. Focused widget + ancestor bubbling (`Container` -> `SplitPane`).
    if (Widget* focused = focus_.focused_widget(); focused != nullptr && focused->is_enabled()) {
      const EventOutcome w_res = focused->on_key_event(event);
      if (w_res != EventOutcome::Ignored) {
        reconcile_split_pane_focus();
        sync_ime_chrome_indicators();
        return w_res;
      }
      Widget* branch = focused;
      std::size_t depth = 0U;
      for (Widget* anc = focused->parent();
           anc != nullptr && depth < Widget::kMaxHierarchyDepth;
           branch = anc, anc = anc->parent(), ++depth) {
        if (anc->is_enabled()) {
          const EventOutcome b_res = anc->on_ancestor_key_event(event, branch);
          if (b_res != EventOutcome::Ignored) {
            reconcile_split_pane_focus();
            sync_ime_chrome_indicators();
            return b_res;
          }
        }
      }
    }

    // 6. Single-letter screen shortcuts & directional focus traversal.
    if (!editor_capturing && shortcuts_.dispatch_key_event(event, false)) {
      reconcile_split_pane_focus();
      sync_ime_chrome_indicators();
      return EventOutcome::HandledNeedsRepaint;
    }

    if (event.is_press_or_repeat()) {
      bool moved = false;
      switch (event.physical_key) {
        case input::PhysicalKeyCode::Tab:
          moved = focus_.move_focus(event.modifiers.is_shift_active() ? FocusTraversal::Previous
                                                                      : FocusTraversal::Next);
          sync_ime_chrome_indicators();
          return moved ? EventOutcome::HandledNeedsRepaint : EventOutcome::Handled;
        case input::PhysicalKeyCode::TrackballUp:
          moved = focus_.move_focus(FocusTraversal::Up, false);
          sync_ime_chrome_indicators();
          return moved ? EventOutcome::HandledNeedsRepaint : EventOutcome::Ignored;
        case input::PhysicalKeyCode::TrackballDown:
          moved = focus_.move_focus(FocusTraversal::Down, false);
          sync_ime_chrome_indicators();
          return moved ? EventOutcome::HandledNeedsRepaint : EventOutcome::Ignored;
        case input::PhysicalKeyCode::TrackballLeft:
          moved = focus_.move_focus(FocusTraversal::Left, false);
          sync_ime_chrome_indicators();
          return moved ? EventOutcome::HandledNeedsRepaint : EventOutcome::Ignored;
        case input::PhysicalKeyCode::TrackballRight:
          moved = focus_.move_focus(FocusTraversal::Right, false);
          sync_ime_chrome_indicators();
          return moved ? EventOutcome::HandledNeedsRepaint : EventOutcome::Ignored;
        default:
          break;
      }
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] EventOutcome handle_trackball_event(const input::TrackballEvent& event) noexcept {
    if (event.woke_from_sleep || screen_locked_) {
      return EventOutcome::Handled;
    }
    if (modal_.is_open()) {
      return modal_.on_trackball_event(event);
    }
    if (sym_picker_.is_picker_open()) {
      return sym_picker_.on_trackball_event(event);
    }

    reconcile_split_pane_focus();
    if (Widget* focused = focus_.focused_widget(); focused != nullptr && focused->is_enabled()) {
      const EventOutcome res = focused->on_trackball_event(event);
      if (res != EventOutcome::Ignored) {
        reconcile_split_pane_focus();
        sync_ime_chrome_indicators();
        return res;
      }
      Widget* branch = focused;
      std::size_t depth = 0U;
      for (Widget* anc = focused->parent();
           anc != nullptr && depth < Widget::kMaxHierarchyDepth;
           branch = anc, anc = anc->parent(), ++depth) {
        if (anc->is_enabled()) {
          const EventOutcome b_res = anc->on_ancestor_trackball_event(event, branch);
          if (b_res != EventOutcome::Ignored) {
            reconcile_split_pane_focus();
            sync_ime_chrome_indicators();
            return b_res;
          }
        }
      }
    }
    if (focus_.move_for_trackball_direction(event.dominant_direction(), false)) {
      sync_ime_chrome_indicators();
      return EventOutcome::HandledNeedsRepaint;
    }
    return EventOutcome::Ignored;
  }

  [[nodiscard]] EventOutcome handle_touch_event(const input::TouchEvent& event) noexcept {
    if (event.woke_from_sleep || screen_locked_) {
      touch_capture_target_ = nullptr;
      return EventOutcome::Handled;
    }
    if (modal_.is_open()) {
      touch_capture_target_ = nullptr;
      return modal_.on_touch_event(event);
    }
    if (sym_picker_.is_picker_open()) {
      touch_capture_target_ = nullptr;
      return sym_picker_.on_touch_event(event);
    }

    const auto primary = event.primary_contact();
    if (!primary.has_value()) {
      touch_capture_target_ = nullptr;
      return EventOutcome::Ignored;
    }

    if (primary.value().phase == input::TouchPhase::Began) {
      touch_capture_target_ = nullptr;
      const graphics::Point pt = primary.value().position;

      Widget* hit_target = nullptr;
      bool sync_focus_to_hit = false;

      if (status_bar_.is_visible() && status_bar_.bounds().contains(pt)) {
        hit_target = &status_bar_;
      } else if (soft_key_bar_.is_visible() && soft_key_bar_.bounds().contains(pt)) {
        hit_target = &soft_key_bar_;
      } else if (tab_strip_ != nullptr && tab_strip_->is_visible() &&
                 tab_strip_->bounds().contains(pt)) {
        hit_target = tab_strip_;
      } else if (content_root_ != nullptr && content_root_->is_visible()) {
        hit_target = content_root_->hit_test_touch_target(pt);
        sync_focus_to_hit = (hit_target != nullptr);
      }

      if (hit_target == nullptr) {
        return EventOutcome::Ignored;
      }

      // DESIGN_SYSTEM.md §5: switching between capacitive touch and optical trackball preserves
      // focus on the touched widget/pane.
      if (sync_focus_to_hit) {
        sync_focus_to_touched_widget(hit_target);
      }

      const EventOutcome res = hit_target->on_touch_event(event);
      if (res != EventOutcome::Ignored) {
        touch_capture_target_ = hit_target;
        sync_ime_chrome_indicators();
        return has_pending_damage() ? EventOutcome::HandledNeedsRepaint : res;
      }
      return sync_focus_to_hit && has_pending_damage() ? EventOutcome::HandledNeedsRepaint
                                                       : EventOutcome::Ignored;
    }

    if (touch_capture_target_ != nullptr) {
      Widget* captured = touch_capture_target_;
      if (event.down_contact_count() == 0U ||
          primary.value().phase == input::TouchPhase::Ended ||
          primary.value().phase == input::TouchPhase::Cancelled) {
        touch_capture_target_ = nullptr;
      }
      const EventOutcome res = captured->on_touch_event(event);
      reconcile_split_pane_focus();
      sync_ime_chrome_indicators();
      return has_pending_damage() ? EventOutcome::HandledNeedsRepaint : res;
    }
    return EventOutcome::Ignored;
  }

  // Expires transient toast banners and steps active `ListView`/`TextArea` kinetic touch scroll
  // inertia without continuous idle redraws (`DESIGN_SYSTEM.md` §8).
  [[nodiscard]] bool on_timer_tick(foundation::MonotonicTime now) noexcept {
    bool needs_repaint = false;
    if (toast_.expire_due(now)) {
      needs_repaint = true;
    }
    if (content_root_ != nullptr && content_root_->is_visible()) {
      if (content_root_->on_timer_tick(now)) {
        needs_repaint = true;
      }
    }
    return needs_repaint || has_pending_damage();
  }

  [[nodiscard]] bool has_active_animation() const noexcept {
    return (content_root_ != nullptr && content_root_->is_visible() &&
            content_root_->has_active_animation()) ||
           toast_.has_active_toast();
  }

  // Incrementally paints ONLY dirty regions onto `surface_->back_buffer()`. Does ZERO pixel work
  // when clean in idle rest (`DESIGN_SYSTEM.md` §8: "Не запускать непрерывную перерисовку в покое").
  [[nodiscard]] bool render_damaged() noexcept {
    if (surface_ == nullptr || !surface_->is_valid()) {
      return false;
    }

    graphics::DirtyRegionBatch frame_dirty{surface_->local_bounds()};
    collect_pending_damage(frame_dirty);

    if (frame_dirty.empty()) {
      return false;
    }

    graphics::Painter painter = surface_->begin_paint();
    for (const graphics::Rectangle& clip_region : frame_dirty.regions()) {
      graphics::Painter::ScopedClip region_guard{painter, clip_region};
      if (!region_guard.is_visible()) {
        continue;
      }

      const bool occluded_by_modal =
          modal_.is_open() && modal_.opaque_card_bounds().contains_rect(clip_region);
      const bool occluded_by_picker =
          !modal_.is_open() && sym_picker_.is_picker_open() &&
          sym_picker_.opaque_card_bounds().contains_rect(clip_region);

      if (!occluded_by_modal && !occluded_by_picker) {
        if (status_bar_.is_visible() && status_bar_.bounds().intersects(clip_region)) {
          status_bar_.paint(painter, theme_);
        }
        if (show_title_bar_ && title_bar_rect_.intersects(clip_region)) {
          paint_title_header(painter);
        }
        if (tab_strip_ != nullptr && tab_strip_->is_visible() &&
            tab_strip_->bounds().intersects(clip_region)) {
          tab_strip_->paint(painter, theme_);
        }
        if (content_rect_.intersects(clip_region)) {
          if (content_root_ != nullptr && content_root_->is_visible()) {
            content_root_->paint(painter, theme_);
          } else {
            painter.fill_rect(content_rect_, theme_.colors.surface);
          }
        }
        if (toast_.has_active_toast() && toast_.bounds().intersects(clip_region)) {
          toast_.paint(painter, theme_);
        }
        if (sym_picker_.is_layer_hint_visible() && sym_picker_.bounds().intersects(clip_region)) {
          sym_picker_.paint(painter, theme_);
        }
        if (soft_key_bar_.is_visible() && soft_key_bar_.bounds().intersects(clip_region)) {
          soft_key_bar_.paint(painter, theme_);
        }
      }

      if (!modal_.is_open() && sym_picker_.is_picker_open() &&
          sym_picker_.bounds().intersects(clip_region)) {
        sym_picker_.paint(painter, theme_);
      }
      if (modal_.is_open() && modal_.bounds().intersects(clip_region)) {
        modal_.paint(painter, theme_);
      }
    }

    full_repaint_pending_ = false;
    title_dirty_ = false;
    status_bar_.clear_tree_dirty();
    if (tab_strip_ != nullptr) {
      tab_strip_->clear_tree_dirty();
    }
    if (content_root_ != nullptr) {
      content_root_->clear_tree_dirty();
    }
    toast_.clear_tree_dirty();
    soft_key_bar_.clear_tree_dirty();
    sym_picker_.clear_tree_dirty();
    modal_.clear_tree_dirty();
    return true;
  }

 private:
  [[nodiscard]] bool is_text_editor_active() const noexcept {
    const Widget* f = focus_.focused_widget();
    return (f != nullptr) && f->captures_text_input();
  }

  [[nodiscard]] static constexpr bool is_clipboard_or_select_all_chord(
      const input::KeyboardEvent& event) noexcept {
    if (!event.is_press() || !event.modifiers.is_sym_active() ||
        event.modifiers.is_alt_active() || event.modifiers.is_ctrl_active()) {
      return false;
    }
    return event.physical_key == input::PhysicalKeyCode::A ||
           event.physical_key == input::PhysicalKeyCode::C ||
           event.physical_key == input::PhysicalKeyCode::X ||
           event.physical_key == input::PhysicalKeyCode::V;
  }

  void collect_pending_damage(graphics::DirtyRegionBatch& out_batch) const noexcept {
    if (full_repaint_pending_) {
      out_batch.mark_full_bounds();
      return;
    }
    status_bar_.collect_dirty_regions(out_batch);
    if (show_title_bar_ && title_dirty_ && !title_bar_rect_.is_empty()) {
      out_batch.mark_dirty(title_bar_rect_);
    }
    if (tab_strip_ != nullptr) {
      tab_strip_->collect_dirty_regions(out_batch);
    }
    if (content_root_ != nullptr) {
      content_root_->collect_dirty_regions(out_batch);
    }
    toast_.collect_dirty_regions(out_batch);
    soft_key_bar_.collect_dirty_regions(out_batch);
    sym_picker_.collect_dirty_regions(out_batch);
    modal_.collect_dirty_regions(out_batch);
  }

  [[nodiscard]] bool has_pending_damage() const noexcept {
    if (full_repaint_pending_ || (show_title_bar_ && title_dirty_)) {
      return true;
    }
    const graphics::Rectangle screen = (surface_ != nullptr) ? surface_->local_bounds()
                                                             : theme_.geometry.screen_bounds();
    graphics::DirtyRegionBatch probe{screen};
    collect_pending_damage(probe);
    return !probe.empty();
  }

  void on_modal_lifecycle_changed(bool now_open) noexcept {
    touch_capture_target_ = nullptr;
    if (!focus_.is_modal_trapped()) {
      modal_trap_active_ = false;
    }
    if (now_open) {
      sym_picker_.dismiss_silent();
      if (!modal_trap_active_) {
        std::array<Widget*, 1U> trapped{{&modal_}};
        modal_trap_active_ = focus_.push_modal_trap(
            std::span<Widget* const>{trapped.data(), trapped.size()}, modal_.id());
      } else {
        (void)focus_.request_focus(modal_.id());
      }
    } else if (modal_trap_active_) {
      modal_trap_active_ = false;
      focus_.pop_modal_trap();
      reconcile_split_pane_focus();
      sync_ime_chrome_indicators();
    }
  }

  void commit_picked_symbol(char32_t chosen_codepoint) noexcept {
    active_modifiers_.clear(input::KeyModifierFlag::Sym);
    active_modifiers_.clear(input::KeyModifierFlag::SymLocked);
    sync_ime_chrome_indicators();
    if (chosen_codepoint == 0U) {
      return;
    }
    const input::KeyboardEvent synth = input::KeyboardEvent::make(
        input::PhysicalKeyCode::None, input::KeyAction::Press, input::KeyModifiers{},
        chosen_codepoint);
    if (Widget* focused = focus_.focused_widget(); focused != nullptr && focused->is_enabled()) {
      (void)focused->on_key_event(synth);
    }
  }

  void sync_focus_to_touched_widget(Widget* hit_target) noexcept {
    if (hit_target == nullptr) {
      return;
    }
    // Walk up `parent()` first so composite `Container` / `SplitPane` ancestors select the exact
    // touched child/side before `FocusNavigator` activates the registered focus owner.
    Widget* branch = hit_target;
    std::size_t depth = 0U;
    for (Widget* anc = hit_target->parent();
         anc != nullptr && depth < Widget::kMaxHierarchyDepth;
         branch = anc, anc = anc->parent(), ++depth) {
      if (anc->kind() == WidgetKind::SplitPane) {
        auto* sp = static_cast<SplitPane*>(anc);
        if (branch == sp->master_pane() && !sp->is_master_collapsed()) {
          sp->set_active_side(ActiveSplitSide::MasterLeft);
        } else if (branch == sp->detail_pane()) {
          sp->set_active_side(ActiveSplitSide::DetailRight);
        }
      } else if (anc->kind() == WidgetKind::Container) {
        auto* cont = static_cast<Container*>(anc);
        const auto slots = cont->children();
        for (std::size_t i = 0U; i < slots.size(); ++i) {
          if (slots[i].widget == branch) {
            (void)cont->set_active_child_index(i);
            break;
          }
        }
      }
    }
    (void)focus_.request_focus_for_target_or_ancestor(hit_target);
  }

  // Keeps `FocusNavigator` synchronized if an ancestor `SplitPane` switched `active_side_` away
  // from a directly-registered leaf widget (e.g. via `Alt+Left/Right`, horizontal trackball
  // bubbling, or programmatic `split_pane.set_active_side(...)`).
  void reconcile_split_pane_focus() noexcept {
    if (focus_.is_modal_trapped()) {
      return;
    }
    Widget* focused = focus_.focused_widget();
    if (focused == nullptr) {
      return;
    }
    std::size_t depth = 0U;
    for (Widget* anc = focused->parent();
         anc != nullptr && depth < Widget::kMaxHierarchyDepth;
         anc = anc->parent(), ++depth) {
      if (anc->kind() == WidgetKind::SplitPane) {
        auto* sp = static_cast<SplitPane*>(anc);
        const Widget* active_branch = sp->active_pane();
        if (active_branch != nullptr && focused != active_branch &&
            !active_branch->is_ancestor_of(focused)) {
          if (Widget* target_leaf = focus_.find_focusable_in_subtree(active_branch);
              target_leaf != nullptr) {
            (void)focus_.request_focus(target_leaf->id());
          } else {
            (void)focus_.request_focus(sp->id());
          }
        }
        return;
      }
    }
  }

  [[nodiscard]] static TextField* find_active_text_field(Widget* root) noexcept {
    Widget* cur = root;
    for (std::size_t depth = 0U; cur != nullptr && depth < Widget::kMaxHierarchyDepth; ++depth) {
      if (cur->kind() == WidgetKind::TextField) {
        return static_cast<TextField*>(cur);
      }
      if (cur->kind() == WidgetKind::SplitPane) {
        cur = static_cast<SplitPane*>(cur)->active_pane();
        continue;
      }
      if (cur->kind() == WidgetKind::Container) {
        auto* cont = static_cast<Container*>(cur);
        const auto slots = cont->children();
        Widget* next = nullptr;
        for (const auto& s : slots) {
          if (s.widget != nullptr && s.widget->has_focused_descendant()) {
            next = s.widget;
            break;
          }
        }
        if (next == nullptr && cont->active_child_index() < slots.size()) {
          next = slots[cont->active_child_index()].widget;
        }
        cur = next;
        continue;
      }
      break;
    }
    return nullptr;
  }

  void sync_ime_chrome_indicators() noexcept {
    status_bar_.set_keyboard_indicator(active_layout_, active_modifiers_);
    const bool editor_on = is_text_editor_active();
    soft_key_bar_.set_ime_pill(editor_on, active_layout_, active_modifiers_);
    if (!focus_.is_modal_trapped()) {
      if (TextField* tf = find_active_text_field(focus_.focused_widget()); tf != nullptr) {
        tf->set_ime_indicator(active_layout_, active_modifiers_, tf->shows_ime_badge());
      }
    }
  }

  // DESIGN_SYSTEM.md §2: "Заголовок приложения: Слева 7 px, справа 7 px. Сначала резервируем
  // ширину метаданных."
  void paint_title_header(graphics::Painter& painter) const noexcept {
    painter.fill_rect(title_bar_rect_, theme_.colors.surface_elevated);
    painter.draw_hline(
        graphics::Point{title_bar_rect_.x, static_cast<std::int16_t>(title_bar_rect_.bottom() - 1)},
        title_bar_rect_.width, theme_.colors.border);

    const auto h_pad = static_cast<std::int16_t>(theme_.geometry.title_horizontal_padding_px);
    graphics::Rectangle inner = title_bar_rect_.inset_ltrb(h_pad, 0, h_pad, 1);
    if (!title_metadata_.empty() && inner.width > 36U) {
      const graphics::TextMeasurement m = graphics::TextShaper::measure_single_line(
          theme_.typography.regular, title_metadata_.view(),
          static_cast<std::uint16_t>(inner.width / 2U));
      const graphics::Rectangle meta_box =
          inner.take_right(static_cast<std::uint16_t>(m.width_px + 4U));
      (void)painter.draw_text_ellipsized(meta_box, theme_.typography.regular,
                                         title_metadata_.view(), theme_.colors.text_muted,
                                         graphics::TextEllipsisMode::End,
                                         graphics::TextAlignment::Right);
      (void)inner.take_right(4U);
    }
    (void)painter.draw_text_ellipsized(inner, theme_.typography.bold, title_.view(),
                                       theme_.colors.text_primary);
  }

  graphics::Surface* surface_{nullptr};
  ThemeTokens theme_{};

  StatusBarModel status_bar_{WidgetId{2U}};
  SoftKeyBar soft_key_bar_{WidgetId{3U}};
  ModalDialog modal_{WidgetId{40U}};
  ToastOverlay toast_{WidgetId{41U}};
  SymSymbolPicker sym_picker_{WidgetId{42U}};
  TabStrip* tab_strip_{nullptr};
  Widget* content_root_{nullptr};
  Widget* touch_capture_target_{nullptr};

  FocusNavigator focus_{};
  ShortcutTable shortcuts_{};

  input::KeyboardLayoutId active_layout_{input::KeyboardLayoutId::EnglishQwerty};
  input::KeyModifiers active_modifiers_{};

  foundation::StaticString<47U> title_{};
  foundation::StaticString<31U> title_metadata_{};
  graphics::Rectangle title_bar_rect_{};
  graphics::Rectangle content_rect_{};

  bool show_title_bar_{true};
  bool title_dirty_{true};
  bool full_repaint_pending_{true};
  bool screen_locked_{false};
  bool modal_trap_active_{false};
};

}  // namespace gbx::api::user_interface
