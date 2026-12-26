/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Synchronization.hpp
 *
 * Low-level synchronization primitives: `PlatformSyncHooks`, `SpinLock`,
 * `InterruptSafeSpinLock`, `SequenceLock`, and RAII guards (`ScopedLock`,
 * `ScopedInterruptLock`). Zero heap; SMP-safe across cores, with `InterruptSafeSpinLock`
 * additionally safe across local ISRs.
 */

#pragma once

#include <atomic>
#include <cstdint>

namespace gbx::foundation
{

/// @brief Link-time platform hooks bound by the active architecture backend.
struct PlatformSyncHooks
{
    using SavedInterruptState = std::uint32_t;
    static SavedInterruptState disable_local_interrupts() noexcept;
    static void restore_local_interrupts(SavedInterruptState state) noexcept;
    static void cpu_pause() noexcept;
};

/// @brief Busy-wait acquire/release spinlock (task-context SMP-safe; not ISR-safe).
class SpinLock
{
public:
    constexpr SpinLock() noexcept = default;
    SpinLock(const SpinLock&) = delete;
    SpinLock& operator=(const SpinLock&) = delete;

    void lock() noexcept
    {
        while (flag_.test_and_set(std::memory_order_acquire))
        {
            PlatformSyncHooks::cpu_pause();
        }
    }

    [[nodiscard]] bool try_lock() noexcept
    {
        return !flag_.test_and_set(std::memory_order_acquire);
    }

    void unlock() noexcept { flag_.clear(std::memory_order_release); }

private:
    std::atomic_flag flag_ = ATOMIC_FLAG_INIT;
};

/// @brief SMP + ISR-safe spinlock saving/restoring local CPU interrupt mask.
class InterruptSafeSpinLock
{
public:
    constexpr InterruptSafeSpinLock() noexcept = default;
    InterruptSafeSpinLock(const InterruptSafeSpinLock&) = delete;
    InterruptSafeSpinLock& operator=(const InterruptSafeSpinLock&) = delete;

    PlatformSyncHooks::SavedInterruptState lock_irq_save() noexcept
    {
        const auto saved = PlatformSyncHooks::disable_local_interrupts();
        inner_.lock();
        return saved;
    }

    void unlock_irq_restore(PlatformSyncHooks::SavedInterruptState saved) noexcept
    {
        inner_.unlock();
        PlatformSyncHooks::restore_local_interrupts(saved);
    }

private:
    SpinLock inner_{};
};

/// @brief Lock-free reader / single-writer sequence lock for small consistent snapshots.
class SequenceLock
{
public:
    constexpr SequenceLock() noexcept = default;

    void write_begin() noexcept
    {
        writer_lock_.lock();
        const auto seq = sequence_.load(std::memory_order_relaxed);
        sequence_.store(seq + 1U, std::memory_order_release);
    }

    void write_end() noexcept
    {
        const auto seq = sequence_.load(std::memory_order_relaxed);
        sequence_.store(seq + 1U, std::memory_order_release);
        writer_lock_.unlock();
    }

    [[nodiscard]] std::uint32_t read_begin() const noexcept
    {
        for (;;)
        {
            const auto seq = sequence_.load(std::memory_order_acquire);
            if ((seq & 1U) == 0U)
            {
                return seq;
            }
            PlatformSyncHooks::cpu_pause();
        }
    }

    [[nodiscard]] bool read_retry(std::uint32_t start_seq) const noexcept
    {
        std::atomic_thread_fence(std::memory_order_acquire);
        return sequence_.load(std::memory_order_relaxed) != start_seq;
    }

private:
    SpinLock writer_lock_{};
    std::atomic<std::uint32_t> sequence_{0};
};

template <typename LockType> class ScopedLock
{
public:
    explicit ScopedLock(LockType& lock) noexcept
        : lock_(lock)
    {
        lock_.lock();
    }
    ScopedLock(const ScopedLock&) = delete;
    ScopedLock& operator=(const ScopedLock&) = delete;
    ~ScopedLock() noexcept { lock_.unlock(); }

private:
    LockType& lock_;
};

class ScopedInterruptLock
{
public:
    explicit ScopedInterruptLock(InterruptSafeSpinLock& lock) noexcept
        : lock_(lock)
        , saved_(lock.lock_irq_save())
    {
    }
    ScopedInterruptLock(const ScopedInterruptLock&) = delete;
    ScopedInterruptLock& operator=(const ScopedInterruptLock&) = delete;
    ~ScopedInterruptLock() noexcept { lock_.unlock_irq_restore(saved_); }

private:
    InterruptSafeSpinLock& lock_;
    PlatformSyncHooks::SavedInterruptState saved_;
};

} // namespace gbx::foundation
