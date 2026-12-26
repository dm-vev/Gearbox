/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   LiveDaemonSupervisor.hpp
 *
 * Live boot supervisor executing dependency-ordered daemon startup, IPC
 * heartbeat checks, and exponential-backoff crash recovery.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Environment/InitSupervisor/InitSupervisorLoop.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::init_supervisor
{

// Injectable IPC control callbacks bridging InitSupervisorLoop to live World1 daemons.
struct DaemonIpcCallbacks
{
    void* context{nullptr};
    foundation::Status (*startDaemon)(void* ctx, std::string_view serviceName,
                                      std::string_view binaryPath) noexcept {nullptr};
    foundation::Status (*stopDaemon)(void* ctx, std::string_view serviceName) noexcept {nullptr};
    bool (*pollHeartbeat)(void* ctx, std::string_view serviceName) noexcept {nullptr};
};

struct SupervisorTickReport
{
    std::uint16_t startedCount{0U};
    std::uint16_t restartedCount{0U};
    std::uint16_t unhealthyCount{0U};
    std::uint16_t runningCount{0U};
};

// Live boot supervisor coordinating dependency-ordered daemon startup, IPC heartbeat
// monitoring, and exponential-backoff crash recovery atop InitSupervisorLoop.
class LiveDaemonSupervisor
{
public:
    explicit LiveDaemonSupervisor(const DaemonIpcCallbacks& callbacks = DaemonIpcCallbacks{},
                                  BackoffScheduleConfig backoff = BackoffScheduleConfig{}) noexcept;

    void AttachIpcCallbacks(const DaemonIpcCallbacks& callbacks) noexcept;

    [[nodiscard]] foundation::Status RegisterDaemon(const ServiceUnitDescriptor& descriptor,
                                                    std::string_view binaryPath) noexcept;
    [[nodiscard]] foundation::Status AddDependency(std::string_view unitName,
                                                   std::string_view dependencyName) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t> BootAll(std::uint64_t nowMs) noexcept;
    [[nodiscard]] SupervisorTickReport Tick(std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status ReportDaemonExit(std::string_view unitName,
                                                      std::int32_t exitCode,
                                                      std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status StopAll() noexcept;

    [[nodiscard]] const InitSupervisorLoop& Loop() const noexcept;
    [[nodiscard]] SupervisorCounters Counters() const noexcept;

private:
    [[nodiscard]] std::string_view BinaryPathForIndex(std::size_t index) const noexcept;

    DaemonIpcCallbacks m_callbacks{};
    InitSupervisorLoop m_loop;
    std::array<foundation::StaticString<64U>, InitSupervisorLoop::kMaxUnits> m_binaryPaths{};
    std::size_t m_pathCount{0U};
};

} // namespace gbx::environment::init_supervisor
