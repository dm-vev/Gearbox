/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   QwertyLayoutMapper.cpp
 *
 * Implementation of the table-driven 35-key QWERTY/JCUKEN/Phonetic keyboard
 * layout mapper with Shift/Alt/Sym layer resolution and UTF-8 encoding.
 */

#include "gbx/Hardware/Controllers/QwertyLayoutMapper.hpp"

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::hardware::controllers
{

namespace
{

struct LetterKeyEntry
{
    char asciiLower;
    char32_t jcukenBase;
    char32_t jcukenAlt;
    char32_t phoneticBase;
    char32_t phoneticAlt;
    char32_t symChar;
};

// Exact 26-letter scan order on the LilyGO T-Deck 35-key matrix:
// indices 0..9 (Row 0), 10..18 (Row 1), 21..27 (Row 2).
constexpr std::array<LetterKeyEntry, QwertyLayoutMapper::kLetterKeyCount> kLetterTable{{
    {'q', U'\u0439', U'~', U'\u044F', U'~', U'1'},
    {'w', U'\u0446', U'^', U'\u0448', U'\u0449', U'2'},
    {'e', U'\u0443', U'\u0451', U'\u0435', U'\u0451', U'3'},
    {'r', U'\u043A', U'%', U'\u0440', U'%', U'4'},
    {'t', U'\u0435', U'&', U'\u0442', U'&', U'5'},
    {'y', U'\u043D', U'[', U'\u044B', U'[', U'6'},
    {'u', U'\u0433', U']', U'\u0443', U'\u044E', U'7'},
    {'i', U'\u0448', U'<', U'\u0438', U'<', U'8'},
    {'o', U'\u0449', U'\u044A', U'\u043E', U'>', U'9'},
    {'p', U'\u0437', U'\u0445', U'\u043F', U'`', U'0'},
    {'a', U'\u0444', U'|', U'\u0430', U'|', U'*'},
    {'s', U'\u044B', U'\\', U'\u0441', U'\u044D', U'/'},
    {'d', U'\u0432', U'{', U'\u0434', U'{', U'+'},
    {'f', U'\u0430', U'}', U'\u0444', U'}', U'-'},
    {'g', U'\u043F', U'=', U'\u0433', U'\u0436', U'='},
    {'h', U'\u0440', U':', U'\u0445', U':', U'('},
    {'j', U'\u043E', U';', U'\u0439', U';', U')'},
    {'k', U'\u043B', U'\u044D', U'\u043A', U'\'', U';'},
    {'l', U'\u0434', U'\u0436', U'\u043B', U'"', U':'},
    {'z', U'\u044F', U'!', U'\u0437', U'!', U'?'},
    {'x', U'\u0447', U'?', U'\u044C', U'\u044A', U'!'},
    {'c', U'\u0441', U',', U'\u0446', U'\u0447', U','},
    {'v', U'\u043C', U'.', U'\u0432', U'.', U'.'},
    {'b', U'\u0438', U'_', U'\u0431', U'_', U'_'},
    {'n', U'\u0442', U'\u0431', U'\u043D', U'@', U'@'},
    {'m', U'\u044C', U'\u044E', U'\u043C', U'#', U'#'},
}};

[[nodiscard]] constexpr std::int8_t ScanIndexToLetterIndex(std::uint8_t scanIndex) noexcept
{
    if (scanIndex <= 18U)
    {
        return static_cast<std::int8_t>(scanIndex);
    }
    if (scanIndex >= 21U && scanIndex <= 27U)
    {
        return static_cast<std::int8_t>(scanIndex - 2U);
    }
    return -1;
}

[[nodiscard]] constexpr std::uint8_t LetterIndexToScanIndex(std::size_t letterIndex) noexcept
{
    return static_cast<std::uint8_t>((letterIndex <= 18U) ? letterIndex : (letterIndex + 2U));
}

[[nodiscard]] char32_t SelectEnglishCodepoint(const LetterKeyEntry& entry, bool shift, bool alt,
                                              bool sym) noexcept
{
    if (sym)
    {
        return entry.symChar;
    }
    if (alt && entry.jcukenAlt < 0x80U)
    {
        return entry.jcukenAlt;
    }
    const char ch = shift ? foundation::AsciiText::ToUpper(entry.asciiLower) : entry.asciiLower;
    return static_cast<char32_t>(ch);
}

[[nodiscard]] char32_t SelectCyrillicCodepoint(const LetterKeyEntry& entry, QwertyLayout layout,
                                               bool shift, bool alt, bool sym) noexcept
{
    if (sym)
    {
        return entry.symChar;
    }
    const char32_t cp = (layout == QwertyLayout::RussianJcuken)
                            ? (alt ? entry.jcukenAlt : entry.jcukenBase)
                            : (alt ? entry.phoneticAlt : entry.phoneticBase);
    return shift ? QwertyLayoutMapper::ToUppercaseCyrillic(cp) : cp;
}

} // namespace

QwertyLayoutMapper::QwertyLayoutMapper(QwertyLayout initialLayout) noexcept
    : m_layout(initialLayout)
{
}

void QwertyLayoutMapper::SetLayout(QwertyLayout layout) noexcept
{
    m_layout = layout;
}

QwertyLayout QwertyLayoutMapper::Layout() const noexcept
{
    return m_layout;
}

QwertyLayout QwertyLayoutMapper::CycleLayout() noexcept
{
    switch (m_layout)
    {
    case QwertyLayout::English:
        m_layout = QwertyLayout::RussianJcuken;
        break;
    case QwertyLayout::RussianJcuken:
        m_layout = QwertyLayout::RussianPhonetic;
        break;
    case QwertyLayout::RussianPhonetic:
        m_layout = QwertyLayout::English;
        break;
    }
    return m_layout;
}

std::string_view QwertyLayoutMapper::LayoutName(QwertyLayout layout) noexcept
{
    switch (layout)
    {
    case QwertyLayout::English:
        return "EN";
    case QwertyLayout::RussianJcuken:
        return "RU-JCUKEN";
    case QwertyLayout::RussianPhonetic:
        return "RU-PHONETIC";
    }
    return "EN";
}

MappedKeyResult
QwertyLayoutMapper::TranslateScanIndex(std::uint8_t scanIndex,
                                       abstract::KeyboardModifierMask modifiers) const noexcept
{
    if (scanIndex >= kPhysicalKeyCount)
    {
        return {};
    }
    const QwertySpecialKey special = SpecialKeyForScanIndex(scanIndex);
    if (special != QwertySpecialKey::None)
    {
        if (special == QwertySpecialKey::Currency)
        {
            const char32_t cp =
                IsSymActive(modifiers) ? U'\'' : (IsShiftActive(modifiers) ? U'"' : U'$');
            MappedKeyResult result = MakeCharacterResult(cp);
            result.specialKey = special;
            return result;
        }
        return MakeSpecialResult(special);
    }

    const std::int8_t letterIndex = ScanIndexToLetterIndex(scanIndex);
    if (letterIndex < 0 || static_cast<std::size_t>(letterIndex) >= kLetterTable.size())
    {
        return {};
    }
    const auto letterIdx = static_cast<unsigned char>(letterIndex);
    const LetterKeyEntry& entry = kLetterTable[letterIdx];
    const bool shift = IsShiftActive(modifiers);
    const bool alt = IsAltActive(modifiers);
    const bool sym = IsSymActive(modifiers);
    const char32_t codepoint = (m_layout == QwertyLayout::English)
                                   ? SelectEnglishCodepoint(entry, shift, alt, sym)
                                   : SelectCyrillicCodepoint(entry, m_layout, shift, alt, sym);
    return MakeCharacterResult(codepoint);
}

MappedKeyResult
QwertyLayoutMapper::TranslateAscii(char asciiKey,
                                   abstract::KeyboardModifierMask modifiers) const noexcept
{
    if (asciiKey == '\b' || asciiKey == 0x7F)
    {
        return MakeSpecialResult(QwertySpecialKey::Backspace);
    }
    if (asciiKey == '\n' || asciiKey == '\r')
    {
        return MakeSpecialResult(QwertySpecialKey::Enter);
    }
    if (asciiKey == ' ')
    {
        return MakeSpecialResult(QwertySpecialKey::Space);
    }
    if (asciiKey == '$')
    {
        return TranslateScanIndex(28U, modifiers);
    }
    const auto scanOrErr = FindScanIndexForAscii(asciiKey);
    if (!scanOrErr.has_value())
    {
        return MakeCharacterResult(static_cast<char32_t>(static_cast<unsigned char>(asciiKey)));
    }
    return TranslateScanIndex(scanOrErr.value(), modifiers);
}

foundation::Expected<std::uint8_t> QwertyLayoutMapper::FindScanIndexForAscii(char asciiKey) noexcept
{
    const char lower = foundation::AsciiText::ToLower(asciiKey);
    for (std::size_t i = 0U; i < kLetterTable.size(); ++i)
    {
        if (kLetterTable[i].asciiLower == lower)
        {
            return LetterIndexToScanIndex(i);
        }
    }
    return foundation::Status{foundation::StatusCode::NotFound};
}

QwertySpecialKey QwertyLayoutMapper::SpecialKeyForScanIndex(std::uint8_t scanIndex) noexcept
{
    switch (scanIndex)
    {
    case 19U:
        return QwertySpecialKey::Backspace;
    case 20U:
        return QwertySpecialKey::Alt;
    case 28U:
        return QwertySpecialKey::Currency;
    case 29U:
        return QwertySpecialKey::ShiftLeft;
    case 30U:
        return QwertySpecialKey::Microphone;
    case 31U:
        return QwertySpecialKey::Space;
    case 32U:
        return QwertySpecialKey::Enter;
    case 33U:
        return QwertySpecialKey::ShiftRight;
    case 34U:
        return QwertySpecialKey::Symbol;
    default:
        return QwertySpecialKey::None;
    }
}

char32_t QwertyLayoutMapper::ToUppercaseCyrillic(char32_t codepoint) noexcept
{
    if ((codepoint >= U'\u0430' && codepoint <= U'\u044F') ||
        (codepoint >= U'a' && codepoint <= U'z'))
    {
        return codepoint - 0x20U;
    }
    return (codepoint == U'\u0451') ? U'\u0401' : codepoint;
}

bool QwertyLayoutMapper::IsShiftActive(abstract::KeyboardModifierMask modifiers) noexcept
{
    return modifiers.has(abstract::KeyboardModifierBit::Shift) ||
           modifiers.has(abstract::KeyboardModifierBit::ShiftLock);
}

bool QwertyLayoutMapper::IsAltActive(abstract::KeyboardModifierMask modifiers) noexcept
{
    return modifiers.has(abstract::KeyboardModifierBit::Alt) ||
           modifiers.has(abstract::KeyboardModifierBit::AltLock);
}

bool QwertyLayoutMapper::IsSymActive(abstract::KeyboardModifierMask modifiers) noexcept
{
    return modifiers.has(abstract::KeyboardModifierBit::Symbol);
}

MappedKeyResult QwertyLayoutMapper::MakeCharacterResult(char32_t codepoint) noexcept
{
    MappedKeyResult result{};
    result.codepoint = codepoint;
    result.utf8Length = foundation::utf8::encode_one(codepoint, result.utf8Bytes.data());
    result.valid = (result.utf8Length > 0U);
    return result;
}

MappedKeyResult QwertyLayoutMapper::MakeSpecialResult(QwertySpecialKey key,
                                                      char32_t codepoint) noexcept
{
    char32_t mapped = codepoint;
    if (key == QwertySpecialKey::Space)
    {
        mapped = U' ';
    }
    else if (key == QwertySpecialKey::Enter)
    {
        mapped = U'\n';
    }
    else if (key == QwertySpecialKey::Backspace)
    {
        mapped = U'\b';
    }
    MappedKeyResult result = (mapped != 0U) ? MakeCharacterResult(mapped) : MappedKeyResult{};
    result.specialKey = key;
    result.valid = true;
    result.isModifier =
        (key == QwertySpecialKey::ShiftLeft || key == QwertySpecialKey::ShiftRight ||
         key == QwertySpecialKey::Alt || key == QwertySpecialKey::Symbol);
    return result;
}

} // namespace gbx::hardware::controllers
