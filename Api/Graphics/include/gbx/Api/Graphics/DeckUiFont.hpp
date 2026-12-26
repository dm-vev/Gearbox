#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"

namespace gbx::api::graphics
{

// Codex Astra "Deck UI" 4-face raster font extracted from design/mockups.html.
// Row bits are LSB-left, zero kerning, zero antialiasing, full Cyrillic + ASCII + UI symbols.
enum class DeckFontFace : std::uint8_t
{
    Regular12 = 0U,
    Bold12 = 1U,
    Mono11 = 2U,
    Bold32 = 3U,
};

class DeckUiFont
{
public:
    [[nodiscard]] static std::int32_t MeasureWidth(std::string_view textUtf8,
                                                   DeckFontFace face) noexcept;

    static std::int32_t DrawText(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                 std::string_view textUtf8, ColorRgb565 color, DeckFontFace face,
                                 std::int32_t maxWidth = 320) noexcept;

    static void DrawTextCentered(Rgb565Canvas& canvas, std::int32_t centerX, std::int32_t y,
                                 std::string_view textUtf8, ColorRgb565 color, DeckFontFace face,
                                 std::int32_t maxWidth = 320) noexcept;

    static void DrawTextRight(Rgb565Canvas& canvas, std::int32_t rightX, std::int32_t y,
                              std::string_view textUtf8, ColorRgb565 color, DeckFontFace face,
                              std::int32_t maxWidth = 320) noexcept;
};

} // namespace gbx::api::graphics
