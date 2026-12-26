/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   PhysicalKeyCode.hpp
 *
 * Layer 2 keyboard, trackball, touch, hotkey, and IME input API header for physical key code.
 * Primary types: PhysicalKeyCode.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <string_view>

namespace gbx::api::input {

// Complete physical key & navigation code enumeration for the LilyGO T-Deck Plus:
//   - 35 physical I2C QWERTY matrix keys (10 + 10 + 10 + 5 physical switches)
//   - 4-way optical trackball pulses + trackball push click
//   - Hardware side/boot key + synthetic communicator navigation keys
enum class PhysicalKeyCode : std::uint8_t {
  None = 0U,

  // Row 1 (10 physical keys): Q W E R T Y U I O P
  Q = 1U,
  W = 2U,
  E = 3U,
  R = 4U,
  T = 5U,
  Y = 6U,
  U = 7U,
  I = 8U,
  O = 9U,
  P = 10U,

  // Row 2 (10 physical keys): A S D F G H J K L Backspace
  A = 11U,
  S = 12U,
  D = 13U,
  F = 14U,
  G = 15U,
  H = 16U,
  J = 17U,
  K = 18U,
  L = 19U,
  Backspace = 20U,

  // Row 3 (10 physical keys): Alt Z X C V B N M DollarOrSpeaker Enter
  Alt = 21U,
  Z = 22U,
  X = 23U,
  C = 24U,
  V = 25U,
  B = 26U,
  N = 27U,
  M = 28U,
  CurrencySpeaker = 29U,  // Dedicated '$' / speaker legend key right of 'M' on T-Deck
  Enter = 30U,

  // Row 4 (5 physical keys): ShiftLeft MicOrFn Space Sym ShiftRight
  ShiftLeft = 31U,
  MicOrFn = 32U,
  Space = 33U,
  Sym = 34U,
  ShiftRight = 35U,

  // Optical trackball discrete cardinal steps + center push switch
  TrackballUp = 40U,
  TrackballDown = 41U,
  TrackballLeft = 42U,
  TrackballRight = 43U,
  TrackballClick = 44U,

  // Chassis side button & synthetic communicator navigation keys (Host SDL2 / USB / Chords)
  SideButton = 50U,
  Home = 51U,
  Back = 52U,
  Menu = 53U,
  Tab = 54U,
  Escape = 55U,
  Delete = 56U,
  PageUp = 57U,
  PageDown = 58U,
  SoftKeyLeft = 59U,
  SoftKeyCenter = 60U,
  SoftKeyRight = 61U,
};

inline constexpr std::uint8_t kTDeckPhysicalMatrixKeyCount = 35U;

[[nodiscard]] constexpr bool is_physical_matrix_key(PhysicalKeyCode code) noexcept {
  const auto raw = static_cast<std::uint8_t>(code);
  return raw >= 1U && raw <= kTDeckPhysicalMatrixKeyCount;
}

[[nodiscard]] constexpr bool is_modifier_key(PhysicalKeyCode code) noexcept {
  return code == PhysicalKeyCode::ShiftLeft || code == PhysicalKeyCode::ShiftRight ||
         code == PhysicalKeyCode::Alt || code == PhysicalKeyCode::Sym ||
         code == PhysicalKeyCode::MicOrFn;
}

[[nodiscard]] constexpr bool is_trackball_key(PhysicalKeyCode code) noexcept {
  const auto raw = static_cast<std::uint8_t>(code);
  return raw >= static_cast<std::uint8_t>(PhysicalKeyCode::TrackballUp) &&
         raw <= static_cast<std::uint8_t>(PhysicalKeyCode::TrackballClick);
}

// Returns `[0, 25]` for Latin physical letter keys `A..Z` (alphabetical index) or `-1` otherwise.
[[nodiscard]] constexpr int alphabetical_letter_index(PhysicalKeyCode code) noexcept {
  switch (code) {
    case PhysicalKeyCode::A: return 0;
    case PhysicalKeyCode::B: return 1;
    case PhysicalKeyCode::C: return 2;
    case PhysicalKeyCode::D: return 3;
    case PhysicalKeyCode::E: return 4;
    case PhysicalKeyCode::F: return 5;
    case PhysicalKeyCode::G: return 6;
    case PhysicalKeyCode::H: return 7;
    case PhysicalKeyCode::I: return 8;
    case PhysicalKeyCode::J: return 9;
    case PhysicalKeyCode::K: return 10;
    case PhysicalKeyCode::L: return 11;
    case PhysicalKeyCode::M: return 12;
    case PhysicalKeyCode::N: return 13;
    case PhysicalKeyCode::O: return 14;
    case PhysicalKeyCode::P: return 15;
    case PhysicalKeyCode::Q: return 16;
    case PhysicalKeyCode::R: return 17;
    case PhysicalKeyCode::S: return 18;
    case PhysicalKeyCode::T: return 19;
    case PhysicalKeyCode::U: return 20;
    case PhysicalKeyCode::V: return 21;
    case PhysicalKeyCode::W: return 22;
    case PhysicalKeyCode::X: return 23;
    case PhysicalKeyCode::Y: return 24;
    case PhysicalKeyCode::Z: return 25;
    default: return -1;
  }
}

[[nodiscard]] constexpr bool is_letter_key(PhysicalKeyCode code) noexcept {
  return alphabetical_letter_index(code) >= 0;
}

// DESIGN_SYSTEM.md §5 rule: auto-repeat (350 ms delay, 85 ms interval) is permitted for cursor
// movement, scrolling, character entry, and deletion — NEVER for Enter/Confirm/Launch/Radio toggle.
[[nodiscard]] constexpr bool allows_key_repeat(PhysicalKeyCode code) noexcept {
  if (is_letter_key(code) || code == PhysicalKeyCode::Space ||
      code == PhysicalKeyCode::CurrencySpeaker) {
    return true;
  }
  switch (code) {
    case PhysicalKeyCode::Backspace:
    case PhysicalKeyCode::Delete:
    case PhysicalKeyCode::TrackballUp:
    case PhysicalKeyCode::TrackballDown:
    case PhysicalKeyCode::TrackballLeft:
    case PhysicalKeyCode::TrackballRight:
    case PhysicalKeyCode::PageUp:
    case PhysicalKeyCode::PageDown:
      return true;
    default:
      return false;
  }
}

[[nodiscard]] constexpr std::string_view key_code_name(PhysicalKeyCode code) noexcept {
  switch (code) {
    case PhysicalKeyCode::None: return "None";
    case PhysicalKeyCode::Q: return "Q";
    case PhysicalKeyCode::W: return "W";
    case PhysicalKeyCode::E: return "E";
    case PhysicalKeyCode::R: return "R";
    case PhysicalKeyCode::T: return "T";
    case PhysicalKeyCode::Y: return "Y";
    case PhysicalKeyCode::U: return "U";
    case PhysicalKeyCode::I: return "I";
    case PhysicalKeyCode::O: return "O";
    case PhysicalKeyCode::P: return "P";
    case PhysicalKeyCode::A: return "A";
    case PhysicalKeyCode::S: return "S";
    case PhysicalKeyCode::D: return "D";
    case PhysicalKeyCode::F: return "F";
    case PhysicalKeyCode::G: return "G";
    case PhysicalKeyCode::H: return "H";
    case PhysicalKeyCode::J: return "J";
    case PhysicalKeyCode::K: return "K";
    case PhysicalKeyCode::L: return "L";
    case PhysicalKeyCode::Backspace: return "Backspace";
    case PhysicalKeyCode::Alt: return "Alt";
    case PhysicalKeyCode::Z: return "Z";
    case PhysicalKeyCode::X: return "X";
    case PhysicalKeyCode::C: return "C";
    case PhysicalKeyCode::V: return "V";
    case PhysicalKeyCode::B: return "B";
    case PhysicalKeyCode::N: return "N";
    case PhysicalKeyCode::M: return "M";
    case PhysicalKeyCode::CurrencySpeaker: return "Currency";
    case PhysicalKeyCode::Enter: return "Enter";
    case PhysicalKeyCode::ShiftLeft: return "ShiftLeft";
    case PhysicalKeyCode::MicOrFn: return "Fn";
    case PhysicalKeyCode::Space: return "Space";
    case PhysicalKeyCode::Sym: return "Sym";
    case PhysicalKeyCode::ShiftRight: return "ShiftRight";
    case PhysicalKeyCode::TrackballUp: return "TrackballUp";
    case PhysicalKeyCode::TrackballDown: return "TrackballDown";
    case PhysicalKeyCode::TrackballLeft: return "TrackballLeft";
    case PhysicalKeyCode::TrackballRight: return "TrackballRight";
    case PhysicalKeyCode::TrackballClick: return "TrackballClick";
    case PhysicalKeyCode::SideButton: return "SideButton";
    case PhysicalKeyCode::Home: return "Home";
    case PhysicalKeyCode::Back: return "Back";
    case PhysicalKeyCode::Menu: return "Menu";
    case PhysicalKeyCode::Tab: return "Tab";
    case PhysicalKeyCode::Escape: return "Escape";
    case PhysicalKeyCode::Delete: return "Delete";
    case PhysicalKeyCode::PageUp: return "PageUp";
    case PhysicalKeyCode::PageDown: return "PageDown";
    case PhysicalKeyCode::SoftKeyLeft: return "SoftKeyLeft";
    case PhysicalKeyCode::SoftKeyCenter: return "SoftKeyCenter";
    case PhysicalKeyCode::SoftKeyRight: return "SoftKeyRight";
  }
  return "Unknown";
}

}  // namespace gbx::api::input
