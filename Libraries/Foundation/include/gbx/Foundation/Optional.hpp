/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Optional.hpp
 *
 * Freestanding C++20 `Optional<T>` with inline union storage and `kNullOpt` sentinel.
 * Zero heap, zero exceptions, zero RTTI; value semantics (no internal synchronization).
 */

#pragma once

#include <new>
#include <type_traits>
#include <utility>

namespace gbx::foundation
{

struct NullOptTag
{
    explicit constexpr NullOptTag(int) noexcept {}
};

inline constexpr NullOptTag kNullOpt{0};

/// @brief Freestanding `Optional<T>` with inline storage and zero exceptions.
template <typename T> class Optional
{
public:
    constexpr Optional() noexcept = default;
    constexpr Optional(NullOptTag) noexcept {}

    constexpr Optional(const T& val) noexcept(std::is_nothrow_copy_constructible_v<T>)
        requires(std::is_copy_constructible_v<T>)
        : engaged_(true)
    {
        ::new (&storage_.value) T(val);
    }

    constexpr Optional(T&& val) noexcept(std::is_nothrow_move_constructible_v<T>)
        : engaged_(true)
    {
        ::new (&storage_.value) T(std::move(val));
    }

    constexpr Optional(const Optional& other) noexcept(std::is_nothrow_copy_constructible_v<T>)
        requires(std::is_copy_constructible_v<T>)
        : engaged_(other.engaged_)
    {
        if (engaged_)
        {
            ::new (&storage_.value) T(other.storage_.value);
        }
    }

    constexpr Optional(Optional&& other) noexcept(std::is_nothrow_move_constructible_v<T>)
        : engaged_(other.engaged_)
    {
        if (engaged_)
        {
            ::new (&storage_.value) T(std::move(other.storage_.value));
            other.reset();
        }
    }

    constexpr ~Optional() noexcept { reset(); }

    constexpr Optional& operator=(NullOptTag) noexcept
    {
        reset();
        return *this;
    }

    constexpr Optional&
    operator=(const Optional& other) noexcept(std::is_nothrow_copy_constructible_v<T>)
        requires(std::is_copy_constructible_v<T>)
    {
        if (this != &other)
        {
            reset();
            if (other.engaged_)
            {
                ::new (&storage_.value) T(other.storage_.value);
                engaged_ = true;
            }
        }
        return *this;
    }

    constexpr Optional& operator=(Optional&& other) noexcept
    {
        if (this != &other)
        {
            reset();
            if (other.engaged_)
            {
                ::new (&storage_.value) T(std::move(other.storage_.value));
                engaged_ = true;
                other.reset();
            }
        }
        return *this;
    }

    template <typename... Args> constexpr T& emplace(Args&&... args) noexcept
    {
        reset();
        ::new (&storage_.value) T(std::forward<Args>(args)...);
        engaged_ = true;
        return storage_.value;
    }

    constexpr void reset() noexcept
    {
        if (engaged_)
        {
            storage_.value.~T();
            engaged_ = false;
        }
    }

    [[nodiscard]] constexpr bool has_value() const noexcept { return engaged_; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return engaged_; }
    [[nodiscard]] constexpr T& value() & noexcept { return storage_.value; }
    [[nodiscard]] constexpr const T& value() const& noexcept { return storage_.value; }
    [[nodiscard]] constexpr T&& value() && noexcept { return std::move(storage_.value); }
    [[nodiscard]] constexpr T* operator->() noexcept { return &storage_.value; }
    [[nodiscard]] constexpr const T* operator->() const noexcept { return &storage_.value; }
    [[nodiscard]] constexpr T& operator*() & noexcept { return storage_.value; }
    [[nodiscard]] constexpr const T& operator*() const& noexcept { return storage_.value; }

    template <typename U> [[nodiscard]] constexpr T value_or(U&& fallback) const& noexcept
    {
        return engaged_ ? storage_.value : static_cast<T>(std::forward<U>(fallback));
    }

private:
    union Storage
    {
        char dummy;
        T value;
        constexpr Storage() noexcept
            : dummy(0)
        {
        }
        constexpr ~Storage() noexcept {}
    } storage_;
    bool engaged_{false};
};

} // namespace gbx::foundation
