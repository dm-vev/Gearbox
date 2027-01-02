/*
 * Gearbox6 OS — Bare-metal ESP32-S3
 * File:   TaskRuntime.cpp
 */

#include "gbx/Kernel/ProcessManagement/DualCoreRuntime.hpp"
namespace gbx::kernel::process
{
using foundation::Deadline;
using foundation::MonotonicTime;
using foundation::ScopedInterruptLock;
using foundation::Status;
using foundation::StatusCode;

void DualCoreRuntime::AdvanceLocked(std::uint8_t core, MonotonicTime now) noexcept
{
    const auto peer = m_scheduler.AdvanceCore(core, now);
    if (peer && m_hooks.raiseIpi)
        m_hooks.raiseIpi(core ^ 1U, m_hooks.context);
}

foundation::Expected<std::uint16_t> DualCoreRuntime::StartTask(std::uint8_t core,
                                                               std::uint8_t priority) noexcept
{
    if (core >= 2U)
        return Status{StatusCode::InvalidArgument};
    ScopedInterruptLock guard(m_lock);
    auto task =
        m_scheduler.CreateTask(priority, core == 0U ? GBX_CORE_0_REALTIME : GBX_CORE_1_GENERAL);
    if (!task.has_value())
        return task.error();
    const auto now = CurrentTime();
    const auto st = m_scheduler.EnqueueTask(*task, now);
    if (!st.is_ok())
    {
        (void)m_scheduler.TerminateTask(*task, now);
        return st;
    }
    ProgramNextCompareLocked(core, now);
    return task;
}

Status DualCoreRuntime::EndTask(std::uint16_t id) noexcept
{
    ScopedInterruptLock guard(m_lock);
    return m_scheduler.TerminateTask(id, CurrentTime());
}

std::uint16_t DualCoreRuntime::CurrentTask(std::uint8_t core) noexcept
{
    ScopedInterruptLock guard(m_lock);
    return m_scheduler.RunningTask(core);
}

Status DualCoreRuntime::DelayCurrent(std::uint8_t core, std::uint32_t ticks) noexcept
{
    ScopedInterruptLock guard(m_lock);
    const auto id = m_scheduler.RunningTask(core);
    if (id == DualCoreScheduler::kInvalidTask)
        return StatusCode::InvalidState;
    const auto now = CurrentTime();
    const auto st =
        ticks == 0U ? m_scheduler.YieldCurrent(core, now)
                    : m_scheduler.SleepUntil(
                          id, Deadline::after(now, foundation::Duration::from_milliseconds(ticks)),
                          now, true);
    ProgramNextCompareLocked(core, now);
    return st;
}

Status DualCoreRuntime::Wait(std::uint8_t core, std::uint32_t key, GbxThreadState reason,
                             Deadline deadline) noexcept
{
    ScopedInterruptLock guard(m_lock);
    const auto now = CurrentTime();
    const auto st = m_scheduler.BlockCurrent(core, key, reason, deadline, now);
    if (st.is_ok())
        ProgramNextCompareLocked(core, now);
    return st;
}

std::uint8_t DualCoreRuntime::Signal(std::uint32_t key) noexcept
{
    std::uint8_t mask = 0;
    {
        ScopedInterruptLock guard(m_lock);
        mask = m_scheduler.Wake(key, CurrentTime());
    }
    for (std::uint8_t core = 0; core < 2; ++core)
        if (mask & (1U << core))
            (void)SendRescheduleIpi(core);
    return mask;
}

std::uint32_t DualCoreRuntime::SleepBudgetMs(std::uint32_t requested) noexcept
{
    ScopedInterruptLock guard(m_lock);
    const auto delta = m_scheduler.IdleTicklessDelta(CurrentTime(), false);
    if (delta.is_infinite() || delta.milliseconds() >= requested)
        return requested;
    return static_cast<std::uint32_t>(delta.milliseconds());
}

bool DualCoreRuntime::ArmIdle(std::uint8_t core, std::uint32_t budget) noexcept
{
    ScopedInterruptLock guard(m_lock);
    if (!m_hooks.programTimerCompare || !budget || core >= 2 ||
        m_scheduler.RunningTask(core) != DualCoreScheduler::kInvalidTask)
        return false;
    auto now = CurrentTime();
    auto deadline = Deadline::after(now, foundation::Duration::from_milliseconds(budget));
    auto next = m_scheduler.NextDispatchDeadline(core);
    if (next < deadline)
        deadline = next;
    if (deadline.is_expired(now))
        return false;
    m_hooks.programTimerCompare(core, deadline.absolute_nanoseconds(), m_hooks.context);
    return true;
}

bool DualCoreRuntime::WaitForResume(std::uint32_t maxSpins) const noexcept
{
    while (IsCore1Parked() && maxSpins > 0U)
    {
        --maxSpins;
        foundation::PlatformSyncHooks::cpu_pause();
    }
    return !IsCore1Parked();
}
} // namespace gbx::kernel::process
