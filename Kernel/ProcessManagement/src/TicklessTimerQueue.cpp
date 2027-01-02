/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ProcessManagement)
 * Module: GbxKernelProcess
 * File:   TicklessTimerQueue.cpp
 *
 * Implements sorted-array insertion, cancellation, monotonic deadline advance,
 * and overflow-safe periodic overrun computation. Zero heap allocation.
 */

#include "gbx/Kernel/ProcessManagement/TicklessTimerQueue.hpp"

#include <limits>

namespace gbx::kernel::process
{

foundation::Expected<std::uint32_t>
TicklessTimerQueue::ScheduleOneShot(std::uint64_t ownerId, foundation::Deadline deadline,
                                    bool wakeFromSleep) noexcept
{
    return InsertEntry(ownerId, deadline, foundation::Duration::zero(), false, wakeFromSleep);
}

foundation::Expected<std::uint32_t>
TicklessTimerQueue::SchedulePeriodic(std::uint64_t ownerId, foundation::Deadline firstDeadline,
                                     foundation::Duration period, bool wakeFromSleep) noexcept
{
    if (period.nanoseconds() <= 0 || period.is_infinite())
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    return InsertEntry(ownerId, firstDeadline, period, true, wakeFromSleep);
}

foundation::Status TicklessTimerQueue::Cancel(std::uint32_t timerId) noexcept
{
    if (timerId == 0U)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    for (std::size_t index = 0U; index < m_count; ++index)
    {
        if (m_entries[index].timerId == timerId)
        {
            RemoveAt(index);
            return foundation::Status::ok();
        }
    }
    return foundation::StatusCode::NotFound;
}

foundation::Deadline TicklessTimerQueue::NextDeadline(bool wakeFromSleepOnly) const noexcept
{
    for (std::size_t index = 0U; index < m_count; ++index)
    {
        if (!wakeFromSleepOnly || m_entries[index].wakeFromSleep)
        {
            return m_entries[index].deadline;
        }
    }
    return foundation::Deadline::infinite();
}

foundation::Duration TicklessTimerQueue::TicklessDelta(foundation::MonotonicTime now,
                                                       bool wakeFromSleepOnly) const noexcept
{
    const foundation::Deadline next = NextDeadline(wakeFromSleepOnly);
    if (next.is_infinite())
    {
        return foundation::Duration::infinite();
    }
    if (next.is_expired(now))
    {
        return foundation::Duration::zero();
    }
    return foundation::MonotonicTime{next.absolute_nanoseconds()} - now;
}

std::size_t TicklessTimerQueue::Advance(foundation::MonotonicTime now,
                                        std::span<ExpiredTimer> outExpired) noexcept
{
    std::size_t fired = 0U;
    while (m_count > 0U && fired < outExpired.size())
    {
        if (!m_entries[0].deadline.is_expired(now))
        {
            break;
        }

        TimerEntry entry = m_entries[0];
        RemoveAt(0U);

        ExpiredTimer record{};
        record.timerId = entry.timerId;
        record.ownerId = entry.ownerId;
        record.scheduledDeadline = entry.deadline;

        if (entry.periodic)
        {
            record.overruns = ComputeOverruns(entry.deadline, entry.period, now);
            InsertSorted(entry);
        }

        outExpired[fired++] = record;
    }
    return fired;
}

std::size_t TicklessTimerQueue::ActiveCount() const noexcept
{
    return m_count;
}

bool TicklessTimerQueue::IsActive(std::uint32_t timerId) const noexcept
{
    for (std::size_t index = 0U; index < m_count; ++index)
    {
        if (m_entries[index].timerId == timerId)
        {
            return true;
        }
    }
    return false;
}

void TicklessTimerQueue::Clear() noexcept
{
    m_entries.fill(TimerEntry{});
    m_count = 0U;
    m_nextTimerId = 1U;
}

foundation::Expected<std::uint32_t> TicklessTimerQueue::InsertEntry(std::uint64_t ownerId,
                                                                    foundation::Deadline deadline,
                                                                    foundation::Duration period,
                                                                    bool periodic,
                                                                    bool wakeFromSleep) noexcept
{
    if (m_count >= kMaxTimers)
    {
        return foundation::Status{foundation::StatusCode::QueueFull};
    }
    std::uint32_t assignedId;
    do
    {
        assignedId = m_nextTimerId++;
        if (!m_nextTimerId)
            m_nextTimerId = 1;
    } while (IsActive(assignedId));

    TimerEntry entry{};
    entry.timerId = assignedId;
    entry.ownerId = ownerId;
    entry.deadline = deadline;
    entry.period = period;
    entry.periodic = periodic;
    entry.wakeFromSleep = wakeFromSleep;

    InsertSorted(entry);
    return assignedId;
}

void TicklessTimerQueue::InsertSorted(const TimerEntry& entry) noexcept
{
    std::size_t insertPos = m_count;
    while (insertPos > 0U)
    {
        const TimerEntry& prev = m_entries[insertPos - 1U];
        const bool earlierDeadline = entry.deadline < prev.deadline;
        const bool sameDeadlineLowerId =
            (entry.deadline == prev.deadline) && (entry.timerId < prev.timerId);
        if (!earlierDeadline && !sameDeadlineLowerId)
        {
            break;
        }
        m_entries[insertPos] = prev;
        --insertPos;
    }
    m_entries[insertPos] = entry;
    ++m_count;
}

void TicklessTimerQueue::RemoveAt(std::size_t index) noexcept
{
    for (std::size_t shift = index + 1U; shift < m_count; ++shift)
    {
        m_entries[shift - 1U] = m_entries[shift];
    }
    --m_count;
    m_entries[m_count] = TimerEntry{};
}

std::uint32_t TicklessTimerQueue::ComputeOverruns(foundation::Deadline& deadline,
                                                  foundation::Duration period,
                                                  foundation::MonotonicTime now) noexcept
{
    const std::uint64_t periodNs = static_cast<std::uint64_t>(period.nanoseconds());
    const std::uint64_t dueNs = deadline.absolute_nanoseconds();
    const std::uint64_t nowNs = now.nanoseconds();
    const std::uint64_t elapsed = (nowNs >= dueNs) ? (nowNs - dueNs) : 0ULL;
    const std::uint64_t missed = elapsed / periodNs;
    const std::uint64_t maxNs = std::numeric_limits<std::uint64_t>::max();

    if (missed >= (maxNs - dueNs) / periodNs)
    {
        deadline = foundation::Deadline::infinite();
    }
    else
    {
        const std::uint64_t steps = missed + 1ULL;
        deadline = foundation::Deadline{dueNs + (steps * periodNs)};
    }

    const std::uint64_t maxOverruns = std::numeric_limits<std::uint32_t>::max();
    return static_cast<std::uint32_t>((missed > maxOverruns) ? maxOverruns : missed);
}

} // namespace gbx::kernel::process
