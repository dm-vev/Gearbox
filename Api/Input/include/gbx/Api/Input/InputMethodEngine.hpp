/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   InputMethodEngine.hpp
 *
 * Layer 2 keyboard, trackball, touch, hotkey, and IME input API header for input method engine.
 * Primary types: InputMethodStateNotification, RawInputMethodResult, InputMethodOutput, InputMethodEngine.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/KeyboardLayout.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::input {

// Live IME modifier, layout, Sym layer-hint, and 28-symbol picker state change delivered over
// `InputSession` so `Window`, `StatusBarModel`, `SoftKeyBar`, `TextField`, and `SymSymbolPicker`
// update immediately on pure modifier taps, `Sym+Space`, and `Sym` hold/lock transitions.
struct InputMethodStateNotification {
  KeyboardLayoutId active_layout{KeyboardLayoutId::EnglishQwerty};
  KeyboardLayoutId preferred_russian_layout{KeyboardLayoutId::RussianJcuken};
  KeyModifiers effective_modifiers{};
  bool layout_switched{false};
  bool sym_layer_hint_visible{false};
  bool sym_picker_open{false};
  bool sym_picker_toggled{false};
  foundation::MonotonicTime timestamp{};

  [[nodiscard]] constexpr bool operator==(const InputMethodStateNotification&) const noexcept =
      default;
};

// Constexpr-friendly unpacked result of `InputMethodEngine` transitions.
struct RawInputMethodResult {
  bool has_event{false};
  KeyboardEvent event{};
  std::uint8_t replace_previous_graphemes{0U};
  bool layout_switched{false};
  bool sym_layer_hint_visible{false};
  bool sym_picker_toggled{false};
  bool has_state_notification{false};
  InputMethodStateNotification state_notification{};
};
// Output produced by `InputMethodEngine` for each physical key actuation or timer tick.
struct InputMethodOutput {
  foundation::Optional<KeyboardEvent> event{foundation::kNullOpt};
  // When > 0, replaces the preceding committed codepoint (e.g. BlackBerry long-press uppercase
  // `a -> A` or `RussianTranslit` digraph `з` + `h` -> `ж`).
  std::uint8_t replace_previous_graphemes{0U};
  bool layout_switched{false};
  bool sym_layer_hint_visible{false};
  bool sym_picker_toggled{false};
  foundation::Optional<InputMethodStateNotification> state_notification{foundation::kNullOpt};
};

// Stateful zero-heap BlackBerry/Nokia hardware keyboard Input Method Engine:
//   - Nokia/BBOS 3-state sticky modifiers (Tap once = OneShot, Tap twice = Locked, Tap 3x = Off,
//     plus simultaneous chord hold without leaving stale latch after key-up)
//   - `Sym + Space` instant live `EN <-> RU` layout toggle (DESIGN_SYSTEM.md §5)
//   - Long-press letter auto-uppercase (`420 ms` hold turns lowercase letter into uppercase once)
//   - `Sym` hold layer-hint flag ("На удержании Sym показывать подсказку текущего слоя")
//   - `RussianTranslit` digraph composer (`zh->ж`, `ch->ч`, `sh->ш`, `yo->ё`, `yu->ю`, `ya->я`)
class InputMethodEngine {
 public:
  static constexpr foundation::Duration kDefaultRepeatDelay =
      foundation::Duration::from_milliseconds(350);
  static constexpr foundation::Duration kDefaultRepeatInterval =
      foundation::Duration::from_milliseconds(85);
  static constexpr foundation::Duration kDefaultLongPressUppercaseDelay =
      foundation::Duration::from_milliseconds(420);
  static constexpr foundation::Duration kDefaultSymHintHoldDelay =
      foundation::Duration::from_milliseconds(280);

  constexpr InputMethodEngine() noexcept = default;

  constexpr explicit InputMethodEngine(
      KeyboardLayoutId initial_layout,
      KeyboardLayoutId russian_preference = KeyboardLayoutId::RussianJcuken,
      AltSymbolLayer alt_mode = AltSymbolLayer::TDeckKeycapSilkscreen) noexcept
      : active_layout_(initial_layout),
        preferred_russian_layout_(KeyboardLayout::is_russian(russian_preference)
                                      ? russian_preference
                                      : KeyboardLayoutId::RussianJcuken),
        alt_layer_(alt_mode) {}

  [[nodiscard]] constexpr KeyboardLayoutId active_layout() const noexcept { return active_layout_; }

  constexpr void set_active_layout(KeyboardLayoutId layout_id) noexcept {
    active_layout_ = layout_id;
    if (KeyboardLayout::is_russian(layout_id)) {
      preferred_russian_layout_ = layout_id;
    }
    pending_translit_prev_ = 0U;
  }

  [[nodiscard]] constexpr KeyboardLayoutId preferred_russian_layout() const noexcept {
    return preferred_russian_layout_;
  }

  constexpr void set_preferred_russian_layout(KeyboardLayoutId russian_layout) noexcept {
    if (KeyboardLayout::is_russian(russian_layout)) {
      preferred_russian_layout_ = russian_layout;
      if (KeyboardLayout::is_russian(active_layout_)) {
        active_layout_ = russian_layout;
      }
    }
  }

  [[nodiscard]] constexpr AltSymbolLayer alt_symbol_layer() const noexcept { return alt_layer_; }
  constexpr void set_alt_symbol_layer(AltSymbolLayer layer) noexcept { alt_layer_ = layer; }

  constexpr void set_long_press_uppercase_enabled(bool enabled) noexcept {
    long_press_uppercase_enabled_ = enabled;
  }

  [[nodiscard]] constexpr bool is_sym_layer_hint_visible() const noexcept {
    return sym_hint_visible_;
  }

  [[nodiscard]] constexpr bool is_sym_picker_open() const noexcept { return sym_picker_open_; }
  constexpr void close_sym_picker() noexcept {
    sym_picker_open_ = false;
    if (sym_state_ == StickyState::Locked) {
      sym_state_ = StickyState::Off;
    }
  }

  [[nodiscard]] constexpr KeyModifiers effective_modifiers() const noexcept {
    KeyModifiers mods{};
    if (is_any_shift_held() || shift_state_ == StickyState::OneShot) {
      mods.set(KeyModifierFlag::Shift);
    }
    if (shift_state_ == StickyState::Locked) {
      mods.set(KeyModifierFlag::ShiftLocked);
    }
    if (held_alt_ || alt_state_ == StickyState::OneShot) {
      mods.set(KeyModifierFlag::Alt);
    }
    if (alt_state_ == StickyState::Locked) {
      mods.set(KeyModifierFlag::AltLocked);
    }
    if (held_sym_ || sym_state_ == StickyState::OneShot) {
      mods.set(KeyModifierFlag::Sym);
    }
    if (sym_state_ == StickyState::Locked) {
      mods.set(KeyModifierFlag::SymLocked);
    }
    if (held_fn_) {
      mods.set(KeyModifierFlag::Fn);
    }
    return mods;
  }

  [[nodiscard]] constexpr InputMethodStateNotification snapshot_state(
      foundation::MonotonicTime now = foundation::MonotonicTime{},
      bool did_switch_layout = false,
      bool did_toggle_picker = false) const noexcept {
    return InputMethodStateNotification{
        active_layout_,
        preferred_russian_layout_,
        effective_modifiers(),
        did_switch_layout,
        sym_hint_visible_,
        sym_picker_open_,
        did_toggle_picker,
        now,
    };
  }

  constexpr void reset_modifiers() noexcept {
    shift_state_ = StickyState::Off;
    alt_state_ = StickyState::Off;
    sym_state_ = StickyState::Off;
    held_shift_left_ = false;
    held_shift_right_ = false;
    held_alt_ = false;
    held_sym_ = false;
    held_fn_ = false;
    sym_hint_visible_ = false;
    sym_picker_open_ = false;
    held_letter_ = PhysicalKeyCode::None;
    pending_translit_prev_ = 0U;
  }

  // Processes a raw physical matrix/navigation key transition (`Press`, `Repeat`, or `Release`).
  [[nodiscard]] InputMethodOutput process_physical_key(
      PhysicalKeyCode key, KeyAction action, foundation::MonotonicTime now,
      bool woke_from_sleep = false) noexcept {
    return to_output(process_physical_key_raw(key, action, now, woke_from_sleep));
  }

  [[nodiscard]] constexpr RawInputMethodResult process_physical_key_raw(
      PhysicalKeyCode key, KeyAction action, foundation::MonotonicTime now,
      bool woke_from_sleep = false) noexcept {
    RawInputMethodResult out{};
    if (key == PhysicalKeyCode::None) {
      return out;
    }

    // DESIGN_SYSTEM.md §1: first wake-up event wakes display without activating commands, typing,
    // or latching sticky modifiers (`Shift`, `Alt`, `Sym`).
    if (woke_from_sleep) {
      if (action == KeyAction::Release) {
        clear_held_key_on_wake_release(key);
      }
      out.has_event = true;
      out.event = KeyboardEvent::make(key, action, effective_modifiers(), 0U, now, true);
      out.sym_layer_hint_visible = sym_hint_visible_;
      return out;
    }

    const KeyboardLayoutId prev_layout = active_layout_;
    const KeyModifiers prev_mods = effective_modifiers();
    const StickyState prev_shift_sticky = shift_state_;
    const StickyState prev_alt_sticky = alt_state_;
    const StickyState prev_sym_sticky = sym_state_;
    const bool prev_hint = sym_hint_visible_;
    const bool prev_picker = sym_picker_open_;

    if (is_modifier_key(key)) {
      handle_modifier_transition(key, action, now, out);
      out.sym_layer_hint_visible = sym_hint_visible_;
      const bool sticky_changed = (shift_state_ != prev_shift_sticky) ||
                                  (alt_state_ != prev_alt_sticky) ||
                                  (sym_state_ != prev_sym_sticky);
      maybe_attach_state_notification(prev_layout, prev_mods, prev_hint, prev_picker,
                                      sticky_changed, now, out);
      return out;
    }

    if (action == KeyAction::Release) {
      if (held_letter_ == key) {
        held_letter_ = PhysicalKeyCode::None;
        long_press_promoted_ = false;
      }
      out.has_event = true;
      out.event = KeyboardEvent::make(key, KeyAction::Release, effective_modifiers(), 0U, now);
      out.sym_layer_hint_visible = sym_hint_visible_;
      return out;
    }

    // Suppress forbidden auto-repeats on non-repeatable confirmation/action keys.
    if (action == KeyAction::Repeat && !allows_key_repeat(key)) {
      out.sym_layer_hint_visible = sym_hint_visible_;
      return out;
    }

    mark_chord_used_if_modifier_held();
    const KeyModifiers mods = effective_modifiers();

    // `Sym + Space`: live EN <-> RU switcher (DESIGN_SYSTEM.md §5).
    if (action == KeyAction::Press && key == PhysicalKeyCode::Space && mods.is_sym_active() &&
        !mods.is_alt_active()) {
      toggle_en_ru_layout();
      consume_oneshot_modifiers();
      if (sym_picker_open_) {
        sym_picker_open_ = false;
        out.sym_picker_toggled = true;
      }
      out.layout_switched = true;
      out.sym_layer_hint_visible = sym_hint_visible_;
      maybe_attach_state_notification(prev_layout, prev_mods, prev_hint, prev_picker, true, now,
                                      out);
      return out;
    }

    char32_t codepoint = 0U;
    if (mods.is_sym_active()) {
      // Russian 26-key matrix overflow letters (`Sym + Q..U` -> `Ё/Х/Ъ/Ж/Э/Б/Ю`).
      codepoint = KeyboardLayout::map_sym_cyrillic_overflow(
          active_layout_, key, mods.is_shift_active());
      pending_translit_prev_ = 0U;
    } else if (mods.is_alt_active()) {
      codepoint = KeyboardLayout::map_alt_symbol(key, alt_layer_);
      pending_translit_prev_ = 0U;
    } else if (!mods.is_ctrl_active() && !mods.is_fn_active()) {
      codepoint = KeyboardLayout::map_base_codepoint(active_layout_, key, mods.is_shift_active());
      if (active_layout_ == KeyboardLayoutId::RussianTranslit && action == KeyAction::Press) {
        const char32_t composed = try_compose_translit_digraph(key, mods.is_shift_active());
        if (composed != 0U) {
          codepoint = composed;
          out.replace_previous_graphemes = 1U;
          // Preserve `ш`/`Ш` so `s + h + h -> щ` (`shh -> щ`) composes sequentially too!
          pending_translit_prev_ = (composed == U'ш' || composed == U'Ш') ? composed : 0U;
        } else {
          pending_translit_prev_ = codepoint;
        }
      } else {
        pending_translit_prev_ = 0U;
      }
    } else {
      pending_translit_prev_ = 0U;
    }

    if (action == KeyAction::Press && is_letter_key(key) && !mods.has_command_modifier() &&
        !mods.is_shift_active()) {
      held_letter_ = key;
      held_letter_press_time_ = now;
      long_press_promoted_ = false;
    }

    consume_oneshot_modifiers();
    out.has_event = true;
    out.event = KeyboardEvent::make(key, action, mods, codepoint, now, false,
                                    out.replace_previous_graphemes);
    out.sym_layer_hint_visible = sym_hint_visible_;
    const bool sticky_changed = (shift_state_ != prev_shift_sticky) ||
                                (alt_state_ != prev_alt_sticky) ||
                                (sym_state_ != prev_sym_sticky);
    maybe_attach_state_notification(prev_layout, prev_mods, prev_hint, prev_picker, sticky_changed,
                                    now, out);
    return out;
  }

  // Periodic timer tick driving `Sym` hold layer-hint visibility and BlackBerry long-press
  // auto-uppercase (`a` held for 420 ms -> replaces `a` with `A`).
  [[nodiscard]] InputMethodOutput on_timer_tick(foundation::MonotonicTime now) noexcept {
    return to_output(on_timer_tick_raw(now));
  }

  [[nodiscard]] constexpr RawInputMethodResult on_timer_tick_raw(
      foundation::MonotonicTime now) noexcept {
    RawInputMethodResult out{};
    const KeyboardLayoutId prev_layout = active_layout_;
    const KeyModifiers prev_mods = effective_modifiers();
    const bool prev_hint = sym_hint_visible_;
    const bool prev_picker = sym_picker_open_;

    if (held_sym_ && !sym_chord_used_ &&
        (now - sym_press_time_) >= kDefaultSymHintHoldDelay) {
      sym_hint_visible_ = true;
    }

    if (long_press_uppercase_enabled_ && held_letter_ != PhysicalKeyCode::None &&
        !long_press_promoted_ &&
        (now - held_letter_press_time_) >= kDefaultLongPressUppercaseDelay) {
      long_press_promoted_ = true;
      const char32_t upper =
          KeyboardLayout::map_base_codepoint(active_layout_, held_letter_, true);
      if (upper != 0U) {
        out.replace_previous_graphemes = 1U;
        if (active_layout_ == KeyboardLayoutId::RussianTranslit && pending_translit_prev_ != 0U) {
          pending_translit_prev_ = upper;
        }
        out.has_event = true;
        out.event = KeyboardEvent::make(held_letter_, KeyAction::Press,
                                        KeyModifiers{KeyModifierFlag::Shift}, upper, now, false,
                                        out.replace_previous_graphemes);
      }
    }

    out.sym_layer_hint_visible = sym_hint_visible_;
    maybe_attach_state_notification(prev_layout, prev_mods, prev_hint, prev_picker, false, now,
                                    out);
    return out;
  }

  constexpr void toggle_en_ru_layout() noexcept {
    if (KeyboardLayout::is_russian(active_layout_)) {
      active_layout_ = KeyboardLayoutId::EnglishQwerty;
    } else {
      active_layout_ = preferred_russian_layout_;
    }
    pending_translit_prev_ = 0U;
  }

 private:
  enum class StickyState : std::uint8_t {
    Off = 0U,
    OneShot = 1U,
    Locked = 2U,
  };

  static constexpr StickyState advance_sticky(StickyState current) noexcept {
    switch (current) {
      case StickyState::Off: return StickyState::OneShot;
      case StickyState::OneShot: return StickyState::Locked;
      case StickyState::Locked: return StickyState::Off;
    }
    return StickyState::Off;
  }

  [[nodiscard]] constexpr bool is_any_shift_held() const noexcept {
    return held_shift_left_ || held_shift_right_;
  }

  constexpr void clear_held_key_on_wake_release(PhysicalKeyCode key) noexcept {
    if (key == PhysicalKeyCode::ShiftLeft) {
      held_shift_left_ = false;
    } else if (key == PhysicalKeyCode::ShiftRight) {
      held_shift_right_ = false;
    } else if (key == PhysicalKeyCode::Alt) {
      held_alt_ = false;
    } else if (key == PhysicalKeyCode::Sym) {
      held_sym_ = false;
      sym_hint_visible_ = false;
    } else if (key == PhysicalKeyCode::MicOrFn) {
      held_fn_ = false;
    } else if (held_letter_ == key) {
      held_letter_ = PhysicalKeyCode::None;
      long_press_promoted_ = false;
    }
  }

  [[nodiscard]] static InputMethodOutput to_output(const RawInputMethodResult& raw) noexcept {
    InputMethodOutput out{};
    if (raw.has_event) {
      out.event = raw.event;
    }
    out.replace_previous_graphemes = raw.replace_previous_graphemes;
    out.layout_switched = raw.layout_switched;
    out.sym_layer_hint_visible = raw.sym_layer_hint_visible;
    out.sym_picker_toggled = raw.sym_picker_toggled;
    if (raw.has_state_notification) {
      out.state_notification = raw.state_notification;
    }
    return out;
  }

  constexpr void maybe_attach_state_notification(KeyboardLayoutId prev_layout,
                                                 KeyModifiers prev_mods,
                                                 bool prev_hint,
                                                 bool prev_picker,
                                                 bool sticky_changed,
                                                 foundation::MonotonicTime now,
                                                 RawInputMethodResult& out) const noexcept {
    if (sticky_changed || out.layout_switched || out.sym_picker_toggled ||
        active_layout_ != prev_layout || effective_modifiers() != prev_mods ||
        sym_hint_visible_ != prev_hint || sym_picker_open_ != prev_picker) {
      out.has_state_notification = true;
      out.state_notification = snapshot_state(now, out.layout_switched, out.sym_picker_toggled);
    }
  }

  constexpr void handle_modifier_transition(PhysicalKeyCode key, KeyAction action,
                                            foundation::MonotonicTime now,
                                            RawInputMethodResult& out) noexcept {
    if (action == KeyAction::Repeat) {
      return;
    }
    const bool pressed = (action == KeyAction::Press);
    if (key == PhysicalKeyCode::ShiftLeft) {
      if (pressed) {
        if (!is_any_shift_held()) {
          shift_chord_used_ = false;
        }
        held_shift_left_ = true;
      } else {
        if (!held_shift_left_) {
          return;
        }
        held_shift_left_ = false;
        if (!is_any_shift_held() && !shift_chord_used_) {
          shift_state_ = advance_sticky(shift_state_);
        }
      }
    } else if (key == PhysicalKeyCode::ShiftRight) {
      if (pressed) {
        if (!is_any_shift_held()) {
          shift_chord_used_ = false;
        }
        held_shift_right_ = true;
      } else {
        if (!held_shift_right_) {
          return;
        }
        held_shift_right_ = false;
        if (!is_any_shift_held() && !shift_chord_used_) {
          shift_state_ = advance_sticky(shift_state_);
        }
      }
    } else if (key == PhysicalKeyCode::Alt) {
      if (pressed) {
        held_alt_ = true;
        alt_chord_used_ = false;
      } else {
        if (!held_alt_) {
          return;
        }
        held_alt_ = false;
        if (!alt_chord_used_) {
          alt_state_ = advance_sticky(alt_state_);
        }
      }
    } else if (key == PhysicalKeyCode::Sym) {
      if (pressed) {
        held_sym_ = true;
        sym_chord_used_ = false;
        sym_press_time_ = now;
      } else {
        if (!held_sym_) {
          return;
        }
        const bool was_hint = sym_hint_visible_;
        held_sym_ = false;
        sym_hint_visible_ = false;
        if (!sym_chord_used_ && !was_hint) {
          sym_state_ = advance_sticky(sym_state_);
          if (sym_state_ == StickyState::Locked) {
            sym_picker_open_ = !sym_picker_open_;
            out.sym_picker_toggled = true;
          } else if (sym_state_ == StickyState::Off && sym_picker_open_) {
            sym_picker_open_ = false;
            out.sym_picker_toggled = true;
          }
        }
      }
    } else if (key == PhysicalKeyCode::MicOrFn) {
      held_fn_ = pressed;
    }
  }

  constexpr void mark_chord_used_if_modifier_held() noexcept {
    if (is_any_shift_held()) {
      shift_chord_used_ = true;
    }
    if (held_alt_) {
      alt_chord_used_ = true;
    }
    if (held_sym_) {
      sym_chord_used_ = true;
    }
  }

  constexpr void consume_oneshot_modifiers() noexcept {
    if (!is_any_shift_held() && shift_state_ == StickyState::OneShot) {
      shift_state_ = StickyState::Off;
    }
    if (!held_alt_ && alt_state_ == StickyState::OneShot) {
      alt_state_ = StickyState::Off;
    }
    if (!held_sym_ && sym_state_ == StickyState::OneShot) {
      sym_state_ = StickyState::Off;
    }
  }

  [[nodiscard]] constexpr char32_t try_compose_translit_digraph(PhysicalKeyCode second_key,
                                                                bool second_upper) const noexcept {
    if (pending_translit_prev_ == 0U) {
      return 0U;
    }
    const bool first_upper =
        (pending_translit_prev_ >= U'\u0410' && pending_translit_prev_ <= U'\u042F') ||
        pending_translit_prev_ == U'\u0401';
    const bool make_upper = first_upper || second_upper;

    char32_t composed_lower = 0U;
    if (second_key == PhysicalKeyCode::H) {
      if (pending_translit_prev_ == U'з' || pending_translit_prev_ == U'З') {
        composed_lower = U'ж';
      } else if (pending_translit_prev_ == U'с' || pending_translit_prev_ == U'С') {
        composed_lower = U'ш';
      } else if (pending_translit_prev_ == U'ц' || pending_translit_prev_ == U'Ц') {
        composed_lower = U'ч';
      } else if (pending_translit_prev_ == U'ш' || pending_translit_prev_ == U'Ш') {
        composed_lower = U'щ';
      }
    } else if (pending_translit_prev_ == U'й' || pending_translit_prev_ == U'Й') {
      if (second_key == PhysicalKeyCode::O) {
        composed_lower = U'ё';
      } else if (second_key == PhysicalKeyCode::U) {
        composed_lower = U'ю';
      } else if (second_key == PhysicalKeyCode::A) {
        composed_lower = U'я';
      }
    }
    return make_upper ? detail::uppercase_cyrillic_or_ascii(composed_lower) : composed_lower;
  }

  KeyboardLayoutId active_layout_{KeyboardLayoutId::EnglishQwerty};
  KeyboardLayoutId preferred_russian_layout_{KeyboardLayoutId::RussianJcuken};
  AltSymbolLayer alt_layer_{AltSymbolLayer::TDeckKeycapSilkscreen};

  StickyState shift_state_{StickyState::Off};
  StickyState alt_state_{StickyState::Off};
  StickyState sym_state_{StickyState::Off};

  bool held_shift_left_{false};
  bool held_shift_right_{false};
  bool held_alt_{false};
  bool held_sym_{false};
  bool held_fn_{false};

  bool shift_chord_used_{false};
  bool alt_chord_used_{false};
  bool sym_chord_used_{false};

  bool sym_hint_visible_{false};
  bool sym_picker_open_{false};
  bool long_press_uppercase_enabled_{true};
  bool long_press_promoted_{false};

  foundation::MonotonicTime sym_press_time_{};
  PhysicalKeyCode held_letter_{PhysicalKeyCode::None};
  foundation::MonotonicTime held_letter_press_time_{};
  char32_t pending_translit_prev_{0U};
};

namespace detail {

[[nodiscard]] constexpr bool verify_ime_invariants() noexcept {
  InputMethodEngine ime{KeyboardLayoutId::RussianTranslit};
  const auto t0 = foundation::MonotonicTime{1'000'000ULL};
  const auto t1 = foundation::MonotonicTime{50'000'000ULL};

  // 1. Waking with Shift + subsequent key-up must NEVER latch sticky Shift.
  (void)ime.process_physical_key_raw(PhysicalKeyCode::ShiftLeft, KeyAction::Press, t0, true);
  (void)ime.process_physical_key_raw(PhysicalKeyCode::ShiftLeft, KeyAction::Release, t1, false);
  if (ime.effective_modifiers().is_shift_active()) {
    return false;
  }

  // 2. Overlapping ShiftLeft + ShiftRight must stay active when ShiftLeft releases early, and
  //    not latch sticky after chord use.
  (void)ime.process_physical_key_raw(PhysicalKeyCode::ShiftLeft, KeyAction::Press, t0, false);
  (void)ime.process_physical_key_raw(PhysicalKeyCode::ShiftRight, KeyAction::Press, t0, false);
  (void)ime.process_physical_key_raw(PhysicalKeyCode::ShiftLeft, KeyAction::Release, t1, false);
  if (!ime.effective_modifiers().is_shift_active()) {
    return false;
  }
  const auto upper_a =
      ime.process_physical_key_raw(PhysicalKeyCode::A, KeyAction::Press, t1, false);
  if (!upper_a.has_event || upper_a.event.translated_codepoint_utf32 != U'А') {
    return false;
  }
  (void)ime.process_physical_key_raw(PhysicalKeyCode::A, KeyAction::Release, t1, false);
  (void)ime.process_physical_key_raw(PhysicalKeyCode::ShiftRight, KeyAction::Release, t1, false);
  if (ime.effective_modifiers().is_shift_active()) {
    return false;
  }

  // 3. RussianTranslit `Z + H -> ж` must propagate `replace_previous_graphemes == 1U` inside event.
  (void)ime.process_physical_key_raw(PhysicalKeyCode::Z, KeyAction::Press, t1, false);
  (void)ime.process_physical_key_raw(PhysicalKeyCode::Z, KeyAction::Release, t1, false);
  const auto zh = ime.process_physical_key_raw(PhysicalKeyCode::H, KeyAction::Press, t1, false);
  if (!zh.has_event || zh.event.translated_codepoint_utf32 != U'ж' ||
      zh.event.replace_previous_graphemes != 1U) {
    return false;
  }

  // 4. Pure Sym double-tap emits state_notification with `sym_picker_open == true`.
  (void)ime.process_physical_key_raw(PhysicalKeyCode::Sym, KeyAction::Press, t1, false);
  const auto s1_up =
      ime.process_physical_key_raw(PhysicalKeyCode::Sym, KeyAction::Release, t1, false);
  if (!s1_up.has_state_notification ||
      !s1_up.state_notification.effective_modifiers.is_sym_active()) {
    return false;
  }
  (void)ime.process_physical_key_raw(PhysicalKeyCode::Sym, KeyAction::Press, t1, false);
  const auto s2_up =
      ime.process_physical_key_raw(PhysicalKeyCode::Sym, KeyAction::Release, t1, false);
  return s2_up.has_state_notification && s2_up.state_notification.sym_picker_open;
}

}  // namespace detail

static_assert(detail::verify_ime_invariants());

}  // namespace gbx::api::input
