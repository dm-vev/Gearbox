/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ProcessManagement)
 * Module: GbxKernelProcess
 * File:   TicklessTimerQueue.hpp
 *
 * Declares TicklessTimerQueue, a monotonic fixed-capacity deadline-sorted
 * timer queue supporting one-shot, periodic, wake-from-sleep filtering, and
 * exact overrun counting. Zero heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::kernel::process
{

/// Record emitted for each timer deadline that has elapsed during Advance.
struct ExpiredTimer
{
    std::uint32_t timerId{0U}; ///< Timer handle ID.
    std::uint64_t ownerId{0U}; ///< Owner/task identifier.
    foundation::Deadline scheduledDeadline{foundation::Deadline::infinite()}; ///< Fired deadline.
    std::uint32_t overruns{0U}; ///< Missed periodic ticks.
};

/// Monotonic tickless timer queue using a fixed-capacity deadline-sorted array.
/// Supports one-shot and periodic timers, wake-from-sleep filtering, and exact overrun counts.
class TicklessTimerQueue
{
public:
    static constexpr std::size_t kMaxTimers = 64U;

    constexpr TicklessTimerQueue() noexcept = default;

    [[nodiscard]] foundation::Expected<std::uint32_t>
    ScheduleOneShot(std::uint64_t ownerId, foundation::Deadline deadline,
                    bool wakeFromSleep = false) noexcept;

    [[nodiscard]] foundation::Expected<std::uint32_t>
    SchedulePeriodic(std::uint64_t ownerId, foundation::Deadline firstDeadline,
                     foundation::Duration period, bool wakeFromSleep = false) noexcept;

    [[nodiscard]] foundation::Status Cancel(std::uint32_t timerId) noexcept;

    [[nodiscard]] foundation::Deadline NextDeadline(bool wakeFromSleepOnly = false) const noexcept;
    [[nodiscard]] foundation::Duration TicklessDelta(foundation::MonotonicTime now,
                                                     bool wakeFromSleepOnly = false) const noexcept;

    [[nodiscard]] std::size_t Advance(foundation::MonotonicTime now,
                                      std::span<ExpiredTimer> outExpired) noexcept;

    [[nodiscard]] std::size_t ActiveCount() const noexcept;
    [[nodiscard]] bool IsActive(std::uint32_t timerId) const noexcept;

    void Clear() noexcept;

private:
    struct TimerEntry
    {
        std::uint32_t timerId{0U};
        std::uint64_t ownerId{0U};
        foundation::Deadline deadline{foundation::Deadline::infinite()};
        foundation::Duration period{foundation::Duration::zero()};
        bool periodic{false};
        bool wakeFromSleep{false};
    };

    [[nodiscard]] foundation::Expected<std::uint32_t>
    InsertEntry(std::uint64_t ownerId, foundation::Deadline deadline, foundation::Duration period,
                bool periodic, bool wakeFromSleep) noexcept;
    void InsertSorted(const TimerEntry& entry) noexcept;
    void RemoveAt(std::size_t index) noexcept;
    [[nodiscard]] static std::uint32_t ComputeOverruns(foundation::Deadline& deadline,
                                                       foundation::Duration period,
                                                       foundation::MonotonicTime now) noexcept;

    std::array<TimerEntry, kMaxTimers> m_entries{};
    std::size_t m_count{0U};
    std::uint32_t m_nextTimerId{1U};
};

} // namespace gbx::kernel::process
