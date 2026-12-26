/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   ScopeGuard.hpp
 *
 * Non-copyable / non-movable mixin base classes and zero-heap RAII `ScopeGuard<Callback>`
 * for deterministic cleanup under `-fno-exceptions`. Zero allocation, value semantics.
 */

#pragma once

#include <utility>

namespace gbx::foundation
{

/// @brief Base class deleting copy construction and copy assignment while allowing moves.
class NonCopyable
{
public:
    constexpr NonCopyable() noexcept = default;
    NonCopyable(const NonCopyable&) = delete;
    NonCopyable& operator=(const NonCopyable&) = delete;
    constexpr NonCopyable(NonCopyable&&) noexcept = default;
    constexpr NonCopyable& operator=(NonCopyable&&) noexcept = default;
};

/// @brief Base class deleting both copy and move operations for pinned/intrusive objects.
class NonMovable
{
public:
    constexpr NonMovable() noexcept = default;
    NonMovable(const NonMovable&) = delete;
    NonMovable& operator=(const NonMovable&) = delete;
    NonMovable(NonMovable&&) = delete;
    NonMovable& operator=(NonMovable&&) = delete;
};

/// @brief Move-only RAII scope exit guard executing `callback` unless dismissed.
template <typename Callback> class ScopeGuard
{
public:
    explicit ScopeGuard(Callback&& callback) noexcept
        : callback_(std::forward<Callback>(callback))
        , active_(true)
    {
    }
    ScopeGuard(const ScopeGuard&) = delete;
    ScopeGuard& operator=(const ScopeGuard&) = delete;
    ScopeGuard(ScopeGuard&& other) noexcept
        : callback_(std::move(other.callback_))
        , active_(other.active_)
    {
        other.active_ = false;
    }
    ~ScopeGuard() noexcept
    {
        if (active_)
        {
            callback_();
        }
    }
    void dismiss() noexcept { active_ = false; }

private:
    Callback callback_;
    bool active_;
};

template <typename Callback>
[[nodiscard]] ScopeGuard<Callback> make_scope_guard(Callback&& callback) noexcept
{
    return ScopeGuard<Callback>{std::forward<Callback>(callback)};
}

} // namespace gbx::foundation
