/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Time.hpp
 *
 * Constexpr strong time types (`Duration`, `MonotonicTime`, `Deadline`) with saturating
 * nanosecond arithmetic. Zero heap, pure value semantics, thread- and ISR-safe.
 */

#pragma once

#include <compare>
#include <cstdint>
#include <limits>

namespace gbx::foundation
{

/// @brief Signed nanosecond time delta supporting `zero()` and `infinite()` sentinels.
class Duration
{
public:
    constexpr Duration() noexcept = default;
    constexpr explicit Duration(std::int64_t nanoseconds) noexcept
        : nanoseconds_(nanoseconds)
    {
    }

    [[nodiscard]] static constexpr Duration zero() noexcept { return Duration{0}; }
    [[nodiscard]] static constexpr Duration infinite() noexcept
    {
        return Duration{std::numeric_limits<std::int64_t>::max()};
    }
    [[nodiscard]] static constexpr Duration from_nanoseconds(std::int64_t ns) noexcept
    {
        return Duration{ns};
    }
    [[nodiscard]] static constexpr Duration from_microseconds(std::int64_t us) noexcept
    {
        return Duration{us * 1'000LL};
    }
    [[nodiscard]] static constexpr Duration from_milliseconds(std::int64_t ms) noexcept
    {
        return Duration{ms * 1'000'000LL};
    }
    [[nodiscard]] static constexpr Duration from_seconds(std::int64_t sec) noexcept
    {
        return Duration{sec * 1'000'000'000LL};
    }

    [[nodiscard]] constexpr std::int64_t nanoseconds() const noexcept { return nanoseconds_; }
    [[nodiscard]] constexpr std::int64_t microseconds() const noexcept
    {
        return nanoseconds_ / 1'000LL;
    }
    [[nodiscard]] constexpr std::int64_t milliseconds() const noexcept
    {
        return nanoseconds_ / 1'000'000LL;
    }
    [[nodiscard]] constexpr bool is_infinite() const noexcept
    {
        return nanoseconds_ == std::numeric_limits<std::int64_t>::max();
    }
    [[nodiscard]] constexpr auto operator<=>(const Duration&) const noexcept = default;

private:
    std::int64_t nanoseconds_{0};
};

/// @brief Unsigned monotonic nanosecond timestamp with saturating `Duration` addition.
class MonotonicTime
{
public:
    constexpr MonotonicTime() noexcept = default;
    constexpr explicit MonotonicTime(std::uint64_t nanoseconds) noexcept
        : nanoseconds_(nanoseconds)
    {
    }

    [[nodiscard]] constexpr std::uint64_t nanoseconds() const noexcept { return nanoseconds_; }
    [[nodiscard]] constexpr std::uint64_t milliseconds() const noexcept
    {
        return nanoseconds_ / 1'000'000ULL;
    }
    [[nodiscard]] constexpr auto operator<=>(const MonotonicTime&) const noexcept = default;

    [[nodiscard]] constexpr MonotonicTime operator+(Duration delta) const noexcept
    {
        if (delta.is_infinite())
        {
            return MonotonicTime{std::numeric_limits<std::uint64_t>::max()};
        }
        if (delta.nanoseconds() <= 0)
        {
            return *this;
        }
        const auto add = static_cast<std::uint64_t>(delta.nanoseconds());
        if (std::numeric_limits<std::uint64_t>::max() - nanoseconds_ < add)
        {
            return MonotonicTime{std::numeric_limits<std::uint64_t>::max()};
        }
        return MonotonicTime{nanoseconds_ + add};
    }

    [[nodiscard]] constexpr Duration operator-(MonotonicTime earlier) const noexcept
    {
        if (nanoseconds_ >= earlier.nanoseconds_)
        {
            return Duration::from_nanoseconds(
                static_cast<std::int64_t>(nanoseconds_ - earlier.nanoseconds_));
        }
        return Duration::from_nanoseconds(
            -static_cast<std::int64_t>(earlier.nanoseconds_ - nanoseconds_));
    }

private:
    std::uint64_t nanoseconds_{0};
};

/// @brief Absolute monotonic deadline supporting `immediate()` and `infinite()` sentinels.
class Deadline
{
public:
    constexpr explicit Deadline(std::uint64_t absolute_nanoseconds) noexcept
        : nanoseconds_(absolute_nanoseconds)
    {
    }

    [[nodiscard]] static constexpr Deadline immediate() noexcept { return Deadline{0}; }
    [[nodiscard]] static constexpr Deadline infinite() noexcept
    {
        return Deadline{std::numeric_limits<std::uint64_t>::max()};
    }
    [[nodiscard]] static constexpr Deadline after(MonotonicTime now, Duration delta) noexcept
    {
        return Deadline{(now + delta).nanoseconds()};
    }

    [[nodiscard]] constexpr std::uint64_t absolute_nanoseconds() const noexcept
    {
        return nanoseconds_;
    }
    [[nodiscard]] constexpr bool is_infinite() const noexcept
    {
        return nanoseconds_ == std::numeric_limits<std::uint64_t>::max();
    }
    [[nodiscard]] constexpr bool is_expired(MonotonicTime now) const noexcept
    {
        return now.nanoseconds() >= nanoseconds_;
    }
    [[nodiscard]] constexpr auto operator<=>(const Deadline&) const noexcept = default;

private:
    std::uint64_t nanoseconds_{0};
};

} // namespace gbx::foundation
