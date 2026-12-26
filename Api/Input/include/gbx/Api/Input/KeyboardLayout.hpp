/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   KeyboardLayout.hpp
 *
 * Layer 2 keyboard, trackball, touch, hotkey, and IME input API header for keyboard layout.
 * Primary types: KeyboardLayoutId, AltSymbolLayer, KeyboardLayout.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Input/PhysicalKeyCode.hpp"

namespace gbx::api::input {

// Selectable 35-key hardware QWERTY text entry layouts (DESIGN_SYSTEM.md §5 & PRODUCT_VISION.md §4).
enum class KeyboardLayoutId : std::uint8_t {
  EnglishQwerty = 0U,
  RussianPhonetic = 1U,  // ЯВЕРТЫУИОП / АСДФГХЙКЛ / ЗЬЦЖБНМ + Sym+Q..U -> Ё/Ю/Ъ/Ш/Щ/Ч/Э
  RussianJcuken = 2U,    // ЙЦУКЕНГШЩЗ / ФЫВАПРОЛД / ЯЧСМИТЬ + Sym+Q..U -> Ё/Х/Ъ/Ж/Э/Б/Ю
  RussianTranslit = 3U,  // Intuitive Latin->Cyrillic translit with digraph helper in IME
};

// Selects how the physical `Alt` key maps numbers and punctuation on the 35-key matrix.
enum class AltSymbolLayer : std::uint8_t {
  TDeckKeycapSilkscreen = 0U,  // Exact digits & symbols printed on LilyGO T-Deck keycaps
  TopRowOneToZero = 1U,        // DESIGN_SYSTEM.md §5 `Alt+Q..P -> 1..9, 0`
};

namespace detail {

inline constexpr std::array<char32_t, 28U> kSymPickerSymbols{{
    U'№',  U'«',  U'»',  U'\u2014', U'\u2026', U'@',  U'#',  U'$',  U'%',  U'&',
    U'*',  U'(',  U')',  U'[',      U']',      U'{',  U'}',  U'<',  U'>',  U'/',
    U'\\', U'|',  U'^',  U'~',      U'`',      U'=',  U'+',  U'_',
}};

[[nodiscard]] constexpr char32_t uppercase_cyrillic_or_ascii(char32_t lower_cp) noexcept {
  if (lower_cp >= U'a' && lower_cp <= U'z') {
    return static_cast<char32_t>(lower_cp - (U'a' - U'A'));
  }
  if (lower_cp >= U'\u0430' && lower_cp <= U'\u044F') {
    return static_cast<char32_t>(lower_cp - 0x20U);  // а..я -> А..Я
  }
  if (lower_cp == U'\u0451') {
    return U'\u0401';  // ё -> Ё
  }
  return lower_cp;
}

}  // namespace detail

class KeyboardLayout {
 public:
  KeyboardLayout() = delete;

  [[nodiscard]] static constexpr bool is_russian(KeyboardLayoutId layout_id) noexcept {
    return layout_id != KeyboardLayoutId::EnglishQwerty;
  }

  // Two-letter uppercase indicator rendered in StatusBar slot `x=170..205` and SoftKeyBar pill.
  [[nodiscard]] static constexpr std::string_view short_badge(KeyboardLayoutId layout_id) noexcept {
    return is_russian(layout_id) ? "RU" : "EN";
  }

  [[nodiscard]] static constexpr std::string_view display_name(
      KeyboardLayoutId layout_id) noexcept {
    switch (layout_id) {
      case KeyboardLayoutId::EnglishQwerty:
        return "English (QWERTY)";
      case KeyboardLayoutId::RussianPhonetic:
        return "Русский (Фонетическая)";
      case KeyboardLayoutId::RussianJcuken:
        return "Русский (ЙЦУКЕН)";
      case KeyboardLayoutId::RussianTranslit:
        return "Русский (Транслит)";
    }
    return "English (QWERTY)";
  }

  // Maps a physical matrix key to its base (or Shift-uppercased) Unicode codepoint.
  [[nodiscard]] static constexpr char32_t map_base_codepoint(KeyboardLayoutId layout_id,
                                                             PhysicalKeyCode key,
                                                             bool uppercase = false) noexcept {
    if (key == PhysicalKeyCode::Space) {
      return U' ';
    }
    if (key == PhysicalKeyCode::Enter) {
      return U'\n';
    }
    if (key == PhysicalKeyCode::CurrencySpeaker) {
      if (layout_id == KeyboardLayoutId::RussianJcuken) {
        return uppercase ? U',' : U'.';
      }
      return uppercase ? U'~' : U'$';
    }

    char32_t lower = 0U;
    switch (layout_id) {
      case KeyboardLayoutId::EnglishQwerty:
        lower = map_english_lower(key);
        break;
      case KeyboardLayoutId::RussianJcuken:
        lower = map_jcuken_lower(key);
        break;
      case KeyboardLayoutId::RussianPhonetic:
        lower = map_phonetic_lower(key);
        break;
      case KeyboardLayoutId::RussianTranslit:
        lower = map_translit_lower(key);
        break;
    }
    return uppercase ? detail::uppercase_cyrillic_or_ascii(lower) : lower;
  }

  // Maps the 7 overflow Cyrillic letters accessed via `Sym + Q..U` on the 26-letter matrix
  // strictly matching DESIGN_SYSTEM.md §5:
  //   - ЙЦУКЕН:      Sym + Q/W/E/R/T/Y/U -> ё / х / ъ / ж / э / б / ю
  //   - Phonetic:    Sym + Q/W/E/R/T/Y/U -> ё / ю / ъ / ш / щ / ч / э
  [[nodiscard]] static constexpr char32_t map_sym_cyrillic_overflow(
      KeyboardLayoutId layout_id, PhysicalKeyCode key, bool uppercase = false) noexcept {
    if (!is_russian(layout_id)) {
      return 0U;
    }
    char32_t lower = 0U;
    if (layout_id == KeyboardLayoutId::RussianJcuken) {
      switch (key) {
        case PhysicalKeyCode::Q: lower = U'ё'; break;
        case PhysicalKeyCode::W: lower = U'х'; break;
        case PhysicalKeyCode::E: lower = U'ъ'; break;
        case PhysicalKeyCode::R: lower = U'ж'; break;
        case PhysicalKeyCode::T: lower = U'э'; break;
        case PhysicalKeyCode::Y: lower = U'б'; break;
        case PhysicalKeyCode::U: lower = U'ю'; break;
        default: break;
      }
    } else {
      switch (key) {
        case PhysicalKeyCode::Q: lower = U'ё'; break;
        case PhysicalKeyCode::W: lower = U'ю'; break;
        case PhysicalKeyCode::E: lower = U'ъ'; break;
        case PhysicalKeyCode::R: lower = U'ш'; break;
        case PhysicalKeyCode::T: lower = U'щ'; break;
        case PhysicalKeyCode::Y: lower = U'ч'; break;
        case PhysicalKeyCode::U: lower = U'э'; break;
        default: break;
      }
    }
    return uppercase ? detail::uppercase_cyrillic_or_ascii(lower) : lower;
  }

  // Maps `Alt + key` numbers & symbols printed on the T-Deck physical keycaps or `Alt+Q..P -> 1..0`.
  [[nodiscard]] static constexpr char32_t map_alt_symbol(
      PhysicalKeyCode key,
      AltSymbolLayer layer = AltSymbolLayer::TDeckKeycapSilkscreen) noexcept {
    if (layer == AltSymbolLayer::TopRowOneToZero) {
      switch (key) {
        case PhysicalKeyCode::Q: return U'1';
        case PhysicalKeyCode::W: return U'2';
        case PhysicalKeyCode::E: return U'3';
        case PhysicalKeyCode::R: return U'4';
        case PhysicalKeyCode::T: return U'5';
        case PhysicalKeyCode::Y: return U'6';
        case PhysicalKeyCode::U: return U'7';
        case PhysicalKeyCode::I: return U'8';
        case PhysicalKeyCode::O: return U'9';
        case PhysicalKeyCode::P: return U'0';
        default: break;
      }
    }

    // Authentic LilyGO T-Deck keycap silkscreen secondary legends:
    switch (key) {
      case PhysicalKeyCode::Q: return U'#';
      case PhysicalKeyCode::W: return U'1';
      case PhysicalKeyCode::E: return U'2';
      case PhysicalKeyCode::R: return U'3';
      case PhysicalKeyCode::T: return U'(';
      case PhysicalKeyCode::Y: return U')';
      case PhysicalKeyCode::U: return U'_';
      case PhysicalKeyCode::I: return U'-';
      case PhysicalKeyCode::O: return U'+';
      case PhysicalKeyCode::P: return U'@';

      case PhysicalKeyCode::A: return U'*';
      case PhysicalKeyCode::S: return U'4';
      case PhysicalKeyCode::D: return U'5';
      case PhysicalKeyCode::F: return U'6';
      case PhysicalKeyCode::G: return U'/';
      case PhysicalKeyCode::H: return U':';
      case PhysicalKeyCode::J: return U';';
      case PhysicalKeyCode::K: return U'\'';
      case PhysicalKeyCode::L: return U'"';

      case PhysicalKeyCode::Z: return U'7';
      case PhysicalKeyCode::X: return U'8';
      case PhysicalKeyCode::C: return U'9';
      case PhysicalKeyCode::V: return U'?';
      case PhysicalKeyCode::B: return U'!';
      case PhysicalKeyCode::N: return U',';
      case PhysicalKeyCode::M: return U'.';
      case PhysicalKeyCode::CurrencySpeaker: return U'0';
      default: return 0U;
    }
  }

  [[nodiscard]] static constexpr std::span<const char32_t> sym_picker_symbols() noexcept {
    return std::span<const char32_t>{detail::kSymPickerSymbols.data(),
                                     detail::kSymPickerSymbols.size()};
  }

 private:
  [[nodiscard]] static constexpr char32_t map_english_lower(PhysicalKeyCode key) noexcept {
    const int idx = alphabetical_letter_index(key);
    return (idx >= 0) ? static_cast<char32_t>(U'a' + static_cast<char32_t>(idx)) : 0U;
  }

  // DESIGN_SYSTEM.md §5 ЙЦУКЕН: ЙЦУКЕНГШЩЗ / ФЫВАПРОЛД / ЯЧСМИТЬ
  [[nodiscard]] static constexpr char32_t map_jcuken_lower(PhysicalKeyCode key) noexcept {
    switch (key) {
      case PhysicalKeyCode::Q: return U'й';
      case PhysicalKeyCode::W: return U'ц';
      case PhysicalKeyCode::E: return U'у';
      case PhysicalKeyCode::R: return U'к';
      case PhysicalKeyCode::T: return U'е';
      case PhysicalKeyCode::Y: return U'н';
      case PhysicalKeyCode::U: return U'г';
      case PhysicalKeyCode::I: return U'ш';
      case PhysicalKeyCode::O: return U'щ';
      case PhysicalKeyCode::P: return U'з';

      case PhysicalKeyCode::A: return U'ф';
      case PhysicalKeyCode::S: return U'ы';
      case PhysicalKeyCode::D: return U'в';
      case PhysicalKeyCode::F: return U'а';
      case PhysicalKeyCode::G: return U'п';
      case PhysicalKeyCode::H: return U'р';
      case PhysicalKeyCode::J: return U'о';
      case PhysicalKeyCode::K: return U'л';
      case PhysicalKeyCode::L: return U'д';

      case PhysicalKeyCode::Z: return U'я';
      case PhysicalKeyCode::X: return U'ч';
      case PhysicalKeyCode::C: return U'с';
      case PhysicalKeyCode::V: return U'м';
      case PhysicalKeyCode::B: return U'и';
      case PhysicalKeyCode::N: return U'т';
      case PhysicalKeyCode::M: return U'ь';
      default: return 0U;
    }
  }

  // DESIGN_SYSTEM.md §5 Phonetic: ЯВЕРТЫУИОП / АСДФГХЙКЛ / ЗЬЦЖБНМ
  [[nodiscard]] static constexpr char32_t map_phonetic_lower(PhysicalKeyCode key) noexcept {
    switch (key) {
      case PhysicalKeyCode::Q: return U'я';
      case PhysicalKeyCode::W: return U'в';
      case PhysicalKeyCode::E: return U'е';
      case PhysicalKeyCode::R: return U'р';
      case PhysicalKeyCode::T: return U'т';
      case PhysicalKeyCode::Y: return U'ы';
      case PhysicalKeyCode::U: return U'у';
      case PhysicalKeyCode::I: return U'и';
      case PhysicalKeyCode::O: return U'о';
      case PhysicalKeyCode::P: return U'п';

      case PhysicalKeyCode::A: return U'а';
      case PhysicalKeyCode::S: return U'с';
      case PhysicalKeyCode::D: return U'д';
      case PhysicalKeyCode::F: return U'ф';
      case PhysicalKeyCode::G: return U'г';
      case PhysicalKeyCode::H: return U'х';
      case PhysicalKeyCode::J: return U'й';
      case PhysicalKeyCode::K: return U'к';
      case PhysicalKeyCode::L: return U'л';

      case PhysicalKeyCode::Z: return U'з';
      case PhysicalKeyCode::X: return U'ь';
      case PhysicalKeyCode::C: return U'ц';
      case PhysicalKeyCode::V: return U'ж';
      case PhysicalKeyCode::B: return U'б';
      case PhysicalKeyCode::N: return U'н';
      case PhysicalKeyCode::M: return U'м';
      default: return 0U;
    }
  }

  [[nodiscard]] static constexpr char32_t map_translit_lower(PhysicalKeyCode key) noexcept {
    switch (key) {
      case PhysicalKeyCode::Q: return U'я';
      case PhysicalKeyCode::W: return U'ш';
      case PhysicalKeyCode::E: return U'е';
      case PhysicalKeyCode::R: return U'р';
      case PhysicalKeyCode::T: return U'т';
      case PhysicalKeyCode::Y: return U'ы';
      case PhysicalKeyCode::U: return U'у';
      case PhysicalKeyCode::I: return U'и';
      case PhysicalKeyCode::O: return U'о';
      case PhysicalKeyCode::P: return U'п';

      case PhysicalKeyCode::A: return U'а';
      case PhysicalKeyCode::S: return U'с';
      case PhysicalKeyCode::D: return U'д';
      case PhysicalKeyCode::F: return U'ф';
      case PhysicalKeyCode::G: return U'г';
      case PhysicalKeyCode::H: return U'ч';
      case PhysicalKeyCode::J: return U'й';
      case PhysicalKeyCode::K: return U'к';
      case PhysicalKeyCode::L: return U'л';

      case PhysicalKeyCode::Z: return U'з';
      case PhysicalKeyCode::X: return U'х';
      case PhysicalKeyCode::C: return U'ц';
      case PhysicalKeyCode::V: return U'в';
      case PhysicalKeyCode::B: return U'б';
      case PhysicalKeyCode::N: return U'н';
      case PhysicalKeyCode::M: return U'м';
      default: return 0U;
    }
  }
};

static_assert(KeyboardLayout::map_base_codepoint(KeyboardLayoutId::RussianJcuken,
                                                 PhysicalKeyCode::Q, true) == U'Й');
static_assert(KeyboardLayout::map_sym_cyrillic_overflow(KeyboardLayoutId::RussianJcuken,
                                                        PhysicalKeyCode::Q, true) == U'Ё');
static_assert(KeyboardLayout::map_alt_symbol(PhysicalKeyCode::W) == U'1');

}  // namespace gbx::api::input
