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
#if defined(__XTENSA__)
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#endif

namespace gbx::system_image
{
namespace
{

namespace xt = gbx::kernel::architecture::isa::xtensa;
constexpr std::uint32_t kFlashParkMaxSpins = 24000000U;

} // namespace

foundation::Status
TDeckKernelRuntime::PlacePsramKernelServices(SystemPsramWorkspace* workspace) noexcept
{
    if (workspace == nullptr)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    static_assert(sizeof(kernel::messaging::PubSubBroker) +
                          sizeof(kernel::messaging::RpcChannelBroker) + 64U <=
                      SystemPsramWorkspace::kReservedMarginBytes,
                  "IPC brokers exceed reservedMargin PSRAM slot");
    static_assert(sizeof(kernel::memory::ArenaManager) + 64U <=
                      SystemPsramWorkspace::kLoaderSnapshotBytes,
                  "ArenaManager exceeds loaderSnapshotScratch PSRAM slot");
    auto* marginPtr = workspace->reservedMargin.data();
    m_pubSub = new (marginPtr) kernel::messaging::PubSubBroker();
    const std::size_t rpcOff =
        (sizeof(kernel::messaging::PubSubBroker) + 31U) & ~static_cast<std::size_t>(31U);
    m_rpc = new (marginPtr + rpcOff) kernel::messaging::RpcChannelBroker();
    m_arenaManager = new (workspace->loaderSnapshotScratch.data()) kernel::memory::ArenaManager();
    m_psramPool = new (m_psramPoolStorage.data()) kernel::memory::PsramPoolManager(*m_arenaManager);
    return foundation::Status::ok();
}

foundation::Status
TDeckKernelRuntime::InitializePsramPool(const KernelRuntimeConfig& config) noexcept
{
#if defined(__XTENSA__)
    // NEVER call InitializeHardwareWindow() — 0x3C800000..0x3C8FFFFF is SystemPsramWorkspace.
    (void)config;
    auto* appBase = reinterpret_cast<std::uint8_t*>(kAppPsramBase);
    const std::size_t appBytes = kAppPsramBytes;
#else
    std::uint8_t* appBase = config.psramAppBaseOverride;
    const std::size_t appBytes = config.psramAppBytesOverride;
    if (appBase == nullptr || appBytes == 0U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
#endif
    const auto st = m_psramPool->Initialize(appBase, appBytes);
    m_psramPoolReady = st.is_ok();
    return st;
}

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
#if defined(__XTENSA__)
    bootloader::TextBuffer<64> msg{"[OS] WDT core="};
    msg.AppendUint(stalledCoreId);
    msg.Append(" ms=");
    msg.AppendUint(stallMs);
    bootloader::esp32s3::HardwareBringup::Instance().LogLine(msg.View());
    for (;;)
    {
        __asm__ volatile("waiti 15");
    }
#endif
}

void TDeckKernelRuntime::ServiceCore1RadioYield(std::uint64_t nowMs) noexcept
{
#if defined(__XTENSA__)
    m_dualCore.ServicePendingFlashPark();
    if (m_core1LastWorkMs == 0ULL || (nowMs - m_core1LastWorkMs) >= 20ULL)
    {
        m_core1LastWorkMs = nowMs;
        (void)m_dualCore.RunCore1Iteration();
        PumpCore1(nowMs);
    }
    if (m_core1LastFeedMs == 0ULL || (nowMs - m_core1LastFeedMs) >= 100ULL)
    {
        m_core1LastFeedMs = nowMs;
        (void)FeedCore1Watchdog(nowMs);
    }
#else
    (void)nowMs;
#endif
}

foundation::Status TDeckKernelRuntime::HookParkCore1ForFlash(void* ctx) noexcept
{
    auto* self = static_cast<TDeckKernelRuntime*>(ctx);
    // Single-threaded host tests lack a physical Core 1 thread to acknowledge parking.
#if defined(__XTENSA__)
    if (self->m_parkFault.load(std::memory_order_acquire))
        return foundation::StatusCode::HardwareFault;
    if (!self->m_dualCore.IsCore1Running())
    {
        return foundation::Status::ok();
    }
    if (self->m_flashParkDepth > 0U)
    {
        ++self->m_flashParkDepth;
        return foundation::Status::ok();
    }
    const foundation::Status st = self->m_dualCore.ParkCore1ForFlashOp(kFlashParkMaxSpins);
    if (st.is_ok())
    {
        self->m_flashParkDepth = 1U;
    }
    return st;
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
    if (self->m_flashParkDepth == 0U)
    {
        return;
    }
    --self->m_flashParkDepth;
    if (self->m_flashParkDepth == 0U && self->m_dualCore.IsCore1Running())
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
#if defined(__XTENSA__)
    bootloader::TextBuffer<128> msg{"[OS] EXC core="};
    msg.AppendUint(coreId);
    msg.Append(" pc=");
    msg.AppendHex(static_cast<bootloader::u32>(frame.pc), false, true, 8);
    msg.Append(" cause=");
    msg.AppendHex(frame.exccause, false, true, 2);
    msg.Append(" vaddr=");
    msg.AppendHex(static_cast<bootloader::u32>(frame.excvaddr), false, true, 8);
    msg.Append(" a0=");
    msg.AppendHex(static_cast<bootloader::u32>(frame.a[0]), false, true, 8);
    msg.Append(" sp=");
    msg.AppendHex(static_cast<bootloader::u32>(frame.a[1]), false, true, 8);
    bootloader::esp32s3::HardwareBringup::Instance().LogLine(msg.View());
    for (;;)
    {
        __asm__ volatile("waiti 15");
    }
#endif
}

} // namespace gbx::system_image

#if defined(__XTENSA__)
extern "C" void GbxWifiDiagLog(const char* msg) noexcept
{
    if (msg != nullptr)
    {
        gbx::bootloader::esp32s3::HardwareBringup::Instance().LogLine(msg);
    }
}

extern "C" void GbxWifiDiagLogRc(const char* tag, int rc) noexcept
{
    gbx::bootloader::TextBuffer<96> msg{};
    msg.Append(tag != nullptr ? tag : "[WiFi] rc=");
    msg.AppendHex(static_cast<gbx::bootloader::u32>(rc), false, true, 8);
    gbx::bootloader::esp32s3::HardwareBringup::Instance().LogLine(msg.View());
}
#endif
