/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Utf8.hpp
 *
 * Constexpr UTF-8 codec utilities: strict RFC 3629 single-codepoint decode (rejecting
 * overlongs and surrogates), encode, codepoint counting, and boundary-safe prefix slicing.
 * Zero heap, pure freestanding, thread- and ISR-safe.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace gbx::foundation::utf8
{

inline constexpr char32_t kReplacementChar = U'\uFFFD';

/// @brief Result of decoding one UTF-8 scalar value from a byte sequence.
struct DecodedCodepoint
{
    char32_t codepoint{kReplacementChar};
    std::uint8_t byte_length{1};
    bool valid{false};
};

[[nodiscard]] constexpr bool is_continuation_byte(std::uint8_t byte) noexcept
{
    return (byte & 0xC0U) == 0x80U;
}

/// @brief Decodes the leading UTF-8 codepoint, rejecting overlong and surrogate encodings.
[[nodiscard]] constexpr DecodedCodepoint decode_one(std::string_view text) noexcept
{
    if (text.empty())
    {
        return DecodedCodepoint{0, 0, false};
    }
    const auto b0 = static_cast<std::uint8_t>(text[0]);
    if (b0 < 0x80U)
    {
        return DecodedCodepoint{static_cast<char32_t>(b0), 1, true};
    }
    if ((b0 & 0xE0U) == 0xC0U)
    {
        if (text.size() < 2)
            return DecodedCodepoint{kReplacementChar, 1, false};
        const auto b1 = static_cast<std::uint8_t>(text[1]);
        if (!is_continuation_byte(b1))
            return DecodedCodepoint{kReplacementChar, 1, false};
        const char32_t cp =
            (static_cast<char32_t>(b0 & 0x1FU) << 6U) | static_cast<char32_t>(b1 & 0x3FU);
        if (cp < 0x80U)
            return DecodedCodepoint{kReplacementChar, 1, false}; // Overlong
        return DecodedCodepoint{cp, 2, true};
    }
    if ((b0 & 0xF0U) == 0xE0U)
    {
        if (text.size() < 3)
            return DecodedCodepoint{kReplacementChar, 1, false};
        const auto b1 = static_cast<std::uint8_t>(text[1]);
        const auto b2 = static_cast<std::uint8_t>(text[2]);
        if (!is_continuation_byte(b1) || !is_continuation_byte(b2))
        {
            return DecodedCodepoint{kReplacementChar, 1, false};
        }
        const char32_t cp = (static_cast<char32_t>(b0 & 0x0FU) << 12U) |
                            (static_cast<char32_t>(b1 & 0x3FU) << 6U) |
                            static_cast<char32_t>(b2 & 0x3FU);
        if (cp < 0x800U || (cp >= 0xD800U && cp <= 0xDFFFU))
        {
            return DecodedCodepoint{kReplacementChar, 1, false};
        }
        return DecodedCodepoint{cp, 3, true};
    }
    if ((b0 & 0xF8U) == 0xF0U)
    {
        if (text.size() < 4)
            return DecodedCodepoint{kReplacementChar, 1, false};
        const auto b1 = static_cast<std::uint8_t>(text[1]);
        const auto b2 = static_cast<std::uint8_t>(text[2]);
        const auto b3 = static_cast<std::uint8_t>(text[3]);
        if (!is_continuation_byte(b1) || !is_continuation_byte(b2) || !is_continuation_byte(b3))
        {
            return DecodedCodepoint{kReplacementChar, 1, false};
        }
        const char32_t cp = (static_cast<char32_t>(b0 & 0x07U) << 18U) |
                            (static_cast<char32_t>(b1 & 0x3FU) << 12U) |
                            (static_cast<char32_t>(b2 & 0x3FU) << 6U) |
                            static_cast<char32_t>(b3 & 0x3FU);
        if (cp < 0x10000U || cp > 0x10FFFFU)
        {
            return DecodedCodepoint{kReplacementChar, 1, false};
        }
        return DecodedCodepoint{cp, 4, true};
    }
    return DecodedCodepoint{kReplacementChar, 1, false};
}

/// @brief Encodes `cp` into `out` (up to 4 bytes); returns byte count or 0 if invalid.
[[nodiscard]] constexpr std::uint8_t encode_one(char32_t cp, char out[4]) noexcept
{
    if (cp < 0x80U)
    {
        out[0] = static_cast<char>(cp);
        return 1;
    }
    if (cp < 0x800U)
    {
        out[0] = static_cast<char>(0xC0U | (cp >> 6U));
        out[1] = static_cast<char>(0x80U | (cp & 0x3FU));
        return 2;
    }
    if (cp < 0x10000U)
    {
        if (cp >= 0xD800U && cp <= 0xDFFFU)
            return 0;
        out[0] = static_cast<char>(0xE0U | (cp >> 12U));
        out[1] = static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU));
        out[2] = static_cast<char>(0x80U | (cp & 0x3FU));
        return 3;
    }
    if (cp <= 0x10FFFFU)
    {
        out[0] = static_cast<char>(0xF0U | (cp >> 18U));
        out[1] = static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU));
        out[2] = static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU));
        out[3] = static_cast<char>(0x80U | (cp & 0x3FU));
        return 4;
    }
    return 0;
}

/// @brief Returns the largest byte length `<= max_bytes` that does not split a codepoint.
[[nodiscard]] constexpr std::size_t safe_prefix_length(std::string_view text,
                                                       std::size_t max_bytes) noexcept
{
    if (text.size() <= max_bytes)
    {
        return text.size();
    }
    std::size_t len = max_bytes;
    while (len > 0 && len < text.size() &&
           is_continuation_byte(static_cast<std::uint8_t>(text[len])))
    {
        --len;
    }
    return len;
}

[[nodiscard]] constexpr std::size_t count_codepoints(std::string_view text) noexcept
{
    std::size_t count = 0;
    std::size_t pos = 0;
    while (pos < text.size())
    {
        const auto d = decode_one(text.substr(pos));
        pos += (d.byte_length == 0) ? 1 : d.byte_length;
        ++count;
    }
    return count;
}

} // namespace gbx::foundation::utf8
