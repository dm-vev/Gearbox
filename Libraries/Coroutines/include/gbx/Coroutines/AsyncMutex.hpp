/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Coroutines)
 * Module: GbxCoroutines
 * File:   AsyncMutex.hpp
 *
 * Zero-heap FIFO coroutine mutex and RAII scoped lock guard using intrusive waiter nodes
 * stored in suspended coroutine frames. Unlock hands ownership directly to the next queued
 * coroutine to prevent thundering-herd races. SpinLock-protected (not ISR-safe).
 */

#pragma once

#include <coroutine>
#include <cstddef>
#include <utility>

#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::coroutines
{

struct AsyncMutexWaiterTag
{
};

class AsyncMutex;

/// @brief Move-only RAII lock guard returned by `co_await mutex.lock_scoped()`.
class [[nodiscard]] AsyncScopedMutexLock
{
public:
    constexpr AsyncScopedMutexLock() noexcept = default;
    explicit constexpr AsyncScopedMutexLock(AsyncMutex* target_mutex) noexcept
        : mutex_(target_mutex)
    {
    }

    AsyncScopedMutexLock(const AsyncScopedMutexLock&) = delete;
    AsyncScopedMutexLock& operator=(const AsyncScopedMutexLock&) = delete;

    AsyncScopedMutexLock(AsyncScopedMutexLock&& other) noexcept
        : mutex_(std::exchange(other.mutex_, nullptr))
    {
    }

    AsyncScopedMutexLock& operator=(AsyncScopedMutexLock&& other) noexcept
    {
        if (this != &other)
        {
            unlock();
            mutex_ = std::exchange(other.mutex_, nullptr);
        }
        return *this;
    }

    ~AsyncScopedMutexLock() noexcept { unlock(); }

    void unlock() noexcept;

    [[nodiscard]] constexpr bool owns_lock() const noexcept { return mutex_ != nullptr; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return owns_lock(); }

private:
    AsyncMutex* mutex_{nullptr};
};

/// @brief Zero-heap FIFO coroutine mutex with intrusive stack-frame waiter nodes.
/// Unlocks hand ownership directly to the next queued coroutine without thundering-herd races.
class AsyncMutex
{
public:
    struct WaiterNode : public foundation::IntrusiveListNode<AsyncMutexWaiterTag>
    {
        std::coroutine_handle<> awaiting_coroutine{};
        IAsyncExecutor* resume_executor{nullptr};
        ScheduledContinuationNode executor_node{};
        bool queued{false};
    };

    class LockAwaitable
    {
    public:
        explicit constexpr LockAwaitable(AsyncMutex& target_mutex,
                                         IAsyncExecutor* affinity_executor = nullptr) noexcept
            : mutex_(target_mutex)
            , executor_(affinity_executor)
        {
        }

        LockAwaitable(const LockAwaitable&) = delete;
        LockAwaitable& operator=(const LockAwaitable&) = delete;

        ~LockAwaitable() noexcept { mutex_.cancel_queued_waiter(waiter_); }

        [[nodiscard]] bool await_ready() noexcept { return mutex_.try_lock(); }

        [[nodiscard]] bool await_suspend(std::coroutine_handle<> awaiting_handle) noexcept
        {
            waiter_.awaiting_coroutine = awaiting_handle;
            waiter_.resume_executor = executor_;
            return mutex_.enqueue_or_acquire(waiter_);
        }

        constexpr void await_resume() const noexcept {}

    private:
        AsyncMutex& mutex_;
        IAsyncExecutor* executor_{nullptr};
        WaiterNode waiter_{};
    };

    class ScopedLockAwaitable
    {
    public:
        explicit constexpr ScopedLockAwaitable(AsyncMutex& target_mutex,
                                               IAsyncExecutor* affinity_executor = nullptr) noexcept
            : mutex_(target_mutex)
            , executor_(affinity_executor)
        {
        }

        ScopedLockAwaitable(const ScopedLockAwaitable&) = delete;
        ScopedLockAwaitable& operator=(const ScopedLockAwaitable&) = delete;

        ~ScopedLockAwaitable() noexcept { mutex_.cancel_queued_waiter(waiter_); }

        [[nodiscard]] bool await_ready() noexcept { return mutex_.try_lock(); }

        [[nodiscard]] bool await_suspend(std::coroutine_handle<> awaiting_handle) noexcept
        {
            waiter_.awaiting_coroutine = awaiting_handle;
            waiter_.resume_executor = executor_;
            return mutex_.enqueue_or_acquire(waiter_);
        }

        [[nodiscard]] AsyncScopedMutexLock await_resume() noexcept
        {
            return AsyncScopedMutexLock{&mutex_};
        }

    private:
        AsyncMutex& mutex_;
        IAsyncExecutor* executor_{nullptr};
        WaiterNode waiter_{};
    };

    constexpr AsyncMutex() noexcept = default;
    AsyncMutex(const AsyncMutex&) = delete;
    AsyncMutex& operator=(const AsyncMutex&) = delete;

    /// @brief Attempts to acquire the mutex immediately without suspending.
    [[nodiscard]] bool try_lock() noexcept
    {
        foundation::ScopedLock guard(state_lock_);
        if (is_locked_)
        {
            return false;
        }
        is_locked_ = true;
        return true;
    }

    [[nodiscard]] bool is_locked() const noexcept
    {
        foundation::ScopedLock guard(state_lock_);
        return is_locked_;
    }

    [[nodiscard]] std::size_t waiter_count() const noexcept
    {
        foundation::ScopedLock guard(state_lock_);
        return waiters_.size();
    }

    /// @brief Returns an awaitable that suspends until ownership is granted.
    [[nodiscard]] LockAwaitable lock(IAsyncExecutor* affinity_executor = nullptr) noexcept
    {
        return LockAwaitable{*this, affinity_executor};
    }

    /// @brief Returns an awaitable yielding an RAII `AsyncScopedMutexLock`.
    [[nodiscard]] ScopedLockAwaitable
    lock_scoped(IAsyncExecutor* affinity_executor = nullptr) noexcept
    {
        return ScopedLockAwaitable{*this, affinity_executor};
    }

    /// @brief Transfers ownership directly to the next FIFO waiter, or releases if none wait.
    void unlock() noexcept
    {
        WaiterNode* next_owner = nullptr;
        {
            foundation::ScopedLock guard(state_lock_);
            next_owner = waiters_.pop_front();
            if (next_owner != nullptr)
            {
                next_owner->queued = false;
            }
            else
            {
                is_locked_ = false;
            }
        }

        if (next_owner != nullptr)
        {
            const std::coroutine_handle<> handle_to_resume = next_owner->awaiting_coroutine;
            next_owner->awaiting_coroutine = nullptr;
            resume_or_enqueue(next_owner->resume_executor, next_owner->executor_node,
                              handle_to_resume);
        }
    }

private:
    [[nodiscard]] bool enqueue_or_acquire(WaiterNode& waiter) noexcept
    {
        foundation::ScopedLock guard(state_lock_);
        if (!is_locked_)
        {
            is_locked_ = true;
            return false;
        }
        waiter.queued = true;
        waiters_.push_back(waiter);
        return true;
    }

    void cancel_queued_waiter(WaiterNode& waiter) noexcept
    {
        foundation::ScopedLock guard(state_lock_);
        if (waiter.queued)
        {
            waiters_.remove(waiter);
            waiter.queued = false;
            waiter.awaiting_coroutine = nullptr;
        }
    }

    mutable foundation::SpinLock state_lock_{};
    bool is_locked_{false};
    foundation::IntrusiveList<WaiterNode, AsyncMutexWaiterTag> waiters_{};
};

inline void AsyncScopedMutexLock::unlock() noexcept
{
    if (mutex_ != nullptr)
    {
        AsyncMutex* owned = std::exchange(mutex_, nullptr);
        owned->unlock();
    }
}

} // namespace gbx::coroutines
