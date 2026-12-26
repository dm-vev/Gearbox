/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   AsciiText.cpp
 *
 * Implementation of freestanding ASCII case folding, case-insensitive
 * matching/search, and whitespace trimming helpers.
 */

#include "gbx/Foundation/AsciiText.hpp"

#include <cstddef>

namespace gbx::foundation
{

namespace
{

[[nodiscard]] bool IsAsciiWhitespace(char ch) noexcept
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\f' || ch == '\v';
}

} // namespace

char AsciiText::ToLower(char ch) noexcept
{
    if (ch >= 'A' && ch <= 'Z')
    {
        return static_cast<char>(ch + ('a' - 'A'));
    }
    return ch;
}

char AsciiText::ToUpper(char ch) noexcept
{
    if (ch >= 'a' && ch <= 'z')
    {
        return static_cast<char>(ch - ('a' - 'A'));
    }
    return ch;
}

bool AsciiText::EqualsIgnoreCase(std::string_view lhs, std::string_view rhs) noexcept
{
    if (lhs.size() != rhs.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i < lhs.size(); ++i)
    {
        if (ToLower(lhs[i]) != ToLower(rhs[i]))
        {
            return false;
        }
    }
    return true;
}

bool AsciiText::ContainsIgnoreCase(std::string_view haystack, std::string_view needle) noexcept
{
    if (needle.empty())
    {
        return true;
    }
    if (needle.size() > haystack.size())
    {
        return false;
    }
    const std::size_t lastStart = haystack.size() - needle.size();
    for (std::size_t start = 0U; start <= lastStart; ++start)
    {
        if (EqualsIgnoreCase(haystack.substr(start, needle.size()), needle))
        {
            return true;
        }
    }
    return false;
}

std::string_view AsciiText::TrimWhitespace(std::string_view text) noexcept
{
    std::size_t begin = 0U;
    std::size_t end = text.size();
    while (begin < end && IsAsciiWhitespace(text[begin]))
    {
        ++begin;
    }
    while (end > begin && IsAsciiWhitespace(text[end - 1U]))
    {
        --end;
    }
    return text.substr(begin, end - begin);
}

} // namespace gbx::foundation
