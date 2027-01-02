/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Architecture ISA (World0)
 * Module: GbxKernelArchitecture
 * File:   XtensaExceptionHandler.cpp
 *
 * IRAM-resident Xtensa LX7 exception/IRQ dispatch implementation plus portable
 * host fallback stubs for ASan/UBSan verification without target silicon.
 */

#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaExceptionHandler.hpp"

#include <atomic>
#include <cstdint>

namespace gbx::kernel::architecture::isa::xtensa
{

namespace
{

#if defined(__XTENSA__)
#define GBX_XTENSA_IRAM_FN __attribute__((section(".iram0.text"), noinline))
#else
#define GBX_XTENSA_IRAM_FN
#endif

XtensaExceptionHandler g_activeExceptionHandler{};

} // namespace

XtensaExceptionHandler& XtensaExceptionHandler::Active() noexcept
{
    return g_activeExceptionHandler;
}

GbxFaultReason XtensaExceptionHandler::ClassifyExceptionCause(std::uint32_t exccause) noexcept
{
    switch (exccause)
    {
    case GBX_XTENSA_EXCCAUSE_ILLEGAL_INSTRUCTION:
    case GBX_XTENSA_EXCCAUSE_PRIVILEGED_INSTRUCTION:
        return GBX_FAULT_ILLEGAL_INSTRUCTION;
    case GBX_XTENSA_EXCCAUSE_INSTRUCTION_FETCH_ERROR:
    case GBX_XTENSA_EXCCAUSE_LOAD_STORE_ERROR:
    case GBX_XTENSA_EXCCAUSE_INSTR_PIF_DATA_ERROR:
    case GBX_XTENSA_EXCCAUSE_LOAD_STORE_PIF_DATA_ERROR:
    case GBX_XTENSA_EXCCAUSE_INSTR_PIF_ADDR_ERROR:
    case GBX_XTENSA_EXCCAUSE_LOAD_STORE_PIF_ADDR_ERROR:
        return GBX_FAULT_BUS_OR_ACCESS_ERROR;
    case GBX_XTENSA_EXCCAUSE_LOAD_STORE_ALIGNMENT:
        return GBX_FAULT_UNALIGNED_ACCESS;
    case GBX_XTENSA_EXCCAUSE_INTEGER_DIVIDE_BY_ZERO:
        return GBX_FAULT_ARITHMETIC_ERROR;
    case GBX_XTENSA_EXCCAUSE_INST_TLB_MISS:
    case GBX_XTENSA_EXCCAUSE_INST_FETCH_PROHIBITED:
    case GBX_XTENSA_EXCCAUSE_LOAD_STORE_TLB_MISS:
    case GBX_XTENSA_EXCCAUSE_LOAD_PROHIBITED:
    case GBX_XTENSA_EXCCAUSE_STORE_PROHIBITED:
        return GBX_FAULT_MEMORY_PROTECTION_VIOLATION;
    case GBX_XTENSA_EXCCAUSE_ALLOCA_WINDOW_CHECK:
        return GBX_FAULT_STACK_OVERFLOW;
    default:
        return GBX_FAULT_UNKNOWN;
    }
}

bool XtensaExceptionHandler::IsCoprocessorDisabledCause(std::uint32_t exccause,
                                                        std::uint8_t& outCoprocessorId) noexcept
{
    if (exccause >= GBX_XTENSA_EXCCAUSE_COPROCESSOR_0_DISABLED &&
        exccause <= GBX_XTENSA_EXCCAUSE_COPROCESSOR_3_DISABLED)
    {
        outCoprocessorId =
            static_cast<std::uint8_t>(exccause - GBX_XTENSA_EXCCAUSE_COPROCESSOR_0_DISABLED);
        return true;
    }
    return false;
}

bool XtensaExceptionHandler::VerifyStackCanary(const XtensaCpuFrame& frame) noexcept
{
    return frame.stack_canary_value == kExpectedStackCanary;
}

foundation::Status XtensaExceptionHandler::InstallVectorTable(std::uint32_t vecbaseAddress) noexcept
{
    std::uint32_t target = vecbaseAddress;
    if (target == 0U)
    {
#if defined(__XTENSA__)
        target =
            static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&gbx_xtensa_vector_table));
#else
        target = 0x40378400U;
#endif
    }
    if ((target & (kVecbaseAlignmentBytes - 1U)) != 0U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
#if defined(__XTENSA__)
    gbx_xtensa_write_vecbase(target);
#endif
    m_installedVecbase = target;
    return foundation::Status::ok();
}

foundation::Status XtensaExceptionHandler::RegisterInterruptHandler(std::uint8_t cpuIntLine,
                                                                    XtensaInterruptHandler handler,
                                                                    void* context,
                                                                    std::uint8_t core) noexcept
{
    if (core >= kMaxCores || cpuIntLine >= kCpuInterruptCount || handler == nullptr)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (m_irqSlots[core][cpuIntLine].handler)
        return foundation::StatusCode::AlreadyExists;
    m_irqSlots[core][cpuIntLine] = XtensaIrqSlot{handler, context};
    return foundation::Status::ok();
}

foundation::Status XtensaExceptionHandler::SetInterruptLevelMask(std::uint32_t level,
                                                                 std::uint32_t mask) noexcept
{
    if (level < 1U || level > 5U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    gbx_xtensa_level_masks[level] = mask;
    return foundation::Status::ok();
}

foundation::Status XtensaExceptionHandler::UnregisterInterruptHandler(std::uint8_t cpuIntLine,
                                                                      std::uint8_t core) noexcept
{
    if (core >= kMaxCores || cpuIntLine >= kCpuInterruptCount)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_irqSlots[core][cpuIntLine] = XtensaIrqSlot{};
    return foundation::Status::ok();
}

void XtensaExceptionHandler::RegisterExceptionCallback(XtensaExceptionCallback callback,
                                                       void* context) noexcept
{
    m_exceptionCallback = callback;
    m_exceptionContext = context;
}

GBX_XTENSA_IRAM_FN void XtensaExceptionHandler::DispatchException(GbxXtensaIsaRegisters& frame,
                                                                  std::uint8_t coreId) noexcept
{
    const std::uint8_t safeCore = (coreId < kMaxCores) ? coreId : 0U;
    ++m_exceptionCount[safeCore];
    const GbxFaultReason reason = ClassifyExceptionCause(frame.exccause);
    m_lastFault[safeCore] = reason;
    if (m_exceptionCallback != nullptr)
    {
        m_exceptionCallback(frame, reason, safeCore, m_exceptionContext);
    }
}

GBX_XTENSA_IRAM_FN void XtensaExceptionHandler::DispatchInterruptMask(std::uint32_t pendingMask,
                                                                      std::uint8_t coreId) noexcept
{
    const std::uint8_t safeCore = (coreId < kMaxCores) ? coreId : 0U;
    ++m_irqNesting[safeCore];
    std::uint32_t mask = pendingMask;
    while (mask != 0U)
    {
        const auto line = static_cast<std::uint8_t>(__builtin_ctz(mask));
        mask &= (mask - 1U);
        ++m_isrCount[safeCore];
        const XtensaIrqSlot slot = m_irqSlots[safeCore][line];
        if (slot.handler != nullptr)
        {
            slot.handler(line, slot.context);
        }
    }
    --m_irqNesting[safeCore];
}

GBX_XTENSA_IRAM_FN void
XtensaExceptionHandler::DispatchHighLevelInterrupt(std::uint32_t level, std::uint32_t pendingMask,
                                                   std::uint8_t coreId) noexcept
{
    m_lastHighLevel = level;
    DispatchInterruptMask(pendingMask, coreId);
}

std::uint64_t XtensaExceptionHandler::IsrDispatchCount(std::uint8_t coreId) const noexcept
{
    return (coreId < kMaxCores) ? m_isrCount[coreId] : 0U;
}

std::uint64_t XtensaExceptionHandler::ExceptionCount(std::uint8_t coreId) const noexcept
{
    return (coreId < kMaxCores) ? m_exceptionCount[coreId] : 0U;
}

std::uint32_t XtensaExceptionHandler::IrqNestingDepth(std::uint8_t coreId) const noexcept
{
    return (coreId < kMaxCores) ? m_irqNesting[coreId] : 0U;
}

GbxFaultReason XtensaExceptionHandler::LastFaultReason(std::uint8_t coreId) const noexcept
{
    return (coreId < kMaxCores) ? m_lastFault[coreId] : GBX_FAULT_UNKNOWN;
}

void XtensaExceptionHandler::Reset() noexcept
{
    m_irqSlots = {};
    SetIrqReturn(nullptr, nullptr);
    m_exceptionCallback = nullptr;
    m_exceptionContext = nullptr;
    m_installedVecbase = 0U;
    m_lastHighLevel = 0U;
    m_isrCount.fill(0U);
    m_exceptionCount.fill(0U);
    m_irqNesting.fill(0U);
    m_lastFault.fill(GBX_FAULT_UNKNOWN);
}

#if !defined(__XTENSA__)
extern "C"
{
    volatile std::uint32_t gbx_xtensa_level_masks[6] = {
        0U, 0x000637FFU, 0x00380000U, 0x28C08800U, 0x53000000U, 0x84010000U,
    };
}
extern "C" void gbx_xtensa_vector_table(void) noexcept {}

extern "C" void gbx_xtensa_context_switch(void) noexcept
{
    g_activeExceptionHandler.DispatchInterruptMask(1U << 7U, 0U);
}
extern "C" void gbx_xtensa_task_entry(void) noexcept {}
extern "C" void gbx_xtensa_spill_windows(void) noexcept {}

extern "C" std::uint32_t gbx_xtensa_read_vecbase(void) noexcept
{
    return g_activeExceptionHandler.InstalledVecbase();
}

extern "C" void gbx_xtensa_write_vecbase(std::uint32_t vecbase) noexcept
{
    (void)vecbase;
}

extern "C" std::uint32_t gbx_xtensa_disable_irqs(void) noexcept
{
    return 0U;
}

extern "C" void gbx_xtensa_restore_irqs(std::uint32_t savedPs) noexcept
{
    (void)savedPs;
}

extern "C" std::uint32_t gbx_xtensa_core_id(void) noexcept
{
    return 0U;
}

extern "C" void gbx_xtensa_park_core_loop(volatile std::uint32_t* parkFlag,
                                          volatile std::uint32_t* ackFlag) noexcept
{
    if (ackFlag != nullptr)
    {
        *ackFlag = 1U;
    }
    if (parkFlag != nullptr)
    {
        while (*parkFlag != 0U)
        {
            std::atomic_signal_fence(std::memory_order_seq_cst);
        }
    }
    if (ackFlag != nullptr)
    {
        *ackFlag = 0U;
    }
}
#endif

extern "C"
{
    std::uintptr_t gbx_xtensa_isr_top[2]{};
    GBX_XTENSA_IRAM_FN GbxXtensaIsaRegisters*
    gbx_xtensa_irq_return(GbxXtensaIsaRegisters* frame) noexcept
    {
        return g_activeExceptionHandler.SelectFrame(
            frame, static_cast<std::uint8_t>(gbx_xtensa_core_id()));
    }
}
extern "C" GBX_XTENSA_IRAM_FN void
gbx_xtensa_dispatch_exception(GbxXtensaIsaRegisters* frame) noexcept
{
    if (frame != nullptr)
    {
        g_activeExceptionHandler.DispatchException(*frame,
                                                   static_cast<std::uint8_t>(gbx_xtensa_core_id()));
    }
}

extern "C" GBX_XTENSA_IRAM_FN void gbx_xtensa_dispatch_level1_irq(std::uint32_t cpuIntMask) noexcept
{
    g_activeExceptionHandler.DispatchInterruptMask(cpuIntMask,
                                                   static_cast<std::uint8_t>(gbx_xtensa_core_id()));
}

extern "C" GBX_XTENSA_IRAM_FN void
gbx_xtensa_dispatch_high_level_irq(std::uint32_t level, std::uint32_t cpuIntMask) noexcept
{
    g_activeExceptionHandler.DispatchHighLevelInterrupt(
        level, cpuIntMask, static_cast<std::uint8_t>(gbx_xtensa_core_id()));
}

} // namespace gbx::kernel::architecture::isa::xtensa
