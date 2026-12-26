/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   AsciiText.hpp
 *
 * Freestanding, locale-independent ASCII case folding, case-insensitive
 * comparison/search, and whitespace trimming helpers.
 *
 * Invariants:
 *   - Pure functions operating solely on 7-bit ASCII byte values.
 *   - Zero dynamic allocation, zero locale/libc dependencies, ISR-safe.
 */

#pragma once

#include <string_view>

namespace gbx::foundation
{

/// @brief Freestanding, locale-independent ASCII text utility functions.
class AsciiText
{
public:
    /// @brief Converts an uppercase ASCII letter (`'A'..'Z'`) to lowercase.
    [[nodiscard]] static char ToLower(char ch) noexcept;

    /// @brief Converts a lowercase ASCII letter (`'a'..'z'`) to uppercase.
    [[nodiscard]] static char ToUpper(char ch) noexcept;

    /// @brief Returns true if `lhs` and `rhs` match ignoring ASCII letter case.
    [[nodiscard]] static bool EqualsIgnoreCase(std::string_view lhs, std::string_view rhs) noexcept;

    /// @brief Returns true if `needle` occurs in `haystack` ignoring ASCII case.
    [[nodiscard]] static bool ContainsIgnoreCase(std::string_view haystack,
                                                 std::string_view needle) noexcept;

    /// @brief Returns a sub-view with leading and trailing ASCII whitespace removed.
    [[nodiscard]] static std::string_view TrimWhitespace(std::string_view text) noexcept;
};

} // namespace gbx::foundation
