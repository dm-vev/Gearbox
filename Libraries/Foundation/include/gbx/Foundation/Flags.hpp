/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Flags.hpp
 *
 * Type-safe constexpr bitmask wrapper for scoped and unscoped enum types.
 * Zero heap, value semantics, thread- and ISR-safe for independent instances.
 */

#pragma once

#include <type_traits>

namespace gbx::foundation
{

/// @brief Type-safe constexpr bitmask wrapper over an enum's underlying integer type.
template <typename EnumType> class Flags
{
    static_assert(std::is_enum_v<EnumType>, "Flags requires an enum type");

public:
    using Underlying = std::underlying_type_t<EnumType>;

    constexpr Flags() noexcept = default;
    constexpr Flags(EnumType bit) noexcept
        : bits_(static_cast<Underlying>(bit))
    {
    }
    constexpr explicit Flags(Underlying raw_bits) noexcept
        : bits_(raw_bits)
    {
    }

    [[nodiscard]] constexpr Underlying bits() const noexcept { return bits_; }
    [[nodiscard]] constexpr bool empty() const noexcept { return bits_ == 0; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return bits_ != 0; }

    [[nodiscard]] constexpr bool has(EnumType bit) const noexcept
    {
        const auto mask = static_cast<Underlying>(bit);
        return (bits_ & mask) == mask;
    }

    [[nodiscard]] constexpr bool has_all(Flags required) const noexcept
    {
        return (bits_ & required.bits_) == required.bits_;
    }

    [[nodiscard]] constexpr bool has_any(Flags mask) const noexcept
    {
        return (bits_ & mask.bits_) != 0;
    }

    constexpr Flags& set(EnumType bit) noexcept
    {
        bits_ |= static_cast<Underlying>(bit);
        return *this;
    }

    constexpr Flags& clear(EnumType bit) noexcept
    {
        bits_ &= ~static_cast<Underlying>(bit);
        return *this;
    }

    [[nodiscard]] constexpr Flags operator|(Flags rhs) const noexcept
    {
        return Flags{bits_ | rhs.bits_};
    }
    [[nodiscard]] constexpr Flags operator&(Flags rhs) const noexcept
    {
        return Flags{bits_ & rhs.bits_};
    }
    [[nodiscard]] constexpr Flags operator~() const noexcept
    {
        return Flags{static_cast<Underlying>(~bits_)};
    }
    constexpr Flags& operator|=(Flags rhs) noexcept
    {
        bits_ |= rhs.bits_;
        return *this;
    }
    constexpr Flags& operator&=(Flags rhs) noexcept
    {
        bits_ &= rhs.bits_;
        return *this;
    }
    [[nodiscard]] constexpr bool operator==(const Flags&) const noexcept = default;

private:
    Underlying bits_{0};
};

} // namespace gbx::foundation
