/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Architecture ISA (World0)
 * Module: GbxKernelArchitecture
 * File:   XtensaExceptionHandler.hpp
 *
 * Pure Xtensa LX7 exception vector installer, fault cause classifier, stack
 * canary verifier, and per-core interrupt dispatch table.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Contains zero SoC-specific headers (reusable across Xtensa LX7 MCUs).
 *   - Dispatch hot paths execute from internal IRAM on target hardware.
 *
 * Concurrency:
 *   - Interrupt handlers execute with local nesting tracked per CPU core.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/Core/CrashReport.h"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaIsaBackend.hpp"

namespace gbx::kernel::architecture::isa::xtensa
{

extern "C"
{
    extern volatile std::uint32_t gbx_xtensa_level_masks[6];
    void gbx_xtensa_vector_table(void) noexcept;
    void gbx_xtensa_context_switch(void) noexcept;
    void gbx_xtensa_task_entry(void) noexcept;
    extern std::uintptr_t gbx_xtensa_isr_top[2];
    void gbx_xtensa_spill_windows(void) noexcept;
    std::uint32_t gbx_xtensa_read_vecbase(void) noexcept;
    void gbx_xtensa_write_vecbase(std::uint32_t vecbase) noexcept;
    std::uint32_t gbx_xtensa_disable_irqs(void) noexcept;
    void gbx_xtensa_restore_irqs(std::uint32_t savedPs) noexcept;
    std::uint32_t gbx_xtensa_core_id(void) noexcept;
    void gbx_xtensa_park_core_loop(volatile std::uint32_t* parkFlag,
                                   volatile std::uint32_t* ackFlag) noexcept;

    void gbx_xtensa_dispatch_exception(GbxXtensaIsaRegisters* frame) noexcept;
    void gbx_xtensa_dispatch_level1_irq(std::uint32_t cpuIntMask) noexcept;
    void gbx_xtensa_dispatch_high_level_irq(std::uint32_t level, std::uint32_t cpuIntMask) noexcept;
}

using XtensaInterruptHandler = void (*)(std::uint8_t cpuIntLine, void* context) noexcept;
using XtensaExceptionCallback = void (*)(const GbxXtensaIsaRegisters& frame, GbxFaultReason reason,
                                         std::uint8_t coreId, void* context) noexcept;

struct XtensaIrqSlot
{
    XtensaInterruptHandler handler{nullptr};
    void* context{nullptr};
};

// Pure Xtensa LX7 exception vector installer, fault classifier, and per-core IRQ dispatcher.
// All hot-path dispatch routines execute from .iram0.text on ESP32-S3 targets.
using IrqReturnFn = GbxXtensaIsaRegisters* (*)(GbxXtensaIsaRegisters*, std::uint8_t,
                                               void*) noexcept;
class XtensaExceptionHandler
{
public:
    static constexpr std::size_t kMaxCores = 2U;
    static constexpr std::size_t kCpuInterruptCount = 32U;
    static constexpr std::uint32_t kVecbaseAlignmentBytes = 1024U;
    static constexpr std::uint32_t kExpectedStackCanary = 0x5A3C96E1U;

    XtensaExceptionHandler() noexcept = default;

    [[nodiscard]] static XtensaExceptionHandler& Active() noexcept;
    [[nodiscard]] static GbxFaultReason ClassifyExceptionCause(std::uint32_t exccause) noexcept;
    [[nodiscard]] static bool IsCoprocessorDisabledCause(std::uint32_t exccause,
                                                         std::uint8_t& outCoprocessorId) noexcept;
    [[nodiscard]] static bool VerifyStackCanary(const XtensaCpuFrame& frame) noexcept;

    [[nodiscard]] foundation::Status InstallVectorTable(std::uint32_t vecbaseAddress = 0U) noexcept;

    [[nodiscard]] foundation::Status RegisterInterruptHandler(std::uint8_t cpuIntLine,
                                                              XtensaInterruptHandler handler,
                                                              void* context,
                                                              std::uint8_t core = 0U) noexcept;
    [[nodiscard]] foundation::Status SetInterruptLevelMask(std::uint32_t level,
                                                           std::uint32_t mask) noexcept;
    [[nodiscard]] foundation::Status UnregisterInterruptHandler(std::uint8_t cpuIntLine,
                                                                std::uint8_t core = 0U) noexcept;

    void SetIrqReturn(IrqReturnFn fn, void* context) noexcept
    {
        m_returnFn = fn;
        m_returnCtx = context;
    }
    GbxXtensaIsaRegisters* SelectFrame(GbxXtensaIsaRegisters* frame, std::uint8_t core) noexcept
    {
        return m_returnFn && core < kMaxCores && m_irqNesting[core] == 0U
                   ? m_returnFn(frame, core, m_returnCtx)
                   : frame;
    }
    void RegisterExceptionCallback(XtensaExceptionCallback callback, void* context) noexcept;

    void DispatchException(GbxXtensaIsaRegisters& frame, std::uint8_t coreId) noexcept;
    void DispatchInterruptMask(std::uint32_t pendingMask, std::uint8_t coreId) noexcept;
    void DispatchHighLevelInterrupt(std::uint32_t level, std::uint32_t pendingMask,
                                    std::uint8_t coreId) noexcept;

    [[nodiscard]] std::uint32_t InstalledVecbase() const noexcept { return m_installedVecbase; }
    [[nodiscard]] std::uint64_t IsrDispatchCount(std::uint8_t coreId) const noexcept;
    [[nodiscard]] std::uint64_t ExceptionCount(std::uint8_t coreId) const noexcept;
    [[nodiscard]] std::uint32_t IrqNestingDepth(std::uint8_t coreId) const noexcept;
    [[nodiscard]] std::uint32_t LastHighLevelSeen() const noexcept { return m_lastHighLevel; }
    [[nodiscard]] GbxFaultReason LastFaultReason(std::uint8_t coreId) const noexcept;

    void Reset() noexcept;

private:
    IrqReturnFn m_returnFn{};
    void* m_returnCtx{};
    std::array<std::array<XtensaIrqSlot, kCpuInterruptCount>, kMaxCores> m_irqSlots{};
    XtensaExceptionCallback m_exceptionCallback{nullptr};
    void* m_exceptionContext{nullptr};
    std::uint32_t m_installedVecbase{0U};
    std::uint32_t m_lastHighLevel{0U};
    std::array<std::uint64_t, kMaxCores> m_isrCount{};
    std::array<std::uint64_t, kMaxCores> m_exceptionCount{};
    std::array<std::uint32_t, kMaxCores> m_irqNesting{};
    std::array<GbxFaultReason, kMaxCores> m_lastFault{};
};

} // namespace gbx::kernel::architecture::isa::xtensa
