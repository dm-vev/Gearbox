/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Format.hpp
 *
 * Zero-heap, locale-free text formatter writing UTF-8-safe null-terminated output directly
 * into a caller-supplied `std::span<char>`. Sets a sticky truncation flag on overflow.
 * Not internally synchronized.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Foundation/Utf8.hpp"

namespace gbx::foundation
{

/// @brief Zero-heap, UTF-8-safe text formatter writing into a caller-supplied char span.
class BufferWriter
{
public:
    explicit BufferWriter(std::span<char> destination) noexcept
        : dst_(destination)
    {
        if (!dst_.empty())
        {
            dst_[0] = '\0';
        }
    }

    BufferWriter& write(std::string_view text) noexcept
    {
        if (dst_.size() <= pos_ + 1)
        {
            truncated_ = truncated_ || !text.empty();
            return *this;
        }
        const std::size_t avail = (dst_.size() - 1) - pos_;
        const std::size_t n = utf8::safe_prefix_length(text, avail);
        if (n > 0)
        {
            std::memcpy(dst_.data() + pos_, text.data(), n);
            pos_ += n;
            dst_[pos_] = '\0';
        }
        if (n < text.size())
        {
            truncated_ = true;
        }
        return *this;
    }

    BufferWriter& write_char(char ch) noexcept { return write(std::string_view{&ch, 1}); }

    BufferWriter& write_u64(std::uint64_t val) noexcept
    {
        char tmp[24]{};
        std::size_t n = 0;
        do
        {
            tmp[23 - n] = static_cast<char>('0' + (val % 10ULL));
            val /= 10ULL;
            ++n;
        } while (val != 0ULL);
        return write(std::string_view{tmp + (24 - n), n});
    }

    BufferWriter& write_i64(std::int64_t val) noexcept
    {
        if (val < 0)
        {
            write_char('-');
            const auto mag = static_cast<std::uint64_t>(-(val + 1)) + 1ULL;
            return write_u64(mag);
        }
        return write_u64(static_cast<std::uint64_t>(val));
    }

    BufferWriter& write_hex(std::uint64_t val, std::size_t min_width = 1,
                            bool with_prefix = true) noexcept
    {
        static constexpr char kDigits[] = "0123456789abcdef";
        if (with_prefix)
        {
            write("0x");
        }
        char tmp[16]{};
        std::size_t n = 0;
        do
        {
            tmp[15 - n] = kDigits[val & 0xFULL];
            val >>= 4U;
            ++n;
        } while (val != 0ULL || (n < min_width && n < 16));
        return write(std::string_view{tmp + (16 - n), n});
    }

    [[nodiscard]] std::string_view view() const noexcept
    {
        return std::string_view{dst_.data(), pos_};
    }
    [[nodiscard]] std::size_t size() const noexcept { return pos_; }
    [[nodiscard]] bool truncated() const noexcept { return truncated_; }

private:
    std::span<char> dst_;
    std::size_t pos_{0};
    bool truncated_{false};
};

} // namespace gbx::foundation
