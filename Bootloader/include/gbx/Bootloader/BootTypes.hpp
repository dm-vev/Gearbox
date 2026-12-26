/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootTypes.hpp
 *
 * Freestanding scalar aliases, fixed-capacity TextBuffer<N>, and small
 * zero-allocation string/hex parsing helpers shared across GbxBootloader.
 * All operations are bounds-checked and always NUL-terminate outputs.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace gbx::bootloader
{

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i32 = std::int32_t;
using usize = std::size_t;

/// Fixed-capacity stack string buffer that never allocates and always NUL-terminates.
template <usize Capacity> class TextBuffer
{
public:
    TextBuffer() noexcept = default;

    explicit TextBuffer(const char* text) noexcept { Set(text); }

    void Clear() noexcept
    {
        m_data[0] = '\0';
        m_length = 0;
    }

    void Set(const char* text) noexcept
    {
        Clear();
        Append(text);
    }

    void Set(std::string_view text) noexcept
    {
        Clear();
        Append(text);
    }

    void Append(char ch) noexcept
    {
        if (m_length + 1 >= Capacity)
        {
            return;
        }

        m_data[m_length++] = ch;
        m_data[m_length] = '\0';
    }

    void Append(const char* text) noexcept
    {
        if (!text)
        {
            return;
        }

        while (*text != '\0' && m_length + 1 < Capacity)
        {
            m_data[m_length++] = *text++;
        }

        m_data[m_length] = '\0';
    }

    void Append(std::string_view text) noexcept
    {
        usize count = text.size();
        usize space = (Capacity > 0 && m_length < Capacity - 1) ? (Capacity - 1 - m_length) : 0;
        if (count > space)
        {
            count = space;
        }

        for (usize i = 0; i < count; ++i)
        {
            m_data[m_length++] = text[i];
        }

        m_data[m_length] = '\0';
    }

    void AppendUint(u64 value) noexcept
    {
        char digits[24];
        usize count = 0;

        if (value == 0)
        {
            Append('0');
            return;
        }

        while (value > 0 && count < sizeof(digits))
        {
            digits[count++] = static_cast<char>('0' + (value % 10));
            value /= 10;
        }

        while (count > 0)
        {
            Append(digits[--count]);
        }
    }

    void AppendHex(u32 value, bool upper = true, bool prefix = false, usize minDigits = 1) noexcept
    {
        const char* alphabet = upper ? "0123456789ABCDEF" : "0123456789abcdef";

        if (prefix)
        {
            Append("0x");
        }

        char digits[8];
        usize count = 0;

        do
        {
            digits[count++] = alphabet[value & 0x0FU];
            value >>= 4;
        } while (value != 0 && count < 8);

        while (count < minDigits && count < 8)
        {
            digits[count++] = '0';
        }

        while (count > 0)
        {
            Append(digits[--count]);
        }
    }

    bool Equals(const char* other) const noexcept
    {
        if (!other)
        {
            return false;
        }

        usize i = 0;
        while (i < m_length && other[i] != '\0')
        {
            if (m_data[i] != other[i])
            {
                return false;
            }
            ++i;
        }

        return i == m_length && other[i] == '\0';
    }

    bool StartsWith(const char* prefix) const noexcept
    {
        if (!prefix)
        {
            return false;
        }

        usize i = 0;
        while (prefix[i] != '\0')
        {
            if (i >= m_length || m_data[i] != prefix[i])
            {
                return false;
            }
            ++i;
        }

        return true;
    }

    const char* CStr() const noexcept { return m_data; }

    char* Data() noexcept { return m_data; }

    std::string_view View() const noexcept { return std::string_view(m_data, m_length); }

    usize Length() const noexcept { return m_length; }

    bool Empty() const noexcept { return m_length == 0; }

    void SyncLength() noexcept
    {
        usize len = 0;
        while (len + 1 < Capacity && m_data[len] != '\0')
        {
            ++len;
        }
        m_data[len] = '\0';
        m_length = len;
    }

private:
    char m_data[Capacity]{};
    usize m_length{0};
};

/// Parses up to 8 ASCII hex digits into `out`; rejects empty or non-hex strings.
inline bool ParseHexU32(const char* text, u32& out) noexcept
{
    if (!text || text[0] == '\0')
    {
        return false;
    }

    u32 value = 0;
    usize digits = 0;

    while (text[digits] != '\0')
    {
        char c = text[digits];
        u32 nibble = 0;

        if (c >= '0' && c <= '9')
        {
            nibble = static_cast<u32>(c - '0');
        }
        else if (c >= 'a' && c <= 'f')
        {
            nibble = static_cast<u32>(10 + (c - 'a'));
        }
        else if (c >= 'A' && c <= 'F')
        {
            nibble = static_cast<u32>(10 + (c - 'A'));
        }
        else
        {
            return false;
        }

        if (digits >= 8)
        {
            return false;
        }

        value = (value << 4) | nibble;
        ++digits;
    }

    out = value;
    return digits > 0;
}

/// Copies a NUL-terminated string into `dst`, truncating cleanly within `dstCap`.
inline void CopyString(char* dst, usize dstCap, const char* src) noexcept
{
    if (!dst || dstCap == 0)
    {
        return;
    }

    usize i = 0;
    if (src)
    {
        while (i + 1 < dstCap && src[i] != '\0')
        {
            dst[i] = src[i];
            ++i;
        }
    }

    dst[i] = '\0';
}

/// Copies a string_view into `dst`, truncating cleanly within `dstCap`.
inline void CopyString(char* dst, usize dstCap, std::string_view src) noexcept
{
    if (!dst || dstCap == 0)
    {
        return;
    }

    usize count = src.size();
    if (count >= dstCap)
    {
        count = dstCap - 1;
    }

    for (usize i = 0; i < count; ++i)
    {
        dst[i] = src[i];
    }

    dst[count] = '\0';
}

} // namespace gbx::bootloader
