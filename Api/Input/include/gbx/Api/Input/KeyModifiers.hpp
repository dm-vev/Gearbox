/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   KeyModifiers.hpp
 *
 * Layer 2 keyboard, trackball, touch, hotkey, and IME input API header for key modifiers.
 * Primary types: KeyModifierFlag, KeyModifiers.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Flags.hpp"

namespace gbx::api::input {

// Simultaneous chord AND Nokia/BlackBerry sticky/locked modifier bitflags.
enum class KeyModifierFlag : std::uint32_t {
  None = 0U,
  Shift = (1U << 0),
  ShiftLocked = (1U << 1),
  Alt = (1U << 2),
  AltLocked = (1U << 3),
  Sym = (1U << 4),
  SymLocked = (1U << 5),
  Ctrl = (1U << 6),
  Fn = (1U << 7),
};

class KeyModifiers : public foundation::Flags<KeyModifierFlag> {
 public:
  using Base = foundation::Flags<KeyModifierFlag>;
  using Base::Base;

  constexpr KeyModifiers() noexcept = default;
  constexpr KeyModifiers(Base base_flags) noexcept : Base(base_flags) {}

  static constexpr KeyModifierFlag None = KeyModifierFlag::None;
  static constexpr KeyModifierFlag Shift = KeyModifierFlag::Shift;
  static constexpr KeyModifierFlag ShiftLocked = KeyModifierFlag::ShiftLocked;
  static constexpr KeyModifierFlag Alt = KeyModifierFlag::Alt;
  static constexpr KeyModifierFlag AltLocked = KeyModifierFlag::AltLocked;
  static constexpr KeyModifierFlag Sym = KeyModifierFlag::Sym;
  static constexpr KeyModifierFlag SymLocked = KeyModifierFlag::SymLocked;
  static constexpr KeyModifierFlag Ctrl = KeyModifierFlag::Ctrl;
  static constexpr KeyModifierFlag Fn = KeyModifierFlag::Fn;

  [[nodiscard]] constexpr bool is_shift_active() const noexcept {
    return has(KeyModifierFlag::Shift) || has(KeyModifierFlag::ShiftLocked);
  }

  [[nodiscard]] constexpr bool is_alt_active() const noexcept {
    return has(KeyModifierFlag::Alt) || has(KeyModifierFlag::AltLocked);
  }

  [[nodiscard]] constexpr bool is_sym_active() const noexcept {
    return has(KeyModifierFlag::Sym) || has(KeyModifierFlag::SymLocked);
  }

  [[nodiscard]] constexpr bool is_ctrl_active() const noexcept {
    return has(KeyModifierFlag::Ctrl);
  }

  [[nodiscard]] constexpr bool is_fn_active() const noexcept {
    return has(KeyModifierFlag::Fn);
  }

  // True if any command/layer chord modifier (`Alt`, `Sym`, `Ctrl`, or `Fn`) is engaged.
  [[nodiscard]] constexpr bool has_command_modifier() const noexcept {
    return is_alt_active() || is_sym_active() || is_ctrl_active() || is_fn_active();
  }

  // Compact 3-char uppercase badge text rendered inside `SoftKeyBar` / `StatusBar` when sticky
  // modifiers are active.
  [[nodiscard]] constexpr std::string_view indicator_badge() const noexcept {
    if (has(KeyModifierFlag::SymLocked)) {
      return "SYM*";
    }
    if (has(KeyModifierFlag::Sym)) {
      return "SYM";
    }
    if (has(KeyModifierFlag::AltLocked)) {
      return "ALT*";
    }
    if (has(KeyModifierFlag::Alt)) {
      return "ALT";
    }
    if (has(KeyModifierFlag::ShiftLocked)) {
      return "CAP";
    }
    if (has(KeyModifierFlag::Shift)) {
      return "SHF";
    }
    if (has(KeyModifierFlag::Fn)) {
      return "FN";
    }
    if (has(KeyModifierFlag::Ctrl)) {
      return "CTL";
    }
    return {};
  }

  [[nodiscard]] constexpr KeyModifiers operator|(KeyModifiers rhs) const noexcept {
    return KeyModifiers{static_cast<Base>(*this) | static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr KeyModifiers operator&(KeyModifiers rhs) const noexcept {
    return KeyModifiers{static_cast<Base>(*this) & static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr KeyModifiers operator~() const noexcept {
    return KeyModifiers{~static_cast<Base>(*this)};
  }

  constexpr KeyModifiers& operator|=(KeyModifiers rhs) noexcept {
    static_cast<Base&>(*this) |= static_cast<Base>(rhs);
    return *this;
  }

  constexpr KeyModifiers& operator&=(KeyModifiers rhs) noexcept {
    static_cast<Base&>(*this) &= static_cast<Base>(rhs);
    return *this;
  }

  [[nodiscard]] constexpr bool operator==(const KeyModifiers&) const noexcept = default;
};

[[nodiscard]] constexpr KeyModifiers operator|(KeyModifierFlag lhs, KeyModifierFlag rhs) noexcept {
  return KeyModifiers{lhs} | KeyModifiers{rhs};
}

[[nodiscard]] constexpr KeyModifiers operator|(KeyModifiers lhs, KeyModifierFlag rhs) noexcept {
  return lhs | KeyModifiers{rhs};
}

[[nodiscard]] constexpr KeyModifiers operator|(KeyModifierFlag lhs, KeyModifiers rhs) noexcept {
  return KeyModifiers{lhs} | rhs;
}

}  // namespace gbx::api::input
