#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Hardware/Abstract/InputDevices.hpp"

namespace gbx::hardware::controllers
{

// Active character layout for the 35-key physical QWERTY keyboard.
enum class QwertyLayout : std::uint8_t
{
    English = 0,
    RussianJcuken = 1,
    RussianPhonetic = 2,
};

// Non-printable physical key actions on the T-Deck 35-key matrix.
enum class QwertySpecialKey : std::uint8_t
{
    None = 0,
    Backspace = 1,
    Enter = 2,
    Space = 3,
    ShiftLeft = 4,
    ShiftRight = 5,
    Alt = 6,
    Symbol = 7,
    Microphone = 8,
    Currency = 9,
};

// Output of mapping a physical scan index with active modifiers and layout.
struct MappedKeyResult
{
    char32_t codepoint{0U};
    QwertySpecialKey specialKey{QwertySpecialKey::None};
    std::array<char, 4> utf8Bytes{};
    std::uint8_t utf8Length{0U};
    bool isModifier{false};
    bool valid{false};

    [[nodiscard]] std::string_view Utf8View() const noexcept
    {
        return std::string_view{utf8Bytes.data(), utf8Length};
    }
};

// Pure table-driven mapper for the 35-key T-Deck QWERTY keyboard supporting
// English, Russian JCUKEN, and Russian Phonetic with Shift, Alt, and Sym layers.
//
// Physical scan index order:
//   Row 0 (0..9):   Q W E R T Y U I O P
//   Row 1 (10..19): A S D F G H J K L Backspace
//   Row 2 (20..28): Alt Z X C V B N M $
//   Row 3 (29..34): LShift Mic Space Enter RShift Sym
class QwertyLayoutMapper
{
public:
    static constexpr std::uint8_t kPhysicalKeyCount = 35U;
    static constexpr std::uint8_t kLetterKeyCount = 26U;

    explicit QwertyLayoutMapper(QwertyLayout initialLayout = QwertyLayout::English) noexcept;

    void SetLayout(QwertyLayout layout) noexcept;
    [[nodiscard]] QwertyLayout Layout() const noexcept;
    QwertyLayout CycleLayout() noexcept;

    [[nodiscard]] static std::string_view LayoutName(QwertyLayout layout) noexcept;

    [[nodiscard]] MappedKeyResult
    TranslateScanIndex(std::uint8_t scanIndex,
                       abstract::KeyboardModifierMask modifiers) const noexcept;

    [[nodiscard]] MappedKeyResult
    TranslateAscii(char asciiKey, abstract::KeyboardModifierMask modifiers) const noexcept;

    [[nodiscard]] static foundation::Expected<std::uint8_t>
    FindScanIndexForAscii(char asciiKey) noexcept;

    [[nodiscard]] static QwertySpecialKey SpecialKeyForScanIndex(std::uint8_t scanIndex) noexcept;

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
