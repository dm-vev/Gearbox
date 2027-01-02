/*
 * Gearbox6 OS — Bare-metal ESP32-S3
 * File:   SchedulerWait.cpp
 */

#include "gbx/Kernel/ProcessManagement/DualCoreScheduler.hpp"

namespace gbx::kernel::process
{
using foundation::Deadline;
using foundation::MonotonicTime;
using foundation::StatusCode;

foundation::Status DualCoreScheduler::BlockCurrent(std::uint8_t core, std::uint32_t key,
                                                   GbxThreadState reason, Deadline deadline,
                                                   MonotonicTime now) noexcept
{
    if (core >= kMaxCores || key == 0U || reason < GBX_THREAD_BLOCKED_MUTEX ||
        reason > GBX_THREAD_BLOCKED_WAITSET)
        return StatusCode::InvalidArgument;
    const auto id = RunningTask(core);
    if (id == kInvalidTask)
        return StatusCode::InvalidState;
    if (deadline.is_expired(now))
        return StatusCode::TimedOut;
    auto& slot = m_tasks[id];
    if (!deadline.is_infinite())
    {
        auto timer = m_timers.ScheduleOneShot(id, deadline, true);
        if (!timer.has_value())
            return timer.error();
        slot.sleepTimerId = *timer;
    }
    AccountRunningTime(core, now);
    slot.state = reason;
    slot.waitKey = key;
    slot.timedOut = false;
    m_cores[core].runningTask = kInvalidTask;
    DispatchNextIfIdle(m_cores[core], now);
    return foundation::Status::ok();
}

std::uint8_t DualCoreScheduler::Wake(std::uint32_t key, MonotonicTime now) noexcept
{
    auto mask = WakeExpiredTimers(now);
    if (key == 0U)
        return mask;
    for (std::uint16_t id = 0; id < kMaxTasks; ++id)
    {
        auto& slot = m_tasks[id];
        if (slot.waitKey != key)
            continue;
        if (slot.sleepTimerId != 0U)
            (void)m_timers.Cancel(slot.sleepTimerId);
        slot.sleepTimerId = 0;
        slot.waitKey = 0;
        slot.sliceRemaining = slot.quantum;
        auto& queue = m_cores[slot.assignedCore].runQueue;
        // Each task owns its queue node, so an unlinked blocked task always fits.
        if (queue.Enqueue(id, slot.priority, slot.affinity).is_ok())
        {
            slot.state = GBX_THREAD_READY;
            mask |= static_cast<std::uint8_t>(1U << slot.assignedCore);
        }
    }
    return mask;
}

std::uint8_t DualCoreScheduler::WakeExpiredTimers(MonotonicTime now) noexcept
{
    std::uint8_t mask = 0;
    ExpiredTimer timer{};
    while (m_timers.Advance(now, {&timer, 1U}) == 1U)
    {
        const auto id = static_cast<std::uint16_t>(timer.ownerId);
        auto* slot = LookupTask(id);
        if (!slot || timer.timerId != slot->sleepTimerId)
            continue;
        slot->sleepTimerId = 0;
        slot->timedOut = slot->waitKey != 0U;
        slot->waitKey = 0;
        slot->sliceRemaining = slot->quantum;
        if (m_cores[slot->assignedCore]
                .runQueue.Enqueue(id, slot->priority, slot->affinity)
                .is_ok())
        {
            slot->state = GBX_THREAD_READY;
            mask |= static_cast<std::uint8_t>(1U << slot->assignedCore);
        }
    }
    return mask;
}

std::uint8_t DualCoreScheduler::AdvanceCore(std::uint8_t core, MonotonicTime now) noexcept
{
    if (core >= kMaxCores)
        return 0;
    AccountRunningTime(core, now);
    const auto mask = WakeExpiredTimers(now);
    EvaluateCoreDispatch(core, now);
    return static_cast<std::uint8_t>(mask & ~(1U << core));
}

Deadline DualCoreScheduler::NextDispatchDeadline(std::uint8_t core) const noexcept
{
    const auto timer = m_timers.NextDeadline(false);
    const auto id = RunningTask(core);
    if (id == kInvalidTask)
        return timer;
    const auto& state = m_cores[core];
    const auto& slot = m_tasks[id];
    if (state.runQueue.IsEmpty() || state.runQueue.HighestPriority() < slot.priority)
        return timer;
    const auto slice = Deadline::after(state.lastAccountTime, slot.sliceRemaining);
    return slice < timer ? slice : timer;
}
} // namespace gbx::kernel::process
