/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   InitSupervisorLoop.cpp
 *
 * Implementation of Kahn topological boot planning, backoff scheduling,
 * and crash-loop quarantine for InitSupervisorLoop. Zero heap allocation.
 */
#include "gbx/Environment/InitSupervisor/InitSupervisorLoop.hpp"

#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::environment::init_supervisor
{

foundation::Status BackoffScheduleConfig::Validate() const noexcept
{
    if (initialBackoffMs == 0ULL || maxBackoffMs < initialBackoffMs || healthyResetMs == 0ULL ||
        maxConsecutiveRestarts == 0U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
}

std::uint64_t BackoffScheduleConfig::ComputeDelayMs(std::uint16_t attemptIndex) const noexcept
{
    const std::uint16_t shift = (attemptIndex < 16U) ? attemptIndex : 16U;
    const std::uint64_t factor = 1ULL << shift;
    // Guard against uint64_t overflow before multiplying initialBackoffMs * factor.
    if (initialBackoffMs == 0ULL || initialBackoffMs > (maxBackoffMs / factor))
    {
        return maxBackoffMs;
    }
    return initialBackoffMs * factor;
}

InitSupervisorLoop::InitSupervisorLoop(BackoffScheduleConfig config) noexcept
    : m_config(config)
{
}

foundation::Status
InitSupervisorLoop::RegisterUnit(const ServiceUnitDescriptor& descriptor) noexcept
{
    const std::string_view trimmed = foundation::AsciiText::TrimWhitespace(descriptor.name.view());
    if (trimmed.empty() || trimmed.size() != descriptor.name.size())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (descriptor.dependencyCount > ServiceUnitDescriptor::kMaxDependencies)
    {
        return foundation::StatusCode::OutOfRange;
    }
    if (IndexOf(trimmed) != kMaxUnits)
    {
        return foundation::StatusCode::AlreadyExists;
    }
    if (m_unitCount >= kMaxUnits)
    {
        return foundation::StatusCode::QuotaExceeded;
    }

    ServiceUnitRuntime& slot = m_units[m_unitCount++];
    slot = ServiceUnitRuntime{};
    slot.descriptor = descriptor;
    slot.state = SupervisedState::Pending;
    return foundation::Status::ok();
}

foundation::Status InitSupervisorLoop::AddDependency(std::string_view unitName,
                                                     std::string_view dependencyName) noexcept
{
    const std::size_t unitIdx = IndexOf(unitName);
    const std::size_t depIdx = IndexOf(dependencyName);
    if (unitIdx == kMaxUnits || depIdx == kMaxUnits)
    {
        return foundation::StatusCode::NotFound;
    }
    if (unitIdx == depIdx)
    {
        return foundation::StatusCode::InvalidArgument;
    }

    ServiceUnitDescriptor& desc = m_units[unitIdx].descriptor;
    for (std::uint8_t i = 0U; i < desc.dependencyCount; ++i)
    {
        if (desc.dependencies[i].view() == dependencyName)
        {
            return foundation::Status::ok();
        }
    }
    if (desc.dependencyCount >= ServiceUnitDescriptor::kMaxDependencies)
    {
        return foundation::StatusCode::QuotaExceeded;
    }
    if (!desc.dependencies[desc.dependencyCount].assign(dependencyName))
    {
        return foundation::StatusCode::PathTooLong;
    }
    desc.dependencyCount = static_cast<std::uint8_t>(desc.dependencyCount + 1U);
    return foundation::Status::ok();
}

foundation::Expected<std::size_t>
InitSupervisorLoop::PlanBootOrder(std::span<std::uint16_t> outIndices) const noexcept
{
    if (outIndices.size() < m_unitCount)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }

    std::array<std::uint8_t, kMaxUnits> inDegree{};
    std::array<bool, kMaxUnits> emitted{};
    for (std::size_t i = 0U; i < m_unitCount; ++i)
    {
        const ServiceUnitDescriptor& desc = m_units[i].descriptor;
        for (std::uint8_t d = 0U; d < desc.dependencyCount; ++d)
        {
            const std::size_t depIdx = IndexOf(desc.dependencies[d].view());
            if (depIdx == kMaxUnits)
            {
                return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
            }
            inDegree[i] = static_cast<std::uint8_t>(inDegree[i] + 1U);
        }
    }

    std::size_t emittedCount = 0U;
    while (emittedCount < m_unitCount)
    {
        std::size_t picked = kMaxUnits;
        for (std::size_t i = 0U; i < m_unitCount; ++i)
        {
            if (!emitted[i] && inDegree[i] == 0U)
            {
                picked = i;
                break;
            }
        }
        if (picked == kMaxUnits)
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::DeadlockDetected});
        }

        emitted[picked] = true;
        outIndices[emittedCount++] = static_cast<std::uint16_t>(picked);
        const std::string_view pickedName = m_units[picked].descriptor.name.view();
        for (std::size_t i = 0U; i < m_unitCount; ++i)
        {
            const ServiceUnitDescriptor& desc = m_units[i].descriptor;
            for (std::uint8_t d = 0U; !emitted[i] && d < desc.dependencyCount; ++d)
            {
                if (desc.dependencies[d].view() == pickedName && inDegree[i] > 0U)
                {
                    inDegree[i] = static_cast<std::uint8_t>(inDegree[i] - 1U);
                }
            }
        }
    }
    return emittedCount;
}

foundation::Expected<std::size_t>
InitSupervisorLoop::PollDueStarts(std::uint64_t nowMs,
                                  std::span<std::uint16_t> outReadyIndices) noexcept
{
    std::size_t started = 0U;
    for (std::size_t i = 0U; i < m_unitCount && started < outReadyIndices.size(); ++i)
    {
        ServiceUnitRuntime& unit = m_units[i];
        const bool pendingAuto =
            (unit.state == SupervisedState::Pending) && unit.descriptor.autoStart;
        const bool backoffDue =
            (unit.state == SupervisedState::Backoff) && (nowMs >= unit.nextRestartAtMs);
        if ((pendingAuto || backoffDue) && DependenciesSatisfied(i))
        {
            unit.state = SupervisedState::Starting;
            unit.lastStartMs = nowMs;
            unit.totalStarts += 1U;
            outReadyIndices[started++] = static_cast<std::uint16_t>(i);
        }
    }
    return started;
}

foundation::Status InitSupervisorLoop::MarkRunning(std::string_view unitName,
                                                   std::uint64_t nowMs) noexcept
{
    const std::size_t idx = IndexOf(unitName);
    if (idx == kMaxUnits)
    {
        return foundation::StatusCode::NotFound;
    }
    ServiceUnitRuntime& unit = m_units[idx];
    if (unit.state == SupervisedState::Quarantined)
    {
        return foundation::StatusCode::InvalidState;
    }
    unit.state = SupervisedState::Running;
    unit.lastStartMs = nowMs;
    return foundation::Status::ok();
}

foundation::Status InitSupervisorLoop::RecordExit(std::string_view unitName, std::int32_t exitCode,
                                                  std::uint64_t nowMs) noexcept
{
    const std::size_t idx = IndexOf(unitName);
    if (idx == kMaxUnits)
    {
        return foundation::StatusCode::NotFound;
    }

    ServiceUnitRuntime& unit = m_units[idx];
    unit.lastExitCode = exitCode;
    if (exitCode == 0 && unit.descriptor.criticality == UnitCriticality::OnDemand)
    {
        unit.state = SupervisedState::Stopped;
        unit.consecutiveRestarts = 0U;
        unit.nextRestartAtMs = 0ULL;
        return foundation::Status::ok();
    }
    if (unit.descriptor.criticality == UnitCriticality::Essential)
    {
        unit.state = SupervisedState::Quarantined;
        unit.nextRestartAtMs = 0ULL;
        return foundation::StatusCode::ProcessFaulted;
    }

    // Reset crash counter after sustained healthy uptime.
    if (nowMs >= unit.lastStartMs && (nowMs - unit.lastStartMs) >= m_config.healthyResetMs)
    {
        unit.consecutiveRestarts = 0U;
    }
    if (unit.consecutiveRestarts >= m_config.maxConsecutiveRestarts)
    {
        unit.state = SupervisedState::Quarantined;
        unit.nextRestartAtMs = 0ULL;
        return foundation::StatusCode::WatchdogExpired;
    }

    const std::uint64_t delayMs = m_config.ComputeDelayMs(unit.consecutiveRestarts);
    unit.consecutiveRestarts = static_cast<std::uint16_t>(unit.consecutiveRestarts + 1U);
    unit.state = SupervisedState::Backoff;
    unit.nextRestartAtMs = (nowMs > (UINT64_MAX - delayMs)) ? UINT64_MAX : (nowMs + delayMs);
    return foundation::Status::ok();
}

foundation::Status InitSupervisorLoop::ClearQuarantine(std::string_view unitName) noexcept
{
    const std::size_t idx = IndexOf(unitName);
    if (idx == kMaxUnits)
    {
        return foundation::StatusCode::NotFound;
    }
    ServiceUnitRuntime& unit = m_units[idx];
    if (unit.state != SupervisedState::Quarantined)
    {
        return foundation::StatusCode::InvalidState;
    }
    unit.consecutiveRestarts = 0U;
    unit.nextRestartAtMs = 0ULL;
    unit.state = SupervisedState::Pending;
    return foundation::Status::ok();
}

const ServiceUnitRuntime* InitSupervisorLoop::FindUnit(std::string_view unitName) const noexcept
{
    const std::size_t idx = IndexOf(unitName);
    return (idx == kMaxUnits) ? nullptr : &m_units[idx];
}

const ServiceUnitRuntime* InitSupervisorLoop::UnitAt(std::size_t index) const noexcept
{
    return (index < m_unitCount) ? &m_units[index] : nullptr;
}

SupervisorCounters InitSupervisorLoop::Counters() const noexcept
{
    SupervisorCounters counters{};
    counters.totalUnits = static_cast<std::uint16_t>(m_unitCount);
    for (std::size_t i = 0U; i < m_unitCount; ++i)
    {
        switch (m_units[i].state)
        {
        case SupervisedState::Starting:
        case SupervisedState::Running:
            counters.runningUnits = static_cast<std::uint16_t>(counters.runningUnits + 1U);
            break;
        case SupervisedState::Backoff:
            counters.backoffUnits = static_cast<std::uint16_t>(counters.backoffUnits + 1U);
            break;
        case SupervisedState::Quarantined:
            counters.quarantinedUnits = static_cast<std::uint16_t>(counters.quarantinedUnits + 1U);
            break;
        case SupervisedState::Pending:
        case SupervisedState::Stopped:
            break;
        }
    }
    return counters;
}

std::size_t InitSupervisorLoop::IndexOf(std::string_view unitName) const noexcept
{
    for (std::size_t i = 0U; i < m_unitCount; ++i)
    {
        if (m_units[i].descriptor.name.view() == unitName)
        {
            return i;
        }
    }
    return kMaxUnits;
}

bool InitSupervisorLoop::DependenciesSatisfied(std::size_t unitIndex) const noexcept
{
    const ServiceUnitDescriptor& desc = m_units[unitIndex].descriptor;
    for (std::uint8_t d = 0U; d < desc.dependencyCount; ++d)
    {
        const std::size_t depIdx = IndexOf(desc.dependencies[d].view());
        if (depIdx == kMaxUnits || m_units[depIdx].state != SupervisedState::Running)
        {
            return false;
        }
    }
    return true;
}

} // namespace gbx::environment::init_supervisor
