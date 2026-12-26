/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Coroutines)
 * Module: GbxCoroutines
 * File:   AsyncEvent.hpp
 *
 * Zero-heap coroutine synchronization event supporting ManualReset and AutoReset modes.
 * Waiter nodes live directly inside suspended coroutine frames via an intrusive list.
 * SMP-safe under SpinLock with optional executor affinity (task-context safe, not ISR-safe).
 */

#pragma once

#include <coroutine>
#include <cstdint>

#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::coroutines
{

/// @brief Reset policy governing how `AsyncEvent::set()` releases suspended waiters.
enum class AsyncEventResetMode : std::uint8_t
{
    ManualReset = 0,
    AutoReset = 1,
};

struct AsyncEventWaiterTag
{
};

/// @brief Zero-heap coroutine synchronization event with intrusive frame-resident waiters.
/// Safe across SMP cores with optional executor affinity on resumption.
class AsyncEvent
{
public:
    struct WaiterNode : public foundation::IntrusiveListNode<AsyncEventWaiterTag>
    {
        AsyncEvent* owner_event{nullptr};
        std::coroutine_handle<> awaiting_coroutine{};
        IAsyncExecutor* resume_executor{nullptr};
        ScheduledContinuationNode executor_node{};
        bool queued{false};
    };

    class WaitAwaitable
    {
    public:
        explicit constexpr WaitAwaitable(AsyncEvent& target_event,
                                         IAsyncExecutor* affinity_executor = nullptr) noexcept
            : event_(target_event)
            , executor_(affinity_executor)
        {
        }

        WaitAwaitable(const WaitAwaitable&) = delete;
        WaitAwaitable& operator=(const WaitAwaitable&) = delete;

        ~WaitAwaitable() noexcept { event_.unlink_if_queued(waiter_); }

        [[nodiscard]] bool await_ready() noexcept { return event_.try_consume_immediate(); }

        [[nodiscard]] bool await_suspend(std::coroutine_handle<> awaiting_handle) noexcept
        {
            waiter_.owner_event = &event_;
            waiter_.awaiting_coroutine = awaiting_handle;
            waiter_.resume_executor = executor_;
            return event_.enqueue_or_consume(waiter_);
        }

        constexpr void await_resume() const noexcept {}

    private:
        AsyncEvent& event_;
        IAsyncExecutor* executor_{nullptr};
        WaiterNode waiter_{};
    };

    explicit constexpr AsyncEvent(
        bool initially_signaled = false,
        AsyncEventResetMode reset_mode = AsyncEventResetMode::ManualReset) noexcept
        : reset_mode_(reset_mode)
        , signaled_(initially_signaled)
    {
    }

    AsyncEvent(const AsyncEvent&) = delete;
    AsyncEvent& operator=(const AsyncEvent&) = delete;

    /// @brief Returns true if the event is currently signaled.
    [[nodiscard]] bool is_set() const noexcept
    {
        foundation::ScopedLock guard(lock_);
        return signaled_;
    }

    [[nodiscard]] AsyncEventResetMode reset_mode() const noexcept { return reset_mode_; }

    /// @brief Clears the signaled state without waking waiters.
    void reset() noexcept
    {
        foundation::ScopedLock guard(lock_);
        signaled_ = false;
    }

    /// @brief Signals the event, waking all waiters (ManualReset) or one waiter (AutoReset).
    void set() noexcept
    {
        foundation::IntrusiveList<WaiterNode, AsyncEventWaiterTag> ready_to_wake{};
        {
            foundation::ScopedLock guard(lock_);
            if (reset_mode_ == AsyncEventResetMode::AutoReset)
            {
                WaiterNode* first_waiter = waiters_.pop_front();
                if (first_waiter != nullptr)
                {
                    first_waiter->queued = false;
                    ready_to_wake.push_back(*first_waiter);
                }
                else
                {
                    signaled_ = true;
                }
            }
            else
            {
                signaled_ = true;
                while (WaiterNode* next_waiter = waiters_.pop_front())
                {
                    next_waiter->queued = false;
                    ready_to_wake.push_back(*next_waiter);
                }
            }
        }

        while (WaiterNode* waking = ready_to_wake.pop_front())
        {
            const std::coroutine_handle<> handle_to_resume = waking->awaiting_coroutine;
            waking->awaiting_coroutine = nullptr;
            resume_or_enqueue(waking->resume_executor, waking->executor_node, handle_to_resume);
        }
    }

    /// @brief Returns an awaitable that suspends until signaled, resuming on `affinity_executor`.
    [[nodiscard]] WaitAwaitable wait(IAsyncExecutor* affinity_executor = nullptr) noexcept
    {
        return WaitAwaitable{*this, affinity_executor};
    }

    [[nodiscard]] WaitAwaitable operator co_await() noexcept
    {
        return WaitAwaitable{*this, nullptr};
    }

    [[nodiscard]] std::size_t waiter_count() const noexcept
    {
        foundation::ScopedLock guard(lock_);
        return waiters_.size();
    }

private:
    [[nodiscard]] bool try_consume_immediate() noexcept
    {
        foundation::ScopedLock guard(lock_);
        if (!signaled_)
        {
            return false;
        }
        if (reset_mode_ == AsyncEventResetMode::AutoReset)
        {
            signaled_ = false;
        }
        return true;
    }

    [[nodiscard]] bool enqueue_or_consume(WaiterNode& waiter) noexcept
    {
        foundation::ScopedLock guard(lock_);
        if (signaled_)
        {
            if (reset_mode_ == AsyncEventResetMode::AutoReset)
            {
                signaled_ = false;
            }
            return false;
        }
        waiter.queued = true;
        waiters_.push_back(waiter);
        return true;
    }

    void unlink_if_queued(WaiterNode& waiter) noexcept
    {
        foundation::ScopedLock guard(lock_);
        if (waiter.queued)
        {
            waiters_.remove(waiter);
            waiter.queued = false;
            waiter.awaiting_coroutine = nullptr;
        }
    }

    mutable foundation::SpinLock lock_{};
    AsyncEventResetMode reset_mode_{AsyncEventResetMode::ManualReset};
    bool signaled_{false};
    foundation::IntrusiveList<WaiterNode, AsyncEventWaiterTag> waiters_{};
};

} // namespace gbx::coroutines
