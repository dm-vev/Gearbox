#include "gbx/Api/Graphics/DeckUiFont.hpp"

#include <cstddef>
#include <span>

#include "gbx/Api/Graphics/DeckUiFontsData.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::graphics
{
namespace
{

using deck_font_data::DeckGlyphEntry;

constexpr char32_t kEllipsis = 0x2026U;
constexpr char32_t kFallbackBox = 0x25A1U;

struct ResolvedGlyph
{
    const DeckGlyphEntry* entry{nullptr};
    const std::uint16_t* rows16{nullptr};
    const std::uint32_t* rows32{nullptr};
    bool isWide{false};
};

[[nodiscard]] const DeckGlyphEntry* BinaryFind(std::span<const DeckGlyphEntry> table,
                                               char32_t cp) noexcept
{
    std::size_t lo = 0U;
    std::size_t hi = table.size();
    while (lo < hi)
    {
        const std::size_t mid = lo + (hi - lo) / 2U;
        if (table[mid].codepoint == cp)
        {
            return &table[mid];
        }
        if (table[mid].codepoint < cp)
        {
            lo = mid + 1U;
        }
        else
        {
            hi = mid;
        }
    }
    return nullptr;
}

[[nodiscard]] ResolvedGlyph FindGlyphInFace(DeckFontFace face, char32_t cp) noexcept
{
    switch (face)
    {
    case DeckFontFace::Regular12:
        return {BinaryFind(deck_font_data::kRegular12Glyphs, cp),
                deck_font_data::kRegular12Rows.data(), nullptr, false};
    case DeckFontFace::Bold12:
        return {BinaryFind(deck_font_data::kBold12Glyphs, cp), deck_font_data::kBold12Rows.data(),
                nullptr, false};
    case DeckFontFace::Mono11:
        return {BinaryFind(deck_font_data::kMono11Glyphs, cp), deck_font_data::kMono11Rows.data(),
                nullptr, false};
    case DeckFontFace::Bold32:
        return {BinaryFind(deck_font_data::kBold32Glyphs, cp), nullptr,
                deck_font_data::kBold32Rows.data(), true};
    }
    return {};
}

[[nodiscard]] ResolvedGlyph ResolveGlyph(DeckFontFace face, char32_t cp) noexcept
{
    ResolvedGlyph g = FindGlyphInFace(face, cp);
    if (g.entry != nullptr)
    {
        return g;
    }
    g = FindGlyphInFace(DeckFontFace::Regular12, kFallbackBox);
    return g;
}

void DrawResolvedGlyph(Rgb565Canvas& canvas, std::int32_t penX, std::int32_t topY,
                       const ResolvedGlyph& g, ColorRgb565 color) noexcept
{
    if (g.entry == nullptr)
    {
        return;
    }
    const std::int32_t baseX = penX + static_cast<std::int32_t>(g.entry->offsetX);
    const std::int32_t baseY = topY + static_cast<std::int32_t>(g.entry->offsetY);
    for (std::uint8_t j = 0U; j < g.entry->rowCount; ++j)
    {
        const std::size_t idx = static_cast<std::size_t>(g.entry->rowOffset) + j;
        std::uint32_t bits = g.isWide ? g.rows32[idx] : static_cast<std::uint32_t>(g.rows16[idx]);
        std::int32_t k = 0;
        while (bits != 0U)
        {
            if ((bits & 1U) != 0U)
            {
                canvas.SetPixel(baseX + k, baseY + j, color);
            }
            bits >>= 1U;
            ++k;
        }
    }
}

} // namespace

std::int32_t DeckUiFont::MeasureWidth(std::string_view textUtf8, DeckFontFace face) noexcept
{
    std::int32_t width = 0;
    std::size_t pos = 0U;
    while (pos < textUtf8.size())
    {
        const auto dec = foundation::utf8::decode_one(textUtf8.substr(pos));
        const std::size_t step = (dec.byte_length == 0U) ? 1U : dec.byte_length;
        const ResolvedGlyph g = ResolveGlyph(face, dec.codepoint);
        if (g.entry != nullptr)
        {
            width += static_cast<std::int32_t>(g.entry->advance);
        }
        pos += step;
    }
    return width;
}

std::int32_t DeckUiFont::DrawText(Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                                  std::string_view textUtf8, ColorRgb565 color, DeckFontFace face,
                                  std::int32_t maxWidth) noexcept
{
    if (!canvas.IsValid() || maxWidth <= 0 || textUtf8.empty())
    {
        return x;
    }
    const std::int32_t fullW = MeasureWidth(textUtf8, face);
    bool truncate = (fullW > maxWidth);
    const ResolvedGlyph ellGlyph = ResolveGlyph(face, kEllipsis);
    const std::int32_t ellW =
        (ellGlyph.entry != nullptr) ? static_cast<std::int32_t>(ellGlyph.entry->advance) : 0;
    const std::int32_t limit = truncate ? (maxWidth - ellW) : maxWidth;

    std::int32_t penX = x;
    std::int32_t used = 0;
    std::size_t pos = 0U;
    while (pos < textUtf8.size())
    {
        const auto dec = foundation::utf8::decode_one(textUtf8.substr(pos));
        const std::size_t step = (dec.byte_length == 0U) ? 1U : dec.byte_length;
        const ResolvedGlyph g = ResolveGlyph(face, dec.codepoint);
        const std::int32_t adv =
            (g.entry != nullptr) ? static_cast<std::int32_t>(g.entry->advance) : 0;
        if (used + adv > limit)
        {
            if (truncate && ellGlyph.entry != nullptr && maxWidth >= ellW)
            {
                DrawResolvedGlyph(canvas, penX, y, ellGlyph, color);
                penX += ellW;
            }
            break;
        }
        DrawResolvedGlyph(canvas, penX, y, g, color);
        penX += adv;
        used += adv;
        pos += step;
    }
    return penX;
}

void DeckUiFont::DrawTextCentered(Rgb565Canvas& canvas, std::int32_t centerX, std::int32_t y,
                                  std::string_view textUtf8, ColorRgb565 color, DeckFontFace face,
                                  std::int32_t maxWidth) noexcept
{
    const std::int32_t fullW = MeasureWidth(textUtf8, face);
    const std::int32_t drawW = (fullW > maxWidth) ? maxWidth : fullW;
    static_cast<void>(DrawText(canvas, centerX - (drawW / 2), y, textUtf8, color, face, maxWidth));
}

void DeckUiFont::DrawTextRight(Rgb565Canvas& canvas, std::int32_t rightX, std::int32_t y,
                               std::string_view textUtf8, ColorRgb565 color, DeckFontFace face,
                               std::int32_t maxWidth) noexcept
{
    const std::int32_t fullW = MeasureWidth(textUtf8, face);
    const std::int32_t drawW = (fullW > maxWidth) ? maxWidth : fullW;
    static_cast<void>(DrawText(canvas, rightX - drawW, y, textUtf8, color, face, maxWidth));
}

} // namespace gbx::api::graphics
