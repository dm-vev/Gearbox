/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Core (World0)
 * Module: GbxKernelCore
 * File:   DualCoreWatchdog.hpp
 *
 * Portable dual-core watchdog supervisor managing per-core hardware timer
 * watchdogs (e.g., TIMG0 on Core 0 and TIMG1 on Core 1) alongside software
 * heartbeat deadlines so a stalled core triggers a deterministic panic hook.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Hardware-independent: timer ops injected via `WatchdogHardwareHooks`.
 *
 * Concurrency:
 *   - Each core updates its own heartbeat slot; `CheckHealth()` runs on Core 0.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Status.hpp"

namespace gbx::kernel::core
{

using WatchdogConfigureFn = void (*)(std::uint8_t coreId, std::uint32_t timeoutMs,
                                     void* context) noexcept;
using WatchdogFeedFn = void (*)(std::uint8_t coreId, void* context) noexcept;
using WatchdogDisableFn = void (*)(std::uint8_t coreId, void* context) noexcept;
using WatchdogPanicFn = void (*)(std::uint8_t stalledCoreId, std::uint64_t stallMs,
                                 void* context) noexcept;

struct WatchdogHardwareHooks
{
    WatchdogConfigureFn configureTimerWdt{nullptr}; // Core 0 -> TIMG0, Core 1 -> TIMG1
    WatchdogFeedFn feedTimerWdt{nullptr};
    WatchdogDisableFn disableTimerWdt{nullptr};
    WatchdogPanicFn triggerPanic{nullptr};
    void* context{nullptr};
};

// Dual-core hardware watchdog supervisor managing Core 0 (TIMG0) and Core 1 (TIMG1) WDTs
// alongside software heartbeat deadlines so a hung core always triggers a deterministic panic.
class DualCoreWatchdog
{
public:
    static constexpr std::size_t kCoreCount = 2U;
    static constexpr std::uint32_t kDefaultTimeoutMs = 5000U;

    explicit DualCoreWatchdog(const WatchdogHardwareHooks& hooks = {}) noexcept;

    void SetHooks(const WatchdogHardwareHooks& hooks) noexcept { m_hooks = hooks; }

    [[nodiscard]] foundation::Status ArmCore(std::uint8_t coreId, std::uint32_t timeoutMs,
                                             std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status DisarmCore(std::uint8_t coreId) noexcept;
    [[nodiscard]] foundation::Status HeartbeatCore(std::uint8_t coreId,
                                                   std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status CheckHealth(std::uint64_t nowMs) noexcept;

    [[nodiscard]] bool IsCoreArmed(std::uint8_t coreId) const noexcept;
    [[nodiscard]] std::uint64_t LastHeartbeatMs(std::uint8_t coreId) const noexcept;
    [[nodiscard]] std::uint8_t LastTrippedCore() const noexcept { return m_lastTrippedCore; }
    [[nodiscard]] std::uint32_t TripCount() const noexcept { return m_tripCount; }
    void Reset() noexcept;
    void RebaseAfterSleep(std::uint64_t nowMs) noexcept;
    [[nodiscard]] std::uint32_t TimeoutMs(std::uint8_t core) const noexcept
    {
        return IsCoreArmed(core) ? m_cores[core].timeoutMs : 0U;
    }

private:
    struct CoreWatchdogState
    {
        bool armed{false};
        bool tripped{false};
        std::uint32_t timeoutMs{kDefaultTimeoutMs};
        std::uint64_t lastHeartbeatMs{0U};
    };

    WatchdogHardwareHooks m_hooks{};
    std::array<CoreWatchdogState, kCoreCount> m_cores{};
    std::uint8_t m_lastTrippedCore{0xFFU};
    std::uint32_t m_tripCount{0U};
};

} // namespace gbx::kernel::core
