/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   LiveDaemonSupervisor.cpp
 *
 * Dependency-wave daemon startup, IPC heartbeat monitoring, and backoff restarts.
 */
#include "gbx/Environment/InitSupervisor/LiveDaemonSupervisor.hpp"

namespace gbx::environment::init_supervisor
{

LiveDaemonSupervisor::LiveDaemonSupervisor(const DaemonIpcCallbacks& callbacks,
                                           BackoffScheduleConfig backoff) noexcept
    : m_callbacks(callbacks)
    , m_loop(backoff)
{
}

void LiveDaemonSupervisor::AttachIpcCallbacks(const DaemonIpcCallbacks& callbacks) noexcept
{
    m_callbacks = callbacks;
}

foundation::Status LiveDaemonSupervisor::RegisterDaemon(const ServiceUnitDescriptor& descriptor,
                                                        std::string_view binaryPath) noexcept
{
    if (binaryPath.empty() || binaryPath.front() != '/')
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (const foundation::Status st = m_loop.RegisterUnit(descriptor); !st.is_ok())
    {
        return st;
    }
    if (m_pathCount < m_binaryPaths.size())
    {
        (void)m_binaryPaths[m_pathCount].assign(binaryPath);
        ++m_pathCount;
    }
    return foundation::Status::ok();
}

foundation::Status LiveDaemonSupervisor::AddDependency(std::string_view unitName,
                                                       std::string_view dependencyName) noexcept
{
    return m_loop.AddDependency(unitName, dependencyName);
}

std::string_view LiveDaemonSupervisor::BinaryPathForIndex(std::size_t index) const noexcept
{
    return (index < m_pathCount) ? m_binaryPaths[index].view() : std::string_view{};
}

foundation::Expected<std::size_t> LiveDaemonSupervisor::BootAll(std::uint64_t nowMs) noexcept
{
    std::array<std::uint16_t, InitSupervisorLoop::kMaxUnits> order{};
    auto planned = m_loop.PlanBootOrder(order);
    if (!planned.has_value())
    {
        return planned;
    }

    std::size_t booted = 0U;
    std::array<std::uint16_t, InitSupervisorLoop::kMaxUnits> ready{};
    for (std::size_t wave = 0U; wave < planned.value(); ++wave)
    {
        const auto due = m_loop.PollDueStarts(nowMs, ready);
        if (!due.has_value() || due.value() == 0U)
        {
            break;
        }
        for (std::size_t i = 0U; i < due.value(); ++i)
        {
            const std::uint16_t unitIdx = ready[i];
            const ServiceUnitRuntime* unit = m_loop.UnitAt(unitIdx);
            if (unit == nullptr)
            {
                continue;
            }
            foundation::Status startSt = foundation::Status::ok();
            if (m_callbacks.startDaemon != nullptr)
            {
                startSt = m_callbacks.startDaemon(m_callbacks.context, unit->descriptor.name.view(),
                                                  BinaryPathForIndex(unitIdx));
            }
            if (startSt.is_ok())
            {
                (void)m_loop.MarkRunning(unit->descriptor.name.view(), nowMs);
                ++booted;
            }
            else
            {
                (void)m_loop.RecordExit(unit->descriptor.name.view(), startSt.raw(), nowMs);
            }
        }
    }
    return booted;
}

SupervisorTickReport LiveDaemonSupervisor::Tick(std::uint64_t nowMs) noexcept
{
    SupervisorTickReport report{};
    if (m_callbacks.pollHeartbeat != nullptr)
    {
        const std::size_t count = m_loop.Counters().totalUnits;
        for (std::size_t i = 0U; i < count; ++i)
        {
            const ServiceUnitRuntime* unit = m_loop.UnitAt(i);
            if (unit == nullptr || unit->state != SupervisedState::Running)
            {
                continue;
            }
            if (!m_callbacks.pollHeartbeat(m_callbacks.context, unit->descriptor.name.view()))
            {
                (void)m_loop.RecordExit(unit->descriptor.name.view(), -1, nowMs);
                ++report.unhealthyCount;
            }
        }
    }

    std::array<std::uint16_t, InitSupervisorLoop::kMaxUnits> ready{};
    const std::size_t maxWaves = m_loop.Counters().totalUnits;
    for (std::size_t wave = 0U; wave < maxWaves; ++wave)
    {
        const auto due = m_loop.PollDueStarts(nowMs, ready);
        if (!due.has_value() || due.value() == 0U)
        {
            break;
        }
        for (std::size_t i = 0U; i < due.value(); ++i)
        {
            const std::uint16_t unitIdx = ready[i];
            const ServiceUnitRuntime* unit = m_loop.UnitAt(unitIdx);
            if (unit == nullptr)
            {
                continue;
            }
            const bool isRestart = (unit->totalStarts > 1U);
            foundation::Status startSt = foundation::Status::ok();
            if (m_callbacks.startDaemon != nullptr)
            {
                startSt = m_callbacks.startDaemon(m_callbacks.context, unit->descriptor.name.view(),
                                                  BinaryPathForIndex(unitIdx));
            }
            if (startSt.is_ok())
            {
                (void)m_loop.MarkRunning(unit->descriptor.name.view(), nowMs);
                if (isRestart)
                {
                    ++report.restartedCount;
                }
                else
                {
                    ++report.startedCount;
                }
            }
            else
            {
                (void)m_loop.RecordExit(unit->descriptor.name.view(), startSt.raw(), nowMs);
            }
        }
    }
    report.runningCount = m_loop.Counters().runningUnits;
    return report;
}

foundation::Status LiveDaemonSupervisor::ReportDaemonExit(std::string_view unitName,
                                                          std::int32_t exitCode,
                                                          std::uint64_t nowMs) noexcept
{
    return m_loop.RecordExit(unitName, exitCode, nowMs);
}

foundation::Status LiveDaemonSupervisor::StopAll() noexcept
{
    const std::size_t count = m_loop.Counters().totalUnits;
    for (std::size_t i = count; i > 0U; --i)
    {
        const ServiceUnitRuntime* unit = m_loop.UnitAt(i - 1U);
        if (unit != nullptr && unit->state == SupervisedState::Running &&
            m_callbacks.stopDaemon != nullptr)
        {
            (void)m_callbacks.stopDaemon(m_callbacks.context, unit->descriptor.name.view());
        }
    }
    return foundation::Status::ok();
}

const InitSupervisorLoop& LiveDaemonSupervisor::Loop() const noexcept
{
    return m_loop;
}

SupervisorCounters LiveDaemonSupervisor::Counters() const noexcept
{
    return m_loop.Counters();
}

} // namespace gbx::environment::init_supervisor
