/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ProcessManagement)
 * Module: GbxKernelProcess
 * File:   PriorityInheritanceLock.hpp
 *
 * Declares PriorityInheritanceLock, a deterministic multi-lock priority
 * inheritance manager with cycle/deadlock detection and bounded transitive
 * boost propagation. Fixed static arrays; zero heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessTypes.h"

namespace gbx::kernel::process
{

/// Deterministic multi-lock priority inheritance manager preventing priority inversion.
/// Tracks base vs effective priorities, propagates transitive boosts up to a bounded depth,
/// detects cycles/deadlocks, and restores exact priorities across multi-lock releases.
class PriorityInheritanceLock
{
public:
    static constexpr std::size_t kMaxLocks = 16U;
    static constexpr std::size_t kMaxTasks = 64U;
    static constexpr std::size_t kMaxWaitersPerLock = 16U;
    static constexpr std::size_t kMaxInheritanceDepth = 8U;
    static constexpr std::uint16_t kInvalidId = 0xFFFFU;

    PriorityInheritanceLock() noexcept;

    [[nodiscard]] foundation::Status RegisterTask(std::uint16_t taskId,
                                                  std::uint8_t basePriority) noexcept;
    [[nodiscard]] foundation::Status UnregisterTask(std::uint16_t taskId) noexcept;
    [[nodiscard]] foundation::Status SetBasePriority(std::uint16_t taskId,
                                                     std::uint8_t newBasePriority) noexcept;

    [[nodiscard]] foundation::Expected<std::uint16_t> CreateLock() noexcept;

    /// Acquires an uncontended lock (Ok), detects cycles/depth overflows, or records the waiter
    /// edge, propagates priority boost transitively, and returns WouldBlock.
    [[nodiscard]] foundation::Status Acquire(std::uint16_t lockId, std::uint16_t taskId) noexcept;

    /// Releases ownership, recomputes priority, and transfers ownership to the highest-priority
    /// waiter (returning its taskId, or kInvalidId if no task was waiting).
    [[nodiscard]] foundation::Expected<std::uint16_t> Release(std::uint16_t lockId,
                                                              std::uint16_t taskId) noexcept;

    [[nodiscard]] std::uint8_t EffectivePriority(std::uint16_t taskId) const noexcept;
    [[nodiscard]] std::uint8_t BasePriority(std::uint16_t taskId) const noexcept;
    [[nodiscard]] std::uint16_t OwnerOf(std::uint16_t lockId) const noexcept;
    [[nodiscard]] std::size_t WaiterCount(std::uint16_t lockId) const noexcept;

    void Reset() noexcept;

private:
    struct TaskRecord
    {
        std::uint8_t basePriority{0U};
        std::uint8_t effectivePriority{0U};
        std::uint16_t waitingOnLock{kInvalidId};
        std::uint16_t heldLockCount{0U};
        bool registered{false};
    };

    struct LockRecord
    {
        std::uint16_t ownerTaskId{kInvalidId};
        std::array<std::uint16_t, kMaxWaitersPerLock> waiters{};
        std::size_t waiterCount{0U};
        bool active{false};
    };

    [[nodiscard]] foundation::Status ValidateLockEdge(std::uint16_t lockId,
                                                      std::uint16_t waiterTaskId) const noexcept;
    [[nodiscard]] std::uint8_t ComputeHighestWaiterPriority(std::uint16_t lockId) const noexcept;
    void RecomputeTaskPriority(std::uint16_t taskId) noexcept;
    void PropagateFromWaiter(std::uint16_t startLockId) noexcept;
    [[nodiscard]] std::uint16_t PopHighestPriorityWaiter(LockRecord& lock) noexcept;

    std::array<TaskRecord, kMaxTasks> m_tasks{};
    std::array<LockRecord, kMaxLocks> m_locks{};
};

} // namespace gbx::kernel::process
