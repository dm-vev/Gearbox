/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Coroutines)
 * Module: GbxCoroutines
 * File:   ActorMailbox.hpp
 *
 * Bounded fixed-capacity, interrupt-safe spin-guarded FIFO mailbox supporting
 * move-only message types via manual-lifetime inline storage.
 *
 * Invariants:
 *   - Static capacity `Capacity >= 1`; zero dynamic heap allocation.
 *   - Full sends increment `m_droppedCount` and return `StatusCode::QueueFull`.
 *   - Destructor destroys all remaining live elements inside `m_slots`.
 *
 * Concurrency:
 *   - Guarded by `foundation::InterruptSafeSpinLock`; safe across threads/ISRs.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::coroutines
{

/// @brief Bounded fixed-capacity spin-guarded mailbox supporting move-only messages.
///
/// Uses manual-lifetime aligned inline storage with zero dynamic heap allocation.
template <typename MessageType, std::size_t Capacity> class ActorMailbox
{
    static_assert(Capacity > 0U, "ActorMailbox Capacity must be >= 1");
    static_assert(!std::is_reference_v<MessageType>, "ActorMailbox requires a value MessageType");

public:
    constexpr ActorMailbox() noexcept = default;
    ActorMailbox(const ActorMailbox&) = delete;
    ActorMailbox& operator=(const ActorMailbox&) = delete;
    ActorMailbox(ActorMailbox&&) = delete;
    ActorMailbox& operator=(ActorMailbox&&) = delete;

    /// @brief Destroys all buffered messages remaining in the mailbox.
    ~ActorMailbox() noexcept { Reset(); }

    /// @brief Returns the compile-time maximum number of queued messages.
    [[nodiscard]] static constexpr std::size_t MaxCapacity() noexcept { return Capacity; }

    /// @brief Attempts to copy-enqueue `message` without blocking.
    [[nodiscard]] foundation::Status TrySend(const MessageType& message) noexcept
        requires(std::is_copy_constructible_v<MessageType>)
    {
        return EmplaceMessage(message);
    }

    /// @brief Attempts to move-enqueue `message` without blocking.
    [[nodiscard]] foundation::Status TrySend(MessageType&& message) noexcept
    {
        return EmplaceMessage(std::move(message));
    }

    /// @brief Dequeues the oldest message by value, or returns `QueueEmpty`/`PeerClosed`.
    [[nodiscard]] foundation::Expected<MessageType> TryReceive() noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        if (m_count == 0U)
        {
            if (m_closed)
            {
                return foundation::Status{foundation::StatusCode::PeerClosed};
            }
            return foundation::Status{foundation::StatusCode::QueueEmpty};
        }
        MessageType* slot = SlotPointer(m_head);
        MessageType out(std::move(*slot));
        slot->~MessageType();
        m_head = (m_head + 1U) % Capacity;
        --m_count;
        return out;
    }

    [[nodiscard]] foundation::Status TryReceive(MessageType& outMessage) noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        if (m_count == 0U)
        {
            return m_closed ? foundation::StatusCode::PeerClosed
                            : foundation::StatusCode::QueueEmpty;
        }
        MessageType* slot = SlotPointer(m_head);
        outMessage = std::move(*slot);
        slot->~MessageType();
        m_head = (m_head + 1U) % Capacity;
        --m_count;
        return foundation::Status::ok();
    }

    void Close() noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        m_closed = true;
    }

    void Reset() noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        while (m_count > 0U)
        {
            SlotPointer(m_head)->~MessageType();
            m_head = (m_head + 1U) % Capacity;
            --m_count;
        }
        m_head = 0U;
        m_tail = 0U;
        m_droppedCount = 0U;
        m_highWaterMark = 0U;
        m_closed = false;
    }

    [[nodiscard]] bool IsClosed() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        return m_closed;
    }

    [[nodiscard]] bool IsEmpty() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        return m_count == 0U;
    }

    [[nodiscard]] bool IsFull() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        return m_count == Capacity;
    }

    [[nodiscard]] std::size_t Size() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        return m_count;
    }

    [[nodiscard]] std::size_t DroppedCount() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        return m_droppedCount;
    }

    [[nodiscard]] std::size_t HighWaterMark() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        return m_highWaterMark;
    }

private:
    struct alignas(MessageType) SlotStorage
    {
        std::array<std::uint8_t, sizeof(MessageType)> bytes{};
    };

    template <typename ValueArg>
    [[nodiscard]] foundation::Status EmplaceMessage(ValueArg&& value) noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        if (m_closed)
        {
            return foundation::StatusCode::PeerClosed;
        }
        if (m_count == Capacity)
        {
            ++m_droppedCount;
            return foundation::StatusCode::QueueFull;
        }
        ::new (static_cast<void*>(m_slots[m_tail].bytes.data()))
            MessageType(std::forward<ValueArg>(value));
        m_tail = (m_tail + 1U) % Capacity;
        ++m_count;
        if (m_count > m_highWaterMark)
        {
            m_highWaterMark = m_count;
        }
        return foundation::Status::ok();
    }

    [[nodiscard]] MessageType* SlotPointer(std::size_t index) noexcept
    {
        return std::launder(reinterpret_cast<MessageType*>(m_slots[index].bytes.data()));
    }

    mutable foundation::InterruptSafeSpinLock m_lock{};
    std::array<SlotStorage, Capacity> m_slots{};
    std::size_t m_head{0U};
    std::size_t m_tail{0U};
    std::size_t m_count{0U};
    std::size_t m_droppedCount{0U};
    std::size_t m_highWaterMark{0U};
    bool m_closed{false};
};

} // namespace gbx::coroutines
