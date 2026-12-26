/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   InitSupervisorLoop.hpp
 *
 * Ordered service boot DAG supervisor interface with Kahn topological sort,
 * exponential restart backoff, and crash-loop quarantine. Zero-heap fixed table.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::init_supervisor
{

/// Current lifecycle phase of a supervised daemon unit.
enum class SupervisedState : std::uint8_t
{
    Pending = 0U,
    Starting = 1U,
    Running = 2U,
    Backoff = 3U,
    Quarantined = 4U,
    Stopped = 5U,
};

/// Restart policy assigned to each supervised unit.
enum class UnitCriticality : std::uint8_t
{
    Essential = 0U,
    Restartable = 1U,
    OnDemand = 2U,
};

/// Exponential backoff and crash-loop quarantine thresholds.
struct BackoffScheduleConfig
{
    std::uint64_t initialBackoffMs{150ULL};
    std::uint64_t maxBackoffMs{30000ULL};
    std::uint64_t healthyResetMs{60000ULL};
    std::uint16_t maxConsecutiveRestarts{4U};

    /// Validates non-zero timing bounds and ordering invariants.
    [[nodiscard]] foundation::Status Validate() const noexcept;
    /// Returns capped exponential delay for the zero-based restart attempt.
    [[nodiscard]] std::uint64_t ComputeDelayMs(std::uint16_t attemptIndex) const noexcept;
};

/// Static registration metadata for a supervised service unit.
struct ServiceUnitDescriptor
{
    static constexpr std::size_t kMaxNameBytes = 31U;
    static constexpr std::size_t kMaxDependencies = 4U;

    foundation::StaticString<kMaxNameBytes> name{};
    std::array<foundation::StaticString<kMaxNameBytes>, kMaxDependencies> dependencies{};
    std::uint8_t dependencyCount{0U};
    UnitCriticality criticality{UnitCriticality::Restartable};
    bool autoStart{true};
};

/// Live supervisor state tracked for a single registered unit.
struct ServiceUnitRuntime
{
    ServiceUnitDescriptor descriptor{};
    SupervisedState state{SupervisedState::Pending};
    std::uint16_t consecutiveRestarts{0U};
    std::uint32_t totalStarts{0U};
    std::int32_t lastExitCode{0};
    std::uint64_t lastStartMs{0ULL};
    std::uint64_t nextRestartAtMs{0ULL};
};

/// Snapshot of aggregate unit counts grouped by lifecycle category.
struct SupervisorCounters
{
    std::uint16_t totalUnits{0U};
    std::uint16_t runningUnits{0U};
    std::uint16_t backoffUnits{0U};
    std::uint16_t quarantinedUnits{0U};
};

/// Ordered service boot DAG with exponential restart backoff and crash-loop quarantine.
class InitSupervisorLoop
{
public:
    static constexpr std::size_t kMaxUnits = 16U;

    explicit InitSupervisorLoop(BackoffScheduleConfig config = {}) noexcept;

    [[nodiscard]] foundation::Status RegisterUnit(const ServiceUnitDescriptor& descriptor) noexcept;
    [[nodiscard]] foundation::Status AddDependency(std::string_view unitName,
                                                   std::string_view dependencyName) noexcept;

    /// Computes topological boot order using Kahn's algorithm; rejects missing deps or cycles.
    [[nodiscard]] foundation::Expected<std::size_t>
    PlanBootOrder(std::span<std::uint16_t> outIndices) const noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    PollDueStarts(std::uint64_t nowMs, std::span<std::uint16_t> outReadyIndices) noexcept;

    [[nodiscard]] foundation::Status MarkRunning(std::string_view unitName,
                                                 std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status RecordExit(std::string_view unitName, std::int32_t exitCode,
                                                std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status ClearQuarantine(std::string_view unitName) noexcept;

    [[nodiscard]] const ServiceUnitRuntime* FindUnit(std::string_view unitName) const noexcept;
    [[nodiscard]] const ServiceUnitRuntime* UnitAt(std::size_t index) const noexcept;
    [[nodiscard]] std::size_t UnitCount() const noexcept { return m_unitCount; }
    [[nodiscard]] SupervisorCounters Counters() const noexcept;

private:
    [[nodiscard]] std::size_t IndexOf(std::string_view unitName) const noexcept;
    [[nodiscard]] bool DependenciesSatisfied(std::size_t unitIndex) const noexcept;

    BackoffScheduleConfig m_config{};
    std::array<ServiceUnitRuntime, kMaxUnits> m_units{};
    std::size_t m_unitCount{0U};
};

} // namespace gbx::environment::init_supervisor
