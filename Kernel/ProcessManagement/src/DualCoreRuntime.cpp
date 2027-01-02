/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Process Management (World0)
 * Module: GbxKernelProcess
 * File:   DualCoreRuntime.cpp
 *
 * Implementation of timer-driven scheduling ticks, cross-core IPI servicing,
 * Core 1 loop stepping, and bounded Flash cache-suspend Core 1 parking.
 */

#include "gbx/Kernel/ProcessManagement/DualCoreRuntime.hpp"

#include "gbx/Foundation/Synchronization.hpp"

namespace gbx::kernel::process
{

DualCoreRuntime::DualCoreRuntime(DualCoreScheduler& scheduler,
                                 const DualCoreHardwareHooks& hooks) noexcept
    : m_scheduler(scheduler)
    , m_hooks(hooks)
{
}

foundation::MonotonicTime DualCoreRuntime::CurrentTime() const noexcept
{
    const std::uint64_t ns = (m_hooks.getNowNs != nullptr) ? m_hooks.getNowNs(m_hooks.context) : 0U;
    return foundation::MonotonicTime{ns};
}

void DualCoreRuntime::ProgramNextCompareLocked(std::uint8_t coreId,
                                               foundation::MonotonicTime now) noexcept
{
    if (m_hooks.programTimerCompare == nullptr)
    {
        return;
    }
    const foundation::Deadline next = m_scheduler.NextDispatchDeadline(coreId);
    const std::uint64_t fallback =
        now.nanoseconds() +
        static_cast<std::uint64_t>(DualCoreScheduler::kDefaultQuantum.nanoseconds());
    // Idle housekeeping bounds watchdog latency. Never program an infinite compare.
    const auto idle = now.nanoseconds() + 100000000ULL;
    const auto limit =
        m_scheduler.RunningTask(coreId) == DualCoreScheduler::kInvalidTask ? idle : fallback;
    const auto deadline = next.absolute_nanoseconds();
    const auto targetNs = deadline <= now.nanoseconds() ? now.nanoseconds() + 1000ULL
                                                        : (deadline < limit ? deadline : limit);
    m_hooks.programTimerCompare(coreId, targetNs, m_hooks.context);
}

foundation::Status DualCoreRuntime::Initialize() noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    const foundation::MonotonicTime now = CurrentTime();
    ProgramNextCompareLocked(DualCoreScheduler::kCoreRealtime, now);
    ProgramNextCompareLocked(DualCoreScheduler::kCoreGeneral, now);
    return foundation::Status::ok();
}

foundation::Status DualCoreRuntime::HandleTimerCompareIrq(std::uint8_t coreId) noexcept
{
    if (coreId >= DualCoreScheduler::kMaxCores)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (m_hooks.clearTimerIrq != nullptr)
    {
        m_hooks.clearTimerIrq(coreId, m_hooks.context);
    }
    foundation::ScopedInterruptLock guard(m_lock);
    const foundation::MonotonicTime now = CurrentTime();
    AdvanceLocked(coreId, now);
    if (coreId == DualCoreScheduler::kCoreRealtime)
    {
        ++m_stats.timerIrqCountCore0;
    }
    else
    {
        ++m_stats.timerIrqCountCore1;
    }
    ProgramNextCompareLocked(coreId, now);
    return foundation::Status::ok();
}

foundation::Status DualCoreRuntime::SendRescheduleIpi(std::uint8_t targetCore) noexcept
{
    if (targetCore >= DualCoreScheduler::kMaxCores)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::uint8_t channel = (targetCore == DualCoreScheduler::kCoreRealtime)
                                     ? kIpiChannelRescheduleCore0
                                     : kIpiChannelRescheduleCore1;
    {
        foundation::ScopedInterruptLock guard(m_lock);
        if (!m_hooks.raiseIpi)
            return foundation::StatusCode::NotSupported;
        ++m_stats.ipiSentCount;
    }
    if (m_hooks.raiseIpi != nullptr)
    {
        m_hooks.raiseIpi(channel, m_hooks.context);
    }
    return foundation::Status::ok();
}

foundation::Status DualCoreRuntime::ServiceIpi(std::uint8_t ipiChannel) noexcept
{
    if (ipiChannel > kIpiChannelFlashParkCore1)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (m_hooks.ackIpi != nullptr)
    {
        m_hooks.ackIpi(ipiChannel, m_hooks.context);
    }
    {
        foundation::ScopedInterruptLock guard(m_lock);
        ++m_stats.ipiHandledCount;
    }

    if (ipiChannel == kIpiChannelFlashParkCore1)
    {
        if (!IsFlashParkRequested())
            return foundation::Status::ok();
        if (m_hooks.enterParkLoop != nullptr)
        {
            m_hooks.enterParkLoop(&m_core1ParkRequested, &m_core1ParkedAck, m_hooks.context);
        }
        else
        {
            __atomic_store_n(&m_core1ParkedAck, 1U, __ATOMIC_RELEASE);
            while (__atomic_load_n(&m_core1ParkRequested, __ATOMIC_ACQUIRE) != 0U)
            {
                foundation::PlatformSyncHooks::cpu_pause();
            }
            __atomic_store_n(&m_core1ParkedAck, 0U, __ATOMIC_RELEASE);
        }
        return foundation::Status::ok();
    }

    foundation::ScopedInterruptLock guard(m_lock);
    const std::uint8_t targetCore = (ipiChannel == kIpiChannelRescheduleCore0)
                                        ? DualCoreScheduler::kCoreRealtime
                                        : DualCoreScheduler::kCoreGeneral;
    const foundation::MonotonicTime now = CurrentTime();
    AdvanceLocked(targetCore, now);
    ProgramNextCompareLocked(targetCore, now);
    return foundation::Status::ok();
}

foundation::Status DualCoreRuntime::ParkCore1ForFlashOp(std::uint32_t maxSpinIterations) noexcept
{
    if (!IsCore1Running() || !m_hooks.raiseIpi)
        return foundation::StatusCode::InvalidState;
    if (!WaitForResume(maxSpinIterations))
        return foundation::StatusCode::Busy;
    std::uint32_t expected = 0U;
    if (!__atomic_compare_exchange_n(&m_core1ParkRequested, &expected, 1U, false, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE))
        return foundation::StatusCode::Busy;
    if (m_hooks.raiseIpi != nullptr)
    {
        m_hooks.raiseIpi(kIpiChannelFlashParkCore1, m_hooks.context);
    }
    std::uint32_t spins = 0U;
    while (__atomic_load_n(&m_core1ParkedAck, __ATOMIC_ACQUIRE) == 0U)
    {
        if (spins >= maxSpinIterations)
        {
            __atomic_store_n(&m_core1ParkRequested, 0U, __ATOMIC_RELEASE);
            if (m_hooks.ackIpi)
                m_hooks.ackIpi(kIpiChannelFlashParkCore1, m_hooks.context);
            return foundation::StatusCode::TimedOut;
        }
        ++spins;
        foundation::PlatformSyncHooks::cpu_pause();
    }
    foundation::ScopedInterruptLock guard(m_lock);
    ++m_stats.flashParkOperations;
    return foundation::Status::ok();
}

void DualCoreRuntime::ServicePendingFlashPark() noexcept
{
    if (IsFlashParkRequested())
    {
        static_cast<void>(ServiceIpi(kIpiChannelFlashParkCore1));
    }
}

void DualCoreRuntime::ResumeCore1AfterFlashOp() noexcept
{
    __atomic_store_n(&m_core1ParkRequested, 0U, __ATOMIC_RELEASE);
#if defined(__XTENSA__)
    for (std::uint32_t spins = 0U;
         spins < 400000U && __atomic_load_n(&m_core1ParkedAck, __ATOMIC_ACQUIRE) != 0U; ++spins)
    {
        foundation::PlatformSyncHooks::cpu_pause();
    }
#endif
}

foundation::Status DualCoreRuntime::StartCore1Runtime() noexcept
{
    m_core1StopRequested.store(false, std::memory_order_release);
    m_core1Running.store(true, std::memory_order_release);
    return foundation::Status::ok();
}

void DualCoreRuntime::RequestCore1Stop() noexcept
{
    m_core1StopRequested.store(true, std::memory_order_release);
    if (m_hooks.raiseIpi)
        m_hooks.raiseIpi(kIpiChannelRescheduleCore1, m_hooks.context);
    __atomic_store_n(&m_core1ParkRequested, 0U, __ATOMIC_RELEASE);
}

foundation::Expected<std::uint16_t> DualCoreRuntime::RunCore1Iteration() noexcept
{
    if (StopRequested())
    {
        FinishCore1();
        return foundation::Status{foundation::StatusCode::Canceled};
    }
    if (__atomic_load_n(&m_core1ParkRequested, __ATOMIC_ACQUIRE) != 0U)
    {
        const foundation::Status st = ServiceIpi(kIpiChannelFlashParkCore1);
        if (!st.is_ok())
        {
            return st;
        }
    }
    foundation::MonotonicTime now{};
    foundation::Expected<std::uint16_t> dispatched{
        foundation::Status{foundation::StatusCode::QueueEmpty}};
    {
        foundation::ScopedInterruptLock guard(m_lock);
        now = CurrentTime();
        ++m_stats.core1LoopIterations;
        AdvanceLocked(DualCoreScheduler::kCoreGeneral, now);
        dispatched = m_scheduler.DispatchCore(DualCoreScheduler::kCoreGeneral, now);
    }
    if (dispatched.has_value() && m_hooks.stepTask != nullptr)
    {
        m_hooks.stepTask(dispatched.value(), now, m_hooks.context);
    }
    return dispatched;
}

void DualCoreRuntime::RunCore1Loop() noexcept
{
    m_core1Running.store(true, std::memory_order_release);
    while (!m_core1StopRequested.load(std::memory_order_acquire))
    {
        const auto res = RunCore1Iteration();
        if (!res.has_value())
        {
            foundation::PlatformSyncHooks::cpu_pause();
        }
    }
    m_core1Running.store(false, std::memory_order_release);
}

DualCoreRuntimeStats DualCoreRuntime::Stats() const noexcept
{
    foundation::ScopedInterruptLock guard(const_cast<foundation::InterruptSafeSpinLock&>(m_lock));
    return m_stats;
}

void DualCoreRuntime::Reset() noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    m_core1Running.store(false, std::memory_order_release);
    m_core1StopRequested.store(false, std::memory_order_release);
    __atomic_store_n(&m_core1ParkRequested, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&m_core1ParkedAck, 0U, __ATOMIC_RELEASE);
    m_stats = DualCoreRuntimeStats{};
}

} // namespace gbx::kernel::process
