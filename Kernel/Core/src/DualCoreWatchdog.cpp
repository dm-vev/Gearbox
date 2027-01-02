/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Core (World0)
 * Module: GbxKernelCore
 * File:   DualCoreWatchdog.cpp
 *
 * Implementation of dual-core watchdog arming, disarming, heartbeat feeding,
 * and stall-timeout escalation.
 */

#include "gbx/Kernel/Core/DualCoreWatchdog.hpp"

namespace gbx::kernel::core
{

DualCoreWatchdog::DualCoreWatchdog(const WatchdogHardwareHooks& hooks) noexcept
    : m_hooks(hooks)
{
}

foundation::Status DualCoreWatchdog::ArmCore(std::uint8_t coreId, std::uint32_t timeoutMs,
                                             std::uint64_t nowMs) noexcept
{
    if (coreId >= kCoreCount || timeoutMs == 0U || timeoutMs > UINT32_MAX / 2U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_cores[coreId] = CoreWatchdogState{true, false, timeoutMs, nowMs};
    if (m_hooks.configureTimerWdt != nullptr)
    {
        m_hooks.configureTimerWdt(coreId, timeoutMs, m_hooks.context);
    }
    return foundation::Status::ok();
}

foundation::Status DualCoreWatchdog::DisarmCore(std::uint8_t coreId) noexcept
{
    if (coreId >= kCoreCount)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_cores[coreId].armed = false;
    if (m_hooks.disableTimerWdt != nullptr)
    {
        m_hooks.disableTimerWdt(coreId, m_hooks.context);
    }
    return foundation::Status::ok();
}

foundation::Status DualCoreWatchdog::HeartbeatCore(std::uint8_t coreId,
                                                   std::uint64_t nowMs) noexcept
{
    if (coreId >= kCoreCount)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (!m_cores[coreId].armed)
    {
        return foundation::StatusCode::InvalidState;
    }
    const auto& state = m_cores[coreId];
    if (nowMs < state.lastHeartbeatMs)
        return foundation::StatusCode::InvalidArgument;
    if (state.tripped || nowMs - state.lastHeartbeatMs >= state.timeoutMs)
        return CheckHealth(nowMs);
    m_cores[coreId].lastHeartbeatMs = nowMs;
    if (m_hooks.feedTimerWdt != nullptr)
    {
        m_hooks.feedTimerWdt(coreId, m_hooks.context);
    }
    return foundation::Status::ok();
}

foundation::Status DualCoreWatchdog::CheckHealth(std::uint64_t nowMs) noexcept
{
    bool expired = false;
    for (std::uint8_t coreId = 0U; coreId < kCoreCount; ++coreId)
    {
        CoreWatchdogState& state = m_cores[coreId];
        if (!state.armed)
            continue;
        // A sample taken earlier on the other CPU cannot undo a latched trip.
        if (state.tripped)
        {
            expired = true;
            continue;
        }
        if (nowMs < state.lastHeartbeatMs)
        {
            continue;
        }
        const std::uint64_t elapsedMs = nowMs - state.lastHeartbeatMs;
        if (elapsedMs >= state.timeoutMs)
        {
            expired = true;
            state.tripped = true;
            m_lastTrippedCore = coreId;
            ++m_tripCount;
            if (m_hooks.triggerPanic != nullptr)
            {
                m_hooks.triggerPanic(coreId, elapsedMs, m_hooks.context);
            }
        }
    }
    return expired ? foundation::Status{foundation::StatusCode::TimedOut}
                   : foundation::Status::ok();
}

bool DualCoreWatchdog::IsCoreArmed(std::uint8_t coreId) const noexcept
{
    return (coreId < kCoreCount) ? m_cores[coreId].armed : false;
}

std::uint64_t DualCoreWatchdog::LastHeartbeatMs(std::uint8_t coreId) const noexcept
{
    return (coreId < kCoreCount) ? m_cores[coreId].lastHeartbeatMs : 0U;
}

void DualCoreWatchdog::RebaseAfterSleep(std::uint64_t nowMs) noexcept
{
    for (std::uint8_t i = 0; i < kCoreCount; ++i)
    {
        auto& state = m_cores[i];
        if (!state.armed || state.tripped)
            continue;
        if (m_hooks.configureTimerWdt)
            m_hooks.configureTimerWdt(i, state.timeoutMs, m_hooks.context);
        state.lastHeartbeatMs = nowMs;
    }
}

void DualCoreWatchdog::Reset() noexcept
{
    for (std::uint8_t i = 0; i < kCoreCount; ++i)
        if (IsCoreArmed(i))
            (void)DisarmCore(i);
    m_cores.fill(CoreWatchdogState{});
    m_lastTrippedCore = 0xFFU;
    m_tripCount = 0U;
}

} // namespace gbx::kernel::core
