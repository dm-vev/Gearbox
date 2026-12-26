/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Function.hpp
 *
 * Zero-heap callable wrappers: non-owning `FunctionView<Signature>` and move-only
 * inline-buffered `InlineFunction<Signature, StorageBytes>`. Zero exceptions, zero RTTI;
 * caller manages synchronization and lifetime of referenced targets.
 */

#pragma once

#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

namespace gbx::foundation
{

template <typename Signature> class FunctionView;

/// @brief Non-owning zero-allocation callable reference (target must outlive this view).
template <typename ReturnType, typename... Args> class FunctionView<ReturnType(Args...)>
{
public:
    constexpr FunctionView() noexcept = default;

    template <typename Callable>
        requires(!std::is_same_v<std::decay_t<Callable>, FunctionView> &&
                 std::is_invocable_r_v<ReturnType, Callable&, Args...>)
    constexpr FunctionView(Callable& callable) noexcept
        : obj_(const_cast<void*>(static_cast<const void*>(&callable)))
        , invoke_([](void* raw, Args... args) noexcept -> ReturnType
                  { return (*static_cast<Callable*>(raw))(std::forward<Args>(args)...); })
    {
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return invoke_ != nullptr; }

    constexpr ReturnType operator()(Args... args) const noexcept
    {
        return invoke_(obj_, std::forward<Args>(args)...);
    }

private:
    void* obj_{nullptr};
    ReturnType (*invoke_)(void*, Args...) noexcept {nullptr};
};

template <typename Signature, std::size_t StorageBytes = 32> class InlineFunction;

/// @brief Move-only fixed-buffer owning callable (zero heap allocation, zero exceptions).
template <typename ReturnType, typename... Args, std::size_t StorageBytes>
class InlineFunction<ReturnType(Args...), StorageBytes>
{
public:
    constexpr InlineFunction() noexcept = default;
    InlineFunction(const InlineFunction&) = delete;
    InlineFunction& operator=(const InlineFunction&) = delete;

    template <typename Callable>
        requires(!std::is_same_v<std::decay_t<Callable>, InlineFunction> &&
                 std::is_invocable_r_v<ReturnType, std::decay_t<Callable>&, Args...>)
    InlineFunction(Callable&& callable) noexcept
    {
        using Decayed = std::decay_t<Callable>;
        static_assert(sizeof(Decayed) <= StorageBytes, "Callable exceeds InlineFunction storage");
        static_assert(alignof(Decayed) <= alignof(std::max_align_t),
                      "Callable alignment too large");
        ::new (storage_) Decayed(std::forward<Callable>(callable));
        vtable_ = &vtable_for<Decayed>;
    }

    InlineFunction(InlineFunction&& other) noexcept
    {
        if (other.vtable_ != nullptr)
        {
            other.vtable_->move_construct(storage_, other.storage_);
            vtable_ = other.vtable_;
            other.reset();
        }
    }

    InlineFunction& operator=(InlineFunction&& other) noexcept
    {
        if (this != &other)
        {
            reset();
            if (other.vtable_ != nullptr)
            {
                other.vtable_->move_construct(storage_, other.storage_);
                vtable_ = other.vtable_;
                other.reset();
            }
        }
        return *this;
    }

    ~InlineFunction() noexcept { reset(); }

    void reset() noexcept
    {
        if (vtable_ != nullptr)
        {
            vtable_->destroy(storage_);
            vtable_ = nullptr;
        }
    }

    [[nodiscard]] explicit operator bool() const noexcept { return vtable_ != nullptr; }

    ReturnType operator()(Args... args) noexcept
    {
        return vtable_->invoke(storage_, std::forward<Args>(args)...);
    }

private:
    struct VTable
    {
        ReturnType (*invoke)(void*, Args...) noexcept;
        void (*move_construct)(void* dst, void* src) noexcept;
        void (*destroy)(void* obj) noexcept;
    };

    template <typename Decayed>
    static constexpr VTable vtable_for{
        [](void* obj, Args... args) noexcept -> ReturnType
        { return (*std::launder(static_cast<Decayed*>(obj)))(std::forward<Args>(args)...); },
        [](void* dst, void* src) noexcept
        { ::new (dst) Decayed(std::move(*std::launder(static_cast<Decayed*>(src)))); },
        [](void* obj) noexcept { std::launder(static_cast<Decayed*>(obj))->~Decayed(); },
    };

    alignas(std::max_align_t) std::byte storage_[StorageBytes]{};
    const VTable* vtable_{nullptr};
};

} // namespace gbx::foundation
