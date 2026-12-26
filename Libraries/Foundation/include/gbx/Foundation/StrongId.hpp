/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   StrongId.hpp
 *
 * Lightweight zero-overhead strongly-typed identifier wrapper (`0` = invalid sentinel).
 * Pure constexpr, zero heap, trivially copyable, thread- and ISR-safe.
 */

#pragma once

#include <compare>
#include <cstdint>

namespace gbx::foundation
{

/// @brief Tag-differentiated integer identifier where `0` denotes the invalid sentinel.
template <typename Tag, typename Representation = std::uint32_t> class StrongId
{
public:
    using representation_type = Representation;

    constexpr StrongId() noexcept = default;
    constexpr explicit StrongId(Representation raw_value) noexcept
        : value_(raw_value)
    {
    }

    [[nodiscard]] constexpr Representation raw() const noexcept { return value_; }
    [[nodiscard]] constexpr bool is_valid() const noexcept { return value_ != 0; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return is_valid(); }
    [[nodiscard]] constexpr auto operator<=>(const StrongId&) const noexcept = default;
    [[nodiscard]] static constexpr StrongId invalid() noexcept { return StrongId{0}; }

private:
    Representation value_{0};
};

} // namespace gbx::foundation
