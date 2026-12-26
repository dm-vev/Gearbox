/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ProcessManagement)
 * Module: GbxKernelProcess
 * File:   PriorityInheritanceLock.cpp
 *
 * Implements PriorityInheritanceLock ownership tracking, cycle detection,
 * bounded transitive priority boosting, and priority restoration on release.
 */

#include "gbx/Kernel/ProcessManagement/PriorityInheritanceLock.hpp"

namespace gbx::kernel::process
{

PriorityInheritanceLock::PriorityInheritanceLock() noexcept
{
    Reset();
}

foundation::Status PriorityInheritanceLock::RegisterTask(std::uint16_t taskId,
                                                         std::uint8_t basePriority) noexcept
{
    if (taskId >= kMaxTasks || basePriority > GBX_PRIORITY_MAX)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    if (m_tasks[taskId].registered)
    {
        return foundation::StatusCode::AlreadyExists;
    }
    TaskRecord& task = m_tasks[taskId];
    task.basePriority = basePriority;
    task.effectivePriority = basePriority;
    task.waitingOnLock = kInvalidId;
    task.heldLockCount = 0U;
    task.registered = true;
    return foundation::Status::ok();
}

foundation::Status PriorityInheritanceLock::UnregisterTask(std::uint16_t taskId) noexcept
{
    if (taskId >= kMaxTasks || !m_tasks[taskId].registered)
    {
        return foundation::StatusCode::NotFound;
    }
    if (m_tasks[taskId].heldLockCount > 0U || m_tasks[taskId].waitingOnLock != kInvalidId)
    {
        return foundation::StatusCode::Busy;
    }
    m_tasks[taskId] = TaskRecord{};
    return foundation::Status::ok();
}

foundation::Status PriorityInheritanceLock::SetBasePriority(std::uint16_t taskId,
                                                            std::uint8_t newBasePriority) noexcept
{
    if (taskId >= kMaxTasks || newBasePriority > GBX_PRIORITY_MAX)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    if (!m_tasks[taskId].registered)
    {
        return foundation::StatusCode::NotFound;
    }
    m_tasks[taskId].basePriority = newBasePriority;
    RecomputeTaskPriority(taskId);
    if (m_tasks[taskId].waitingOnLock != kInvalidId)
    {
        PropagateFromWaiter(m_tasks[taskId].waitingOnLock);
    }
    return foundation::Status::ok();
}

foundation::Expected<std::uint16_t> PriorityInheritanceLock::CreateLock() noexcept
{
    for (std::uint16_t lockId = 0U; lockId < kMaxLocks; ++lockId)
    {
        if (!m_locks[lockId].active)
        {
            m_locks[lockId] = LockRecord{};
            m_locks[lockId].waiters.fill(kInvalidId);
            m_locks[lockId].active = true;
            return lockId;
        }
    }
    return foundation::Status{foundation::StatusCode::QueueFull};
}

foundation::Status PriorityInheritanceLock::Acquire(std::uint16_t lockId,
                                                    std::uint16_t taskId) noexcept
{
    if (lockId >= kMaxLocks || taskId >= kMaxTasks || !m_locks[lockId].active ||
        !m_tasks[taskId].registered)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    LockRecord& lock = m_locks[lockId];
    if (lock.ownerTaskId == taskId)
    {
        return foundation::StatusCode::DeadlockDetected;
    }
    if (lock.ownerTaskId == kInvalidId)
    {
        lock.ownerTaskId = taskId;
        ++m_tasks[taskId].heldLockCount;
        return foundation::Status::ok();
    }
    if (m_tasks[taskId].waitingOnLock != kInvalidId)
    {
        return foundation::Status{foundation::StatusCode::InvalidState};
    }
    const foundation::Status edgeStatus = ValidateLockEdge(lockId, taskId);
    if (!edgeStatus.is_ok())
    {
        return edgeStatus;
    }
    if (lock.waiterCount >= kMaxWaitersPerLock)
    {
        return foundation::Status{foundation::StatusCode::QueueFull};
    }
    lock.waiters[lock.waiterCount++] = taskId;
    m_tasks[taskId].waitingOnLock = lockId;
    PropagateFromWaiter(lockId);
    return foundation::StatusCode::WouldBlock;
}

foundation::Expected<std::uint16_t> PriorityInheritanceLock::Release(std::uint16_t lockId,
                                                                     std::uint16_t taskId) noexcept
{
    if (lockId >= kMaxLocks || taskId >= kMaxTasks || !m_locks[lockId].active ||
        !m_tasks[taskId].registered)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    LockRecord& lock = m_locks[lockId];
    if (lock.ownerTaskId == kInvalidId)
    {
        return foundation::Status{foundation::StatusCode::InvalidState};
    }
    if (lock.ownerTaskId != taskId)
    {
        return foundation::Status{foundation::StatusCode::AccessDenied};
    }

    --m_tasks[taskId].heldLockCount;
    const std::uint16_t nextOwner = PopHighestPriorityWaiter(lock);
    lock.ownerTaskId = nextOwner;
    RecomputeTaskPriority(taskId);
    if (m_tasks[taskId].waitingOnLock != kInvalidId)
    {
        PropagateFromWaiter(m_tasks[taskId].waitingOnLock);
    }

    if (nextOwner != kInvalidId)
    {
        m_tasks[nextOwner].waitingOnLock = kInvalidId;
        ++m_tasks[nextOwner].heldLockCount;
        RecomputeTaskPriority(nextOwner);
    }
    return nextOwner;
}

std::uint8_t PriorityInheritanceLock::EffectivePriority(std::uint16_t taskId) const noexcept
{
    return (taskId < kMaxTasks && m_tasks[taskId].registered) ? m_tasks[taskId].effectivePriority
                                                              : 0U;
}

std::uint8_t PriorityInheritanceLock::BasePriority(std::uint16_t taskId) const noexcept
{
    return (taskId < kMaxTasks && m_tasks[taskId].registered) ? m_tasks[taskId].basePriority : 0U;
}

std::uint16_t PriorityInheritanceLock::OwnerOf(std::uint16_t lockId) const noexcept
{
    return (lockId < kMaxLocks && m_locks[lockId].active) ? m_locks[lockId].ownerTaskId
                                                          : kInvalidId;
}

std::size_t PriorityInheritanceLock::WaiterCount(std::uint16_t lockId) const noexcept
{
    return (lockId < kMaxLocks && m_locks[lockId].active) ? m_locks[lockId].waiterCount : 0U;
}

void PriorityInheritanceLock::Reset() noexcept
{
    m_tasks.fill(TaskRecord{});
    for (LockRecord& lock : m_locks)
    {
        lock = LockRecord{};
        lock.waiters.fill(kInvalidId);
    }
}

foundation::Status
PriorityInheritanceLock::ValidateLockEdge(std::uint16_t lockId,
                                          std::uint16_t waiterTaskId) const noexcept
{
    std::uint16_t cursorLock = lockId;
    for (std::size_t depth = 0U; depth < kMaxInheritanceDepth; ++depth)
    {
        const std::uint16_t owner = m_locks[cursorLock].ownerTaskId;
        if (owner == kInvalidId)
        {
            return foundation::Status::ok();
        }
        if (owner == waiterTaskId)
        {
            return foundation::StatusCode::DeadlockDetected;
        }
        cursorLock = m_tasks[owner].waitingOnLock;
        if (cursorLock == kInvalidId)
        {
            return foundation::Status::ok();
        }
    }
    return foundation::StatusCode::InheritanceDepthExceeded;
}

std::uint8_t
PriorityInheritanceLock::ComputeHighestWaiterPriority(std::uint16_t lockId) const noexcept
{
    std::uint8_t highest = 0U;
    const LockRecord& lock = m_locks[lockId];
    for (std::size_t index = 0U; index < lock.waiterCount; ++index)
    {
        const std::uint16_t waiterId = lock.waiters[index];
        const std::uint8_t waiterPrio = m_tasks[waiterId].effectivePriority;
        if (waiterPrio > highest)
        {
            highest = waiterPrio;
        }
    }
    return highest;
}

void PriorityInheritanceLock::RecomputeTaskPriority(std::uint16_t taskId) noexcept
{
    std::uint8_t best = m_tasks[taskId].basePriority;
    for (std::uint16_t lockId = 0U; lockId < kMaxLocks; ++lockId)
    {
        if (m_locks[lockId].active && m_locks[lockId].ownerTaskId == taskId)
        {
            const std::uint8_t waiterMax = ComputeHighestWaiterPriority(lockId);
            if (waiterMax > best)
            {
                best = waiterMax;
            }
        }
    }
    m_tasks[taskId].effectivePriority = best;
}

void PriorityInheritanceLock::PropagateFromWaiter(std::uint16_t startLockId) noexcept
{
    std::uint16_t cursorLock = startLockId;
    for (std::size_t depth = 0U; depth < kMaxInheritanceDepth && cursorLock != kInvalidId; ++depth)
    {
        const std::uint16_t owner = m_locks[cursorLock].ownerTaskId;
        if (owner == kInvalidId)
        {
            break;
        }
        RecomputeTaskPriority(owner);
        cursorLock = m_tasks[owner].waitingOnLock;
    }
}

std::uint16_t PriorityInheritanceLock::PopHighestPriorityWaiter(LockRecord& lock) noexcept
{
    if (lock.waiterCount == 0U)
    {
        return kInvalidId;
    }
    std::size_t bestIndex = 0U;
    std::uint8_t bestPrio = m_tasks[lock.waiters[0]].effectivePriority;
    for (std::size_t index = 1U; index < lock.waiterCount; ++index)
    {
        const std::uint8_t prio = m_tasks[lock.waiters[index]].effectivePriority;
        if (prio > bestPrio)
        {
            bestPrio = prio;
            bestIndex = index;
        }
    }
    const std::uint16_t winner = lock.waiters[bestIndex];
    for (std::size_t shift = bestIndex + 1U; shift < lock.waiterCount; ++shift)
    {
        lock.waiters[shift - 1U] = lock.waiters[shift];
    }
    --lock.waiterCount;
    lock.waiters[lock.waiterCount] = kInvalidId;
    return winner;
}

} // namespace gbx::kernel::process
