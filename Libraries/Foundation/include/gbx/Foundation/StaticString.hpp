/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   StaticString.hpp
 *
 * Fixed-capacity, UTF-8-aware null-terminated inline string with zero heap allocation.
 * Truncation preserves valid UTF-8 codepoint boundaries via `utf8::safe_prefix_length`.
 * Not internally synchronized.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

#include "gbx/Foundation/Utf8.hpp"

namespace gbx::foundation
{

/// @brief Fixed-capacity, UTF-8-aware null-terminated string (zero heap allocation).
template <std::size_t Capacity> class StaticString
{
public:
    static_assert(Capacity > 0);

    constexpr StaticString() noexcept = default;
    explicit StaticString(std::string_view text) noexcept { assign(text); }

    bool assign(std::string_view text) noexcept
    {
        clear();
        return append(text);
    }

    bool append(std::string_view text) noexcept
    {
        const std::size_t free_bytes = Capacity - length_;
        const std::size_t copy_len = utf8::safe_prefix_length(text, free_bytes);
        if (copy_len > 0)
        {
            std::memcpy(buffer_.data() + length_, text.data(), copy_len);
            length_ += copy_len;
            buffer_[length_] = '\0';
        }
        return copy_len == text.size();
    }

    bool append_char(char ch) noexcept
    {
        if (length_ >= Capacity)
        {
            return false;
        }
        buffer_[length_++] = ch;
        buffer_[length_] = '\0';
        return true;
    }

    bool append_codepoint(char32_t cp) noexcept
    {
        char encoded[4]{};
        const std::uint8_t n = utf8::encode_one(cp, encoded);
        if (n == 0 || (Capacity - length_) < n)
        {
            return false;
        }
        return append(std::string_view{encoded, n});
    }

    bool append_unsigned(std::uint64_t value) noexcept
    {
        char tmp[24]{};
        std::size_t pos = 0;
        do
        {
            tmp[pos++] = static_cast<char>('0' + (value % 10ULL));
            value /= 10ULL;
        } while (value != 0ULL);
        if ((Capacity - length_) < pos)
        {
            return false;
        }
        while (pos > 0)
        {
            buffer_[length_++] = tmp[--pos];
        }
        buffer_[length_] = '\0';
        return true;
    }

    bool append_hex(std::uint64_t value, std::size_t min_digits = 1) noexcept
    {
        static constexpr char kHex[] = "0123456789ABCDEF";
        char tmp[16]{};
        std::size_t pos = 0;
        do
        {
            tmp[pos++] = kHex[value & 0xFULL];
            value >>= 4U;
        } while (value != 0ULL || pos < min_digits);
        if ((Capacity - length_) < pos)
        {
            return false;
        }
        while (pos > 0)
        {
            buffer_[length_++] = tmp[--pos];
        }
        buffer_[length_] = '\0';
        return true;
    }

    void clear() noexcept
    {
        length_ = 0;
        buffer_[0] = '\0';
    }

    [[nodiscard]] const char* c_str() const noexcept { return buffer_.data(); }
    [[nodiscard]] std::string_view view() const noexcept
    {
        return std::string_view{buffer_.data(), length_};
    }
    [[nodiscard]] std::size_t size() const noexcept { return length_; }
    [[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity; }
    [[nodiscard]] bool empty() const noexcept { return length_ == 0; }
    [[nodiscard]] bool starts_with(std::string_view prefix) const noexcept
    {
        return view().starts_with(prefix);
    }
    [[nodiscard]] bool ends_with(std::string_view suffix) const noexcept
    {
        return view().ends_with(suffix);
    }
    [[nodiscard]] std::size_t find(std::string_view needle) const noexcept
    {
        return view().find(needle);
    }
    [[nodiscard]] bool operator==(std::string_view other) const noexcept { return view() == other; }

private:
    std::array<char, Capacity + 1> buffer_{};
    std::size_t length_{0};
};

} // namespace gbx::foundation
