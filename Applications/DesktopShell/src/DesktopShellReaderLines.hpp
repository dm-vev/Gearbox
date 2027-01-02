// Gearbox6 OS — bounded display lines shared by the mail and feed readers.
#pragma once

#include "gbx/Api/Graphics/E72Renderer.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
struct ReaderLines
{
    std::array<std::string_view, 16> lines{};
    std::size_t count{};

    ReaderLines(std::string_view text, int width) noexcept
    {
        using namespace api::graphics::e72;
        while (!text.empty() && count < lines.size())
        {
            std::size_t n = 0, word = 0;
            int pixels = 0;
            while (n < text.size() && text[n] != '\n')
            {
                const auto glyph = foundation::utf8::decode_one(text.substr(n));
                const std::size_t bytes = glyph.byte_length ? glyph.byte_length : 1U;
                pixels += E72Renderer::MeasureText(text.substr(n, bytes), E72FontFace::Title16);
                if (pixels > width && n)
                {
                    if (word && text[n] != ' ')
                        n = word;
                    break;
                }
                if (text[n] == ' ')
                    word = n;
                n += bytes;
            }
            lines[count++] = text.substr(0, n);
            if (n < text.size() && (text[n] == ' ' || text[n] == '\n'))
                ++n;
            text.remove_prefix(n);
        }
    }

    [[nodiscard]] std::size_t MaxScroll(std::size_t visible) const noexcept
    {
        return count > visible ? count - visible : 0;
    }
};
} // namespace gbx::apps::desktop_shell::views
