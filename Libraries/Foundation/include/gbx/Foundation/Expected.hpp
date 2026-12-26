/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Expected.hpp
 *
 * Freestanding C++20 monadic `Expected<ValueType, ErrorType>` and `Expected<void, ErrorType>`
 * with move-only support, `Unexpected<E>`, and inline union storage. Zero heap, zero
 * exceptions, zero RTTI; value semantics (no internal synchronization).
 */

#pragma once

#include <new>
#include <type_traits>
#include <utility>

#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation
{

/// @brief Wrapper distinguishing an error payload when constructing `Expected<T, E>`.
template <typename ErrorType> struct Unexpected
{
    ErrorType error;
    constexpr explicit Unexpected(ErrorType value) noexcept
        : error(std::move(value))
    {
    }
};

template <typename ErrorType>
[[nodiscard]] constexpr Unexpected<std::decay_t<ErrorType>> unexpected(ErrorType&& value) noexcept
{
    return Unexpected<std::decay_t<ErrorType>>{std::forward<ErrorType>(value)};
}

/// @brief Freestanding monadic `Expected<T, E>` with move-only support and zero exceptions.
template <typename ValueType, typename ErrorType = Status> class Expected
{
public:
    using value_type = ValueType;
    using error_type = ErrorType;

    constexpr Expected(const ValueType& value) noexcept(
        std::is_nothrow_copy_constructible_v<ValueType>)
        requires(std::is_copy_constructible_v<ValueType>)
        : has_value_(true)
    {
        ::new (&storage_.value) ValueType(value);
    }

    constexpr Expected(ValueType&& value) noexcept(std::is_nothrow_move_constructible_v<ValueType>)
        : has_value_(true)
    {
        ::new (&storage_.value) ValueType(std::move(value));
    }

    constexpr Expected(Unexpected<ErrorType> err) noexcept
        : has_value_(false)
    {
        ::new (&storage_.error) ErrorType(std::move(err.error));
    }

    constexpr Expected(ErrorType err) noexcept
        requires(!std::is_same_v<ValueType, ErrorType>)
        : has_value_(false)
    {
        ::new (&storage_.error) ErrorType(std::move(err));
    }

    constexpr Expected(Expected&& other) noexcept(std::is_nothrow_move_constructible_v<ValueType> &&
                                                  std::is_nothrow_move_constructible_v<ErrorType>)
        : has_value_(other.has_value_)
    {
        if (has_value_)
        {
            ::new (&storage_.value) ValueType(std::move(other.storage_.value));
        }
        else
        {
            ::new (&storage_.error) ErrorType(std::move(other.storage_.error));
        }
    }

    constexpr Expected(const Expected& other) noexcept(
        std::is_nothrow_copy_constructible_v<ValueType> &&
        std::is_nothrow_copy_constructible_v<ErrorType>)
        requires(std::is_copy_constructible_v<ValueType> && std::is_copy_constructible_v<ErrorType>)
        : has_value_(other.has_value_)
    {
        if (has_value_)
        {
            ::new (&storage_.value) ValueType(other.storage_.value);
        }
        else
        {
            ::new (&storage_.error) ErrorType(other.storage_.error);
        }
    }

    constexpr ~Expected() noexcept { destroy(); }

    constexpr Expected&
    operator=(const Expected& other) noexcept(std::is_nothrow_copy_constructible_v<ValueType> &&
                                              std::is_nothrow_copy_constructible_v<ErrorType>)
        requires(std::is_copy_constructible_v<ValueType> && std::is_copy_constructible_v<ErrorType>)
    {
        if (this != &other)
        {
            destroy();
            has_value_ = other.has_value_;
            if (has_value_)
            {
                ::new (&storage_.value) ValueType(other.storage_.value);
            }
            else
            {
                ::new (&storage_.error) ErrorType(other.storage_.error);
            }
        }
        return *this;
    }

    constexpr Expected& operator=(Expected&& other) noexcept
    {
        if (this != &other)
        {
            destroy();
            has_value_ = other.has_value_;
            if (has_value_)
            {
                ::new (&storage_.value) ValueType(std::move(other.storage_.value));
            }
            else
            {
                ::new (&storage_.error) ErrorType(std::move(other.storage_.error));
            }
        }
        return *this;
    }

    [[nodiscard]] constexpr bool has_value() const noexcept { return has_value_; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return has_value_; }

    [[nodiscard]] constexpr ValueType& value() & noexcept { return storage_.value; }
    [[nodiscard]] constexpr const ValueType& value() const& noexcept { return storage_.value; }
    [[nodiscard]] constexpr ValueType&& value() && noexcept { return std::move(storage_.value); }

    [[nodiscard]] constexpr ValueType* operator->() noexcept { return &storage_.value; }
    [[nodiscard]] constexpr const ValueType* operator->() const noexcept { return &storage_.value; }
    [[nodiscard]] constexpr ValueType& operator*() & noexcept { return storage_.value; }
    [[nodiscard]] constexpr const ValueType& operator*() const& noexcept { return storage_.value; }

    [[nodiscard]] constexpr ErrorType& error() & noexcept { return storage_.error; }
    [[nodiscard]] constexpr const ErrorType& error() const& noexcept { return storage_.error; }

    template <typename Fallback>
    [[nodiscard]] constexpr ValueType value_or(Fallback&& fallback) const& noexcept
    {
        return has_value_ ? storage_.value
                          : static_cast<ValueType>(std::forward<Fallback>(fallback));
    }

    template <typename Fn> constexpr auto and_then(Fn&& fn) & noexcept
    {
        using ReturnExpected = std::invoke_result_t<Fn, ValueType&>;
        if (has_value_)
        {
            return fn(storage_.value);
        }
        return ReturnExpected{Unexpected<ErrorType>{storage_.error}};
    }

    template <typename Fn> constexpr auto and_then(Fn&& fn) && noexcept
    {
        using ReturnExpected = std::invoke_result_t<Fn, ValueType&&>;
        if (has_value_)
        {
            return fn(std::move(storage_.value));
        }
        return ReturnExpected{Unexpected<ErrorType>{std::move(storage_.error)}};
    }

    template <typename Fn> constexpr auto transform(Fn&& fn) const& noexcept
    {
        using Mapped = std::decay_t<std::invoke_result_t<Fn, const ValueType&>>;
        if (has_value_)
        {
            return Expected<Mapped, ErrorType>{fn(storage_.value)};
        }
        return Expected<Mapped, ErrorType>{Unexpected<ErrorType>{storage_.error}};
    }

    template <typename Fn> constexpr Expected or_else(Fn&& fn) && noexcept
    {
        if (has_value_)
        {
            return std::move(*this);
        }
        return fn(std::move(storage_.error));
    }

private:
    constexpr void destroy() noexcept
    {
        if (has_value_)
        {
            storage_.value.~ValueType();
        }
        else
        {
            storage_.error.~ErrorType();
        }
    }

    union Storage
    {
        ValueType value;
        ErrorType error;
        constexpr Storage() noexcept {}
        constexpr ~Storage() noexcept {}
    } storage_;
    bool has_value_{false};
};

/// @brief Specialization representing success-or-error with no value payload.
template <typename ErrorType> class Expected<void, ErrorType>
{
public:
    constexpr Expected() noexcept
        : has_value_(true)
    {
    }
    constexpr Expected(Unexpected<ErrorType> err) noexcept
        : error_(std::move(err.error))
        , has_value_(false)
    {
    }
    constexpr Expected(ErrorType err) noexcept
        : error_(std::move(err))
        , has_value_(false)
    {
    }

    [[nodiscard]] constexpr bool has_value() const noexcept { return has_value_; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return has_value_; }
    [[nodiscard]] constexpr const ErrorType& error() const noexcept { return error_; }

    template <typename Fn> constexpr auto and_then(Fn&& fn) const noexcept
    {
        using ReturnExpected = std::invoke_result_t<Fn>;
        if (has_value_)
        {
            return fn();
        }
        return ReturnExpected{Unexpected<ErrorType>{error_}};
    }

private:
    ErrorType error_{};
    bool has_value_{true};
};

} // namespace gbx::foundation
