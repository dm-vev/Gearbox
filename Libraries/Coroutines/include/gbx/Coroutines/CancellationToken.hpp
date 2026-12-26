/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Coroutines)
 * Module: GbxCoroutines
 * File:   CancellationToken.hpp
 *
 * Cooperative atomic cancellation token with bounded iterative parent-child
 * link propagation and cycle/depth guards.
 *
 * Invariants:
 *   - Non-copyable and non-movable because linked peers hold raw intrusive pointers.
 *   - Zero heap allocation; iterative BFS propagation uses a fixed stack array.
 *   - Destructor safely unlinks both parent and all attached children.
 *
 * Concurrency:
 *   - Cancellation flag uses acquire/release atomics; tree mutations lock via
 *     `foundation::InterruptSafeSpinLock`.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::coroutines
{

/// @brief Cooperative atomic cancellation token with bounded parent-child propagation.
///
/// Non-copyable and non-movable because linked peers hold raw intrusive pointers.
class CancellationToken
{
public:
    static constexpr std::size_t kMaxChildren = 8U;
    static constexpr std::size_t kMaxLinkDepth = 8U;
    static constexpr std::size_t kMaxPropagationNodes = 32U;

    constexpr CancellationToken() noexcept = default;
    CancellationToken(const CancellationToken&) = delete;
    CancellationToken& operator=(const CancellationToken&) = delete;
    CancellationToken(CancellationToken&&) = delete;
    CancellationToken& operator=(CancellationToken&&) = delete;

    /// @brief Unlinks this token from its parent and detaches all children cleanly.
    ~CancellationToken() noexcept { UnlinkAll(); }

    /// @brief Returns true if cancellation has been requested on this token or an ancestor.
    [[nodiscard]] bool IsCanceled() const noexcept
    {
        return m_canceled.load(std::memory_order_acquire);
    }

    /// @brief Marks this token and reachable descendants canceled using bounded BFS.
    /// @return `StatusCode::OutOfRange` if tree exceeded `kMaxPropagationNodes`.
    [[nodiscard]] foundation::Status RequestCancel() noexcept
    {
        std::array<CancellationToken*, kMaxPropagationNodes> pending{};
        std::size_t count = 0U;
        pending[count++] = this;
        bool overflow = false;

        for (std::size_t index = 0U; index < count; ++index)
        {
            CancellationToken* node = pending[index];
            node->m_canceled.store(true, std::memory_order_release);

            foundation::ScopedInterruptLock guard(node->m_lock);
            for (CancellationToken* child : node->m_children)
            {
                if (child == nullptr)
                {
                    continue;
                }
                if (count < kMaxPropagationNodes)
                {
                    pending[count++] = child;
                }
                else
                {
                    child->m_canceled.store(true, std::memory_order_release);
                    overflow = true;
                }
            }
        }
        return overflow ? foundation::StatusCode::OutOfRange : foundation::Status::ok();
    }

    void Reset() noexcept { m_canceled.store(false, std::memory_order_release); }

    [[nodiscard]] foundation::Status AttachChild(CancellationToken& child) noexcept
    {
        if (&child == this)
        {
            return foundation::StatusCode::InvalidArgument;
        }
        if (HasAncestor(child) || AncestorDepth() >= kMaxLinkDepth)
        {
            return foundation::StatusCode::InvalidArgument;
        }

        bool shouldCancelChild = false;
        {
            foundation::ScopedInterruptLock childGuard(child.m_lock);
            if (child.m_parent != nullptr)
            {
                return foundation::StatusCode::InvalidState;
            }
            foundation::ScopedInterruptLock selfGuard(m_lock);
            const std::size_t freeSlot = FindFreeChildSlotLocked();
            if (freeSlot == kMaxChildren)
            {
                return foundation::StatusCode::QueueFull;
            }
            m_children[freeSlot] = &child;
            child.m_parent = this;
            shouldCancelChild = m_canceled.load(std::memory_order_acquire);
        }

        if (shouldCancelChild)
        {
            return child.RequestCancel();
        }
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status DetachChild(CancellationToken& child) noexcept
    {
        foundation::ScopedInterruptLock childGuard(child.m_lock);
        if (child.m_parent != this)
        {
            return foundation::StatusCode::NotFound;
        }
        foundation::ScopedInterruptLock selfGuard(m_lock);
        for (CancellationToken*& slot : m_children)
        {
            if (slot == &child)
            {
                slot = nullptr;
                child.m_parent = nullptr;
                return foundation::Status::ok();
            }
        }
        child.m_parent = nullptr;
        return foundation::StatusCode::NotFound;
    }

    [[nodiscard]] std::size_t ChildCount() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        std::size_t count = 0U;
        for (const CancellationToken* slot : m_children)
        {
            if (slot != nullptr)
            {
                ++count;
            }
        }
        return count;
    }

    [[nodiscard]] bool HasParent() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        return m_parent != nullptr;
    }

private:
    [[nodiscard]] std::size_t FindFreeChildSlotLocked() const noexcept
    {
        for (std::size_t index = 0U; index < kMaxChildren; ++index)
        {
            if (m_children[index] == nullptr)
            {
                return index;
            }
        }
        return kMaxChildren;
    }

    [[nodiscard]] bool HasAncestor(const CancellationToken& candidate) const noexcept
    {
        const CancellationToken* cursor = this;
        for (std::size_t step = 0U; step <= kMaxLinkDepth && cursor != nullptr; ++step)
        {
            foundation::ScopedInterruptLock guard(cursor->m_lock);
            cursor = cursor->m_parent;
            if (cursor == &candidate)
            {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] std::size_t AncestorDepth() const noexcept
    {
        std::size_t depth = 0U;
        const CancellationToken* cursor = this;
        while (depth < kMaxLinkDepth)
        {
            foundation::ScopedInterruptLock guard(cursor->m_lock);
            cursor = cursor->m_parent;
            if (cursor == nullptr)
            {
                break;
            }
            ++depth;
        }
        return depth;
    }

    void UnlinkAll() noexcept
    {
        CancellationToken* parentSnapshot = nullptr;
        {
            foundation::ScopedInterruptLock guard(m_lock);
            parentSnapshot = m_parent;
        }
        if (parentSnapshot != nullptr)
        {
            const foundation::Status status = parentSnapshot->DetachChild(*this);
            if (!status.is_ok())
            {
                foundation::ScopedInterruptLock guard(m_lock);
                m_parent = nullptr;
            }
        }

        std::array<CancellationToken*, kMaxChildren> childrenSnapshot{};
        {
            foundation::ScopedInterruptLock guard(m_lock);
            childrenSnapshot = m_children;
            m_children.fill(nullptr);
        }
        for (CancellationToken* child : childrenSnapshot)
        {
            if (child != nullptr)
            {
                foundation::ScopedInterruptLock childGuard(child->m_lock);
                if (child->m_parent == this)
                {
                    child->m_parent = nullptr;
                }
            }
        }
    }

    mutable foundation::InterruptSafeSpinLock m_lock{};
    std::atomic<bool> m_canceled{false};
    CancellationToken* m_parent{nullptr};
    std::array<CancellationToken*, kMaxChildren> m_children{};
};

} // namespace gbx::coroutines
