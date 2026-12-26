/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   QwertyLayoutMapper.hpp
 *
 * Pure table-driven mapper for a 35-key physical QWERTY matrix supporting
 * English, Russian JCUKEN, and Russian Phonetic layouts with Shift, Alt, and
 * Sym layers and UTF-8 encoding.
 *
 * Invariants:
 *   - All translation tables are `constexpr`; zero dynamic allocation.
 *   - Out-of-range scan indices return an invalid default `MappedKeyResult`.
 *
 * Concurrency:
 *   - Stateless lookup helpers are reentrant; instance `m_layout` is caller-owned.
 */

#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Hardware/Abstract/InputDevices.hpp"

namespace gbx::hardware::controllers
{

/// @brief Active character layout for the 35-key physical QWERTY keyboard.
enum class QwertyLayout : std::uint8_t
{
    English = 0,         ///< Standard US-ASCII Latin layout.
    RussianJcuken = 1,   ///< Traditional Russian JCUKEN Cyrillic layout.
    RussianPhonetic = 2, ///< Transliterated Russian phonetic Cyrillic layout.
};

/// @brief Non-printable physical key actions on the 35-key matrix.
enum class QwertySpecialKey : std::uint8_t
{
    None = 0,       ///< Ordinary printable character key.
    Backspace = 1,  ///< Delete previous character.
    Enter = 2,      ///< Confirm / newline key.
    Space = 3,      ///< Spacebar.
    ShiftLeft = 4,  ///< Left Shift modifier.
    ShiftRight = 5, ///< Right Shift modifier.
    Alt = 6,        ///< Alternate character / symbol layer modifier.
    Symbol = 7,     ///< Numeric / punctuation Symbol layer modifier.
    Microphone = 8, ///< Dedicated voice/microphone action key.
    Currency = 9,   ///< Currency / quote key (`$`, `"`, `'`).
};

/// @brief Output of mapping a physical scan index with active modifiers and layout.
struct MappedKeyResult
{
    char32_t codepoint{0U};                              ///< Decoded Unicode scalar value.
    QwertySpecialKey specialKey{QwertySpecialKey::None}; ///< Special/modifier key identity.
    std::array<char, 4> utf8Bytes{};                     ///< UTF-8 encoded byte sequence.
    std::uint8_t utf8Length{0U};                         ///< Valid byte count in `utf8Bytes`.
    bool isModifier{false};                              ///< True for Shift/Alt/Sym keys.
    bool valid{false};                                   ///< True when mapping succeeded.

    /// @brief Returns a non-owning UTF-8 view over `utf8Bytes[0..utf8Length)`.
    [[nodiscard]] std::string_view Utf8View() const noexcept
    {
        return std::string_view{utf8Bytes.data(), utf8Length};
    }
};

/// @brief Table-driven mapper for a 35-key QWERTY keyboard with EN/RU-JCUKEN/RU-Phonetic layers.
///
/// Physical scan index order:
///   Row 0 (0..9):   Q W E R T Y U I O P
///   Row 1 (10..19): A S D F G H J K L Backspace
///   Row 2 (20..28): Alt Z X C V B N M $
///   Row 3 (29..34): LShift Mic Space Enter RShift Sym
class QwertyLayoutMapper
{
public:
    static constexpr std::uint8_t kPhysicalKeyCount = 35U;
    static constexpr std::uint8_t kLetterKeyCount = 26U;

    /// @brief Initializes the mapper with the requested starting keyboard layout.
    explicit QwertyLayoutMapper(QwertyLayout initialLayout = QwertyLayout::English) noexcept;

    /// @brief Sets the active character layout.
    void SetLayout(QwertyLayout layout) noexcept;

    /// @brief Returns the currently active character layout.
    [[nodiscard]] QwertyLayout Layout() const noexcept;

    /// @brief Advances to the next layout in sequence (EN -> JCUKEN -> Phonetic -> EN).
    QwertyLayout CycleLayout() noexcept;

    /// @brief Returns a short display label for `layout` (e.g. `"EN"`, `"RU-JCUKEN"`).
    [[nodiscard]] static std::string_view LayoutName(QwertyLayout layout) noexcept;

    /// @brief Translates a physical matrix scan index `[0, 34]` using `modifiers`.
    [[nodiscard]] MappedKeyResult
    TranslateScanIndex(std::uint8_t scanIndex,
                       abstract::KeyboardModifierMask modifiers) const noexcept;

    /// @brief Translates a cooked ASCII key byte through the active layout and modifiers.
    [[nodiscard]] MappedKeyResult
    TranslateAscii(char asciiKey, abstract::KeyboardModifierMask modifiers) const noexcept;

    /// @brief Resolves an ASCII letter to its physical scan index, or `NotFound`.
    [[nodiscard]] static foundation::Expected<std::uint8_t>
    FindScanIndexForAscii(char asciiKey) noexcept;

    /// @brief Returns the special key role associated with `scanIndex`, if any.
    [[nodiscard]] static QwertySpecialKey SpecialKeyForScanIndex(std::uint8_t scanIndex) noexcept;

    /// @brief Converts lowercase Cyrillic/Latin letters (including `ё`) to uppercase.
    [[nodiscard]] static char32_t ToUppercaseCyrillic(char32_t codepoint) noexcept;

private:
    [[nodiscard]] static bool IsShiftActive(abstract::KeyboardModifierMask modifiers) noexcept;
    [[nodiscard]] static bool IsAltActive(abstract::KeyboardModifierMask modifiers) noexcept;
    [[nodiscard]] static bool IsSymActive(abstract::KeyboardModifierMask modifiers) noexcept;
    [[nodiscard]] static MappedKeyResult MakeCharacterResult(char32_t codepoint) noexcept;
    [[nodiscard]] static MappedKeyResult MakeSpecialResult(QwertySpecialKey key,
                                                           char32_t codepoint = 0U) noexcept;

    QwertyLayout m_layout{QwertyLayout::English};
};

} // namespace gbx::hardware::controllers
