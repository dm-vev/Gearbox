/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Process Management (World0)
 * Module: GbxKernelProcess
 * File:   DualCoreRuntime.hpp
 *
 * Portable dual-core runtime bridging `DualCoreScheduler` to per-core hardware
 * timer compare IRQs, cross-core IPIs, internal-DRAM stack budgets, Core 1
 * execution loops, and IRAM-safe Core 1 parking for Flash cache suspension.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Hardware-independent: zero ISA or SoC header dependencies.
 *   - Stack budget matches the 40 KiB internal DRAM envelope.
 *
 * Concurrency:
 *   - Shared scheduler and stats guarded by `InterruptSafeSpinLock`; parking
 *     handshake uses acquire/release atomics.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/ProcessManagement/DualCoreScheduler.hpp"

namespace gbx::kernel::process
{

// Internal DRAM stack budget per board memo (#12):
// Core 0 (16 KiB) + Core 1 (8 KiB) + Core 0 ISR (8 KiB) + Core 1 ISR (8 KiB) = 40 KiB.
inline constexpr std::size_t kCore0KernelStackBytes = 16U * 1024U;
inline constexpr std::size_t kCore1KernelStackBytes = 8U * 1024U;
inline constexpr std::size_t kCore0IsrStackBytes = 8U * 1024U;
inline constexpr std::size_t kCore1IsrStackBytes = 8U * 1024U;
inline constexpr std::size_t kTotalInternalStackBudgetBytes =
    kCore0KernelStackBytes + kCore1KernelStackBytes + kCore0IsrStackBytes + kCore1IsrStackBytes;
static_assert(kTotalInternalStackBudgetBytes == 40U * 1024U);

inline constexpr std::uint8_t kIpiChannelRescheduleCore0 = 0U;
inline constexpr std::uint8_t kIpiChannelRescheduleCore1 = 1U;
inline constexpr std::uint8_t kIpiChannelFlashParkCore1 = 2U;

struct DualCoreStackLayout
{
    std::uintptr_t core0StackBase{0U};
    std::size_t core0StackBytes{kCore0KernelStackBytes};
    std::uintptr_t core1StackBase{0U};
    std::size_t core1StackBytes{kCore1KernelStackBytes};
    std::uintptr_t core0IsrStackBase{0U};
    std::size_t core0IsrStackBytes{kCore0IsrStackBytes};
    std::uintptr_t core1IsrStackBase{0U};
    std::size_t core1IsrStackBytes{kCore1IsrStackBytes};

    [[nodiscard]] constexpr std::size_t TotalBytes() const noexcept
    {
        return core0StackBytes + core1StackBytes + core0IsrStackBytes + core1IsrStackBytes;
    }
};

// Optional explicit internal-DRAM backing pool so lightweight host tests avoid 40 KiB BSS overhead.
struct alignas(16) DualCoreStackPool
{
    alignas(16) std::array<std::uint8_t, kCore0KernelStackBytes> core0Stack{};
    alignas(16) std::array<std::uint8_t, kCore1KernelStackBytes> core1Stack{};
    alignas(16) std::array<std::uint8_t, kCore0IsrStackBytes> core0IsrStack{};
    alignas(16) std::array<std::uint8_t, kCore1IsrStackBytes> core1IsrStack{};

    [[nodiscard]] DualCoreStackLayout Layout() const noexcept
    {
        return DualCoreStackLayout{
            reinterpret_cast<std::uintptr_t>(core0Stack.data()),    core0Stack.size(),
            reinterpret_cast<std::uintptr_t>(core1Stack.data()),    core1Stack.size(),
            reinterpret_cast<std::uintptr_t>(core0IsrStack.data()), core0IsrStack.size(),
            reinterpret_cast<std::uintptr_t>(core1IsrStack.data()), core1IsrStack.size(),
        };
    }
};

using TimerCompareProgramFn = void (*)(std::uint8_t coreId, std::uint64_t deadlineNs,
                                       void* context) noexcept;
using TimerIrqClearFn = void (*)(std::uint8_t coreId, void* context) noexcept;
using CrossCoreIpiFn = void (*)(std::uint8_t ipiChannel, void* context) noexcept;
using CoreParkLoopFn = void (*)(volatile std::uint32_t* parkFlag, volatile std::uint32_t* ackFlag,
                                void* context) noexcept;
using CoreTaskStepFn = void (*)(std::uint16_t taskId, foundation::MonotonicTime now,
                                void* context) noexcept;
using NowNanosecondsFn = std::uint64_t (*)(void* context) noexcept;

struct DualCoreHardwareHooks
{
    NowNanosecondsFn getNowNs{nullptr};
    TimerCompareProgramFn programTimerCompare{nullptr};
    TimerIrqClearFn clearTimerIrq{nullptr};
    CrossCoreIpiFn raiseIpi{nullptr};
    CrossCoreIpiFn ackIpi{nullptr};
    CoreParkLoopFn enterParkLoop{nullptr};
    CoreTaskStepFn stepTask{nullptr};
    void* context{nullptr};
};

struct DualCoreRuntimeStats
{
    std::uint64_t timerIrqCountCore0{0U};
    std::uint64_t timerIrqCountCore1{0U};
    std::uint64_t ipiSentCount{0U};
    std::uint64_t ipiHandledCount{0U};
    std::uint64_t core1LoopIterations{0U};
    std::uint64_t flashParkOperations{0U};
};

// Coordinates DualCoreScheduler with per-core SYSTIMER compare IRQs, cross-core IPIs,
// Core 1 runtime execution, and IRAM-safe Core 1 parking during internal Flash writes.
class DualCoreRuntime
{
public:
    DualCoreRuntime(DualCoreScheduler& scheduler, const DualCoreHardwareHooks& hooks = {}) noexcept;

    void SetHooks(const DualCoreHardwareHooks& hooks) noexcept { m_hooks = hooks; }
    void SetStackLayout(const DualCoreStackLayout& layout) noexcept { m_stackLayout = layout; }

    [[nodiscard]] foundation::Status Initialize() noexcept;
    [[nodiscard]] foundation::Status HandleTimerCompareIrq(std::uint8_t coreId) noexcept;
    [[nodiscard]] foundation::Status SendRescheduleIpi(std::uint8_t targetCore) noexcept;
    [[nodiscard]] foundation::Status ServiceIpi(std::uint8_t ipiChannel) noexcept;

    [[nodiscard]] foundation::Status ParkCore1ForFlashOp(std::uint32_t maxSpinIterations) noexcept;
    void ResumeCore1AfterFlashOp() noexcept;

    [[nodiscard]] foundation::Status StartCore1Runtime() noexcept;
    void RequestCore1Stop() noexcept;
    [[nodiscard]] bool StopRequested() const noexcept
    {
        return m_core1StopRequested.load(std::memory_order_acquire);
    }
    void FinishCore1() noexcept { m_core1Running.store(false, std::memory_order_release); }
    [[nodiscard]] foundation::Expected<std::uint16_t> StartTask(std::uint8_t core,
                                                                std::uint8_t priority) noexcept;
    [[nodiscard]] foundation::Status EndTask(std::uint16_t id) noexcept;
    [[nodiscard]] foundation::Status DelayCurrent(std::uint8_t core, std::uint32_t ticks) noexcept;
    [[nodiscard]] foundation::Status Wait(std::uint8_t core, std::uint32_t key,
                                          GbxThreadState reason,
                                          foundation::Deadline deadline) noexcept;
    [[nodiscard]] std::uint8_t Signal(std::uint32_t key) noexcept;
    [[nodiscard]] std::uint16_t CurrentTask(std::uint8_t core) noexcept;
    [[nodiscard]] std::uint32_t SleepBudgetMs(std::uint32_t requested) noexcept;
    [[nodiscard]] bool ArmIdle(std::uint8_t core, std::uint32_t budget) noexcept;
    [[nodiscard]] bool WaitForResume(std::uint32_t maxSpins) const noexcept;
    [[nodiscard]] foundation::Expected<std::uint16_t> RunCore1Iteration() noexcept;
    void RunCore1Loop() noexcept;

    [[nodiscard]] bool IsCore1Running() const noexcept
    {
        return m_core1Running.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool IsCore1Parked() const noexcept
    {
        return __atomic_load_n(&m_core1ParkedAck, __ATOMIC_ACQUIRE) != 0U;
    }
    [[nodiscard]] bool IsFlashParkRequested() const noexcept
    {
        return __atomic_load_n(&m_core1ParkRequested, __ATOMIC_ACQUIRE) != 0U;
    }
    void ServicePendingFlashPark() noexcept;
    [[nodiscard]] const DualCoreStackLayout& StackLayout() const noexcept { return m_stackLayout; }
    [[nodiscard]] DualCoreRuntimeStats Stats() const noexcept;

    void Reset() noexcept;

private:
    [[nodiscard]] foundation::MonotonicTime CurrentTime() const noexcept;
    void AdvanceLocked(std::uint8_t core, foundation::MonotonicTime now) noexcept;
    void ProgramNextCompareLocked(std::uint8_t coreId, foundation::MonotonicTime now) noexcept;

    DualCoreScheduler& m_scheduler;
    DualCoreHardwareHooks m_hooks{};
    DualCoreStackLayout m_stackLayout{};
    foundation::InterruptSafeSpinLock m_lock{};
    std::atomic<bool> m_core1Running{false};
    std::atomic<bool> m_core1StopRequested{false};
    alignas(4) volatile std::uint32_t m_core1ParkRequested{0U};
    alignas(4) volatile std::uint32_t m_core1ParkedAck{0U};
    DualCoreRuntimeStats m_stats{};
};

} // namespace gbx::kernel::process
