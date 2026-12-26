/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   FixedVector.hpp
 *
 * Manual-lifetime fixed-capacity inline vector supporting non-trivial and move-only
 * types with zero dynamic allocation. Non-copyable; caller must synchronize concurrent
 * access.
 */

#pragma once

#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

namespace gbx::foundation
{

/// @brief Manual-lifetime fixed-capacity vector supporting move-only types (zero heap).
template <typename T, std::size_t Capacity> class FixedVector
{
public:
    static_assert(Capacity > 0);

    constexpr FixedVector() noexcept = default;
    ~FixedVector() noexcept { clear(); }

    FixedVector(const FixedVector&) = delete;
    FixedVector& operator=(const FixedVector&) = delete;

    template <typename... Args> bool emplace_back(Args&&... args) noexcept
    {
        if (size_ >= Capacity)
        {
            return false;
        }
        ::new (slot_ptr(size_)) T(std::forward<Args>(args)...);
        ++size_;
        return true;
    }

    bool push_back(const T& value) noexcept { return emplace_back(value); }
    bool push_back(T&& value) noexcept { return emplace_back(std::move(value)); }

    void pop_back() noexcept
    {
        if (size_ > 0)
        {
            --size_;
            slot_ptr(size_)->~T();
        }
    }

    void clear() noexcept
    {
        while (size_ > 0)
        {
            pop_back();
        }
    }

    [[nodiscard]] T& operator[](std::size_t index) noexcept { return *slot_ptr(index); }
    [[nodiscard]] const T& operator[](std::size_t index) const noexcept { return *slot_ptr(index); }
    [[nodiscard]] T* data() noexcept { return slot_ptr(0); }
    [[nodiscard]] const T* data() const noexcept { return slot_ptr(0); }
    [[nodiscard]] T* begin() noexcept { return slot_ptr(0); }
    [[nodiscard]] T* end() noexcept { return slot_ptr(size_); }
    [[nodiscard]] const T* begin() const noexcept { return slot_ptr(0); }
    [[nodiscard]] const T* end() const noexcept { return slot_ptr(size_); }
    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity; }
    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
    [[nodiscard]] bool full() const noexcept { return size_ == Capacity; }

private:
    T* slot_ptr(std::size_t index) noexcept
    {
        return std::launder(reinterpret_cast<T*>(storage_) + index);
    }
    const T* slot_ptr(std::size_t index) const noexcept
    {
        return std::launder(reinterpret_cast<const T*>(storage_) + index);
    }

    alignas(T) std::byte storage_[sizeof(T) * Capacity]{};
    std::size_t size_{0};
};

} // namespace gbx::foundation
