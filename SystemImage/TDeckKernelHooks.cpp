/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckKernelHooks.cpp
 *
 * Static hardware callback trampolines bridging `TDeckKernelRuntime` to
 * ESP32-S3 SYSTIMER compare alarms, FROM_CPU IPIs, TIMG0/TIMG1 watchdogs,
 * IRAM Core 1 parking loops, and Xtensa LX7 panic exception reporting.
 */

#include "TDeckKernelRuntime.hpp"
#include <new>

#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaExceptionHandler.hpp"

namespace gbx::system_image
{
namespace
{

namespace xt = gbx::kernel::architecture::isa::xtensa;
constexpr std::uint32_t kFlashParkMaxSpins = 200000U;

} // namespace

foundation::Status TDeckKernelRuntime::BindIpc() noexcept
{
    const kernel::messaging::IpcWait wait{&m_dualCore, &HookGetNowNs, this};
    m_pubSub->BindWait(wait);
    m_rpc->BindWait(wait);
    m_ipc = new (m_ipcStorage.data()) kernel::messaging::IpcDispatcher(
        *m_pubSub, *m_rpc, [](std::uint8_t core, std::uint32_t, void* ctx) noexcept
        { (void)static_cast<TDeckKernelRuntime*>(ctx)->DualCore().SendRescheduleIpi(core); }, this);
    kernel::messaging::CallerIdentity owner{};
    owner.processId = 1U;
    owner.securityDomainId = GBX_SECURITY_DOMAIN_SYSTEM;
    owner.capabilities.struct_size = sizeof(GbxCapabilityProfile);
    owner.capabilities.mask = GBX_CAP_IPC_ENDPOINT_BIND | GBX_CAP_IPC_ENDPOINT_CONNECT;
    owner.capabilities.rule_count = 1U;
    owner.capabilities.rules[0] = GbxCapabilityRule{
        GBX_SCOPE_IPC_ENDPOINT_NAME,
        static_cast<std::uint8_t>(GBX_CAP_SCOPE_ACCESS_BIND | GBX_CAP_SCOPE_ACCESS_CONNECT), 3U,
        "sys"};
    return m_ipc->RegisterCoreTopics(owner);
}

void TDeckKernelRuntime::ConfigureRuntimeHooks() noexcept
{
    m_dualCore.SetHooks({&HookGetNowNs, &HookProgramTimerCompare, &HookClearTimerIrq, &HookRaiseIpi,
                         &HookAckIpi, &HookParkLoop, nullptr, this});
    m_watchdog.SetHooks({&HookWdtConfigure, &HookWdtFeed, &HookWdtDisable, &HookWdtPanic, this});
}

std::uint64_t TDeckKernelRuntime::HookGetNowNs(void* ctx) noexcept
{
    return static_cast<TDeckKernelRuntime*>(ctx)->m_socRuntime.ReadSystimerNanoseconds();
}

void TDeckKernelRuntime::HookProgramTimerCompare(std::uint8_t coreId, std::uint64_t deadlineNs,
                                                 void* ctx) noexcept
{
    (void)static_cast<TDeckKernelRuntime*>(ctx)->m_socRuntime.ProgramSystimerCompare(coreId,
                                                                                     deadlineNs);
}

void TDeckKernelRuntime::HookClearTimerIrq(std::uint8_t coreId, void* ctx) noexcept
{
    static_cast<TDeckKernelRuntime*>(ctx)->m_socRuntime.ClearSystimerInterrupt(coreId);
}

void TDeckKernelRuntime::HookRaiseIpi(std::uint8_t ipiChannel, void* ctx) noexcept
{
    (void)static_cast<TDeckKernelRuntime*>(ctx)->m_socRuntime.RaiseIpi(ipiChannel);
}

void TDeckKernelRuntime::HookAckIpi(std::uint8_t ipiChannel, void* ctx) noexcept
{
    (void)static_cast<TDeckKernelRuntime*>(ctx)->m_socRuntime.AcknowledgeIpi(ipiChannel);
}

void TDeckKernelRuntime::HookParkLoop(volatile std::uint32_t* parkFlag,
                                      volatile std::uint32_t* ackFlag, void*) noexcept
{
    xt::gbx_xtensa_park_core_loop(parkFlag, ackFlag);
}

void TDeckKernelRuntime::HookWdtConfigure(std::uint8_t coreId, std::uint32_t timeoutMs,
                                          void* ctx) noexcept
{
    (void)static_cast<TDeckKernelRuntime*>(ctx)->m_socRuntime.ConfigureTimerWatchdog(coreId,
                                                                                     timeoutMs);
}

void TDeckKernelRuntime::HookWdtFeed(std::uint8_t coreId, void* ctx) noexcept
{
    (void)static_cast<TDeckKernelRuntime*>(ctx)->m_socRuntime.FeedTimerWatchdog(coreId);
}

void TDeckKernelRuntime::HookWdtDisable(std::uint8_t coreId, void* ctx) noexcept
{
    (void)static_cast<TDeckKernelRuntime*>(ctx)->m_socRuntime.DisableTimerWatchdog(coreId);
}

void TDeckKernelRuntime::HookWdtPanic(std::uint8_t stalledCoreId, std::uint64_t stallMs,
                                      void* ctx) noexcept
{
    auto* self = static_cast<TDeckKernelRuntime*>(ctx);
    GbxCrashMinidump dump{};
    dump.struct_size = sizeof(GbxCrashMinidump);
    dump.magic = GBX_CRASH_MINIDUMP_MAGIC;
    dump.reason = GBX_FAULT_WATCHDOG_TIMEOUT;
    dump.core_id = stalledCoreId;
    dump.timestamp_ns = stallMs * 1000000ULL;
    if (!self->m_minidump
             .RecordWorld0Panic(dump, static_cast<std::uint32_t>(stallMs),
                                static_cast<std::uint32_t>(GBX_FAULT_WATCHDOG_TIMEOUT),
                                stalledCoreId)
             .has_value())
    {
        // Avoid additional I/O in a fault handler. Inhibit health confirmation on failure.
        __atomic_store_n(&self->m_panicStorageFailed, true, __ATOMIC_RELEASE);
    }
}

foundation::Status TDeckKernelRuntime::HookParkCore1ForFlash(void* ctx) noexcept
{
    auto* self = static_cast<TDeckKernelRuntime*>(ctx);
    // Single-threaded host tests lack a physical Core 1 thread to acknowledge parking.
#if defined(__XTENSA__)
    if (self->m_parkFault.load(std::memory_order_acquire))
        return foundation::StatusCode::HardwareFault;
    return self->m_dualCore.IsCore1Running()
               ? self->m_dualCore.ParkCore1ForFlashOp(kFlashParkMaxSpins)
               : foundation::Status::ok();
#else
    (void)self;
    (void)kFlashParkMaxSpins;
    return foundation::Status::ok();
#endif
}

void TDeckKernelRuntime::HookResumeCore1AfterFlash(void* ctx) noexcept
{
    auto* self = static_cast<TDeckKernelRuntime*>(ctx);
#if defined(__XTENSA__)
    if (self->m_dualCore.IsCore1Running())
    {
        self->m_dualCore.ResumeCore1AfterFlashOp();
        if (!self->m_dualCore.WaitForResume(kFlashParkMaxSpins))
            self->m_parkFault.store(true, std::memory_order_release);
    }
#else
    (void)self;
#endif
}

void TDeckKernelRuntime::OnXtensaException(const GbxXtensaIsaRegisters& frame,
                                           GbxFaultReason reason, std::uint8_t coreId,
                                           void* ctx) noexcept
{
    auto* self = static_cast<TDeckKernelRuntime*>(ctx);
    GbxCrashMinidump dump{};
    dump.struct_size = sizeof(GbxCrashMinidump);
    dump.magic = GBX_CRASH_MINIDUMP_MAGIC;
    dump.reason = reason;
    dump.core_id = coreId;
    dump.instruction_pointer = frame.pc;
    dump.stack_pointer = frame.a[1];
    dump.fault_address = frame.excvaddr;
    if (!self->m_minidump
             .RecordWorld0Panic(dump, frame.exccause, static_cast<std::uint32_t>(reason), coreId)
             .has_value())
    {
        // Avoid additional I/O in a fault handler. Inhibit health confirmation on failure.
        __atomic_store_n(&self->m_panicStorageFailed, true, __ATOMIC_RELEASE);
    }
}

} // namespace gbx::system_image
