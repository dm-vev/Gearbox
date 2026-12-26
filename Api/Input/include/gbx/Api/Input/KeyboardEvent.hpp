/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   KeyboardEvent.hpp
 *
 * Layer 2 keyboard, trackball, touch, hotkey, and IME input API header for keyboard event.
 * Primary types: KeyAction, KeyboardEvent.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::input {

enum class KeyAction : std::uint8_t {
  Press = 0U,
  Repeat = 1U,
  Release = 2U,
};

// Keyboard event carrying both the unmapped physical matrix `PhysicalKeyCode` (used for invariant
// shortcut matching per DESIGN_SYSTEM.md §5: "Системные сочетания сопоставлять по keycode") AND
// the active-layout-translated UTF-32 / UTF-8 text payload ("ввод текста — по utf8").
struct KeyboardEvent {
  PhysicalKeyCode physical_key{PhysicalKeyCode::None};
  KeyAction action{KeyAction::Press};
  KeyModifiers modifiers{};
  char32_t translated_codepoint_utf32{0U};
  std::array<char, 5U> utf8_bytes{};
  std::uint8_t utf8_length{0U};
  // Number of preceding committed graphemes in the active text editor to replace with
  // `utf8_view()` (e.g. `1` for 420ms press-and-hold uppercase `a -> A` or `RussianTranslit`
  // digraph composition `з + h -> ж`, `й + a -> я`).
  std::uint8_t replace_previous_graphemes{0U};
  // DESIGN_SYSTEM.md §1: "Первое событие пробуждения не активирует выделенный пункт."
  bool woke_from_sleep{false};
  foundation::MonotonicTime timestamp{};

  [[nodiscard]] static constexpr KeyboardEvent make(
      PhysicalKeyCode key, KeyAction act, KeyModifiers mods = KeyModifiers{},
      char32_t codepoint = 0U, foundation::MonotonicTime event_time = foundation::MonotonicTime{},
      bool wake_event = false, std::uint8_t replace_previous_count = 0U) noexcept {
    KeyboardEvent ev{};
    ev.physical_key = key;
    ev.action = act;
    ev.modifiers = mods;
    ev.replace_previous_graphemes = replace_previous_count;
    ev.woke_from_sleep = wake_event;
    ev.timestamp = event_time;
    ev.set_translated_codepoint(codepoint);
    return ev;
  }

  constexpr void set_translated_codepoint(char32_t codepoint) noexcept {
    translated_codepoint_utf32 = codepoint;
    utf8_bytes = {};
    utf8_length = 0U;
    if (codepoint != 0U) {
      char encoded[4]{};
      const std::uint8_t count = foundation::utf8::encode_one(codepoint, encoded);
      for (std::uint8_t i = 0U; i < count; ++i) {
        utf8_bytes[i] = encoded[i];
      }
      utf8_bytes[count] = '\0';
      utf8_length = count;
    }
  }

  [[nodiscard]] constexpr std::string_view utf8_view() const noexcept {
    return std::string_view{utf8_bytes.data(), utf8_length};
  }

  [[nodiscard]] constexpr bool has_text() const noexcept {
    return utf8_length > 0U && translated_codepoint_utf32 >= 0x20U;
  }

  [[nodiscard]] constexpr bool is_press() const noexcept { return action == KeyAction::Press; }
  [[nodiscard]] constexpr bool is_repeat() const noexcept { return action == KeyAction::Repeat; }
  [[nodiscard]] constexpr bool is_release() const noexcept { return action == KeyAction::Release; }

  [[nodiscard]] constexpr bool is_press_or_repeat() const noexcept {
    return action == KeyAction::Press || action == KeyAction::Repeat;
  }

  // Returns true when a non-modifier physical key is actuated with `Sym`, `Alt`, `Ctrl`, or `Fn`.
  [[nodiscard]] constexpr bool is_shortcut_chord() const noexcept {
    return !is_modifier_key(physical_key) && modifiers.has_command_modifier();
  }

  // Matches a physical key + logical active modifier chord (regardless of EN/RU active layout).
  [[nodiscard]] constexpr bool matches_chord(PhysicalKeyCode expected_key,
                                             bool require_sym = false, bool require_alt = false,
                                             bool require_shift = false,
                                             bool require_ctrl = false) const noexcept {
    if (physical_key != expected_key) {
      return false;
    }
    return (modifiers.is_sym_active() == require_sym) &&
           (modifiers.is_alt_active() == require_alt) &&
           (modifiers.is_shift_active() == require_shift) &&
           (modifiers.is_ctrl_active() == require_ctrl);
  }
};

static_assert(KeyboardEvent::make(PhysicalKeyCode::Q, KeyAction::Press, KeyModifiers{}, U'й')
                  .utf8_view() == "й");

}  // namespace gbx::api::input
