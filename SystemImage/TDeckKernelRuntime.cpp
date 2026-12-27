/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckKernelRuntime.cpp
 *
 * Core lifecycle implementation of the World0 dual-core kernel runtime:
 * `VECBASE` installation, interrupt matrix routing, PSRAM workspace placement
 * of non-DMA IPC brokers / `ArenaManager`, app pool anchoring at `0x3C900000`,
 * Core 1 trampoline launch, watchdog supervision, and World1 fault containment.
 */

#include "TDeckKernelRuntime.hpp"

#include <new>

#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaExceptionHandler.hpp"

extern "C"
{
    volatile std::uintptr_t g_core1BootStackTop = 0U;
}

#if !defined(__XTENSA__)
extern "C" void gbx_core1_boot_trampoline(void) noexcept
{
    Core1KernelMain();
}
#endif

extern "C" void Core1KernelMain(void) noexcept
{
    if (auto* rt = gbx::system_image::TDeckKernelRuntime::Active(); rt != nullptr)
    {
        rt->RunCore1Entry();
    }
}

namespace gbx::system_image
{
namespace
{

namespace bl_esp = gbx::bootloader::esp32s3;
namespace xt = gbx::kernel::architecture::isa::xtensa;

TDeckKernelRuntime* g_activeRuntime = nullptr;
constexpr std::uint32_t kCore0StackSentinelBase = 0x3FCD0000U;

} // namespace

kernel::process::DualCoreStackLayout KernelSecondaryStacks::Layout() const noexcept
{
    return {kCore0StackSentinelBase,
            kernel::process::kCore0KernelStackBytes,
            reinterpret_cast<std::uintptr_t>(m_core1Kernel.data()),
            m_core1Kernel.size(),
            reinterpret_cast<std::uintptr_t>(m_core0Isr.data()),
            m_core0Isr.size(),
            reinterpret_cast<std::uintptr_t>(m_core1Isr.data()),
            m_core1Isr.size()};
}

TDeckKernelRuntime::TDeckKernelRuntime() noexcept
    : m_dualCore(m_scheduler)
{
}

TDeckKernelRuntime::~TDeckKernelRuntime() noexcept
{
    if (m_rpc != nullptr)
    {
        m_rpc->~RpcChannelBroker();
    }
    if (m_pubSub != nullptr)
    {
        m_pubSub->~PubSubBroker();
    }
    if (m_psramPool != nullptr)
    {
        m_psramPool->~PsramPoolManager();
    }
    if (m_arenaManager != nullptr)
    {
        m_arenaManager->~ArenaManager();
    }
}

TDeckKernelRuntime* TDeckKernelRuntime::Active() noexcept
{
    return g_activeRuntime;
}

foundation::Status TDeckKernelRuntime::Boot(const KernelRuntimeConfig& config) noexcept
{
    g_activeRuntime = this;
    ConfigureRuntimeHooks();
    m_dualCore.SetStackLayout(m_stacks.Layout());

    // 1. Install Xtensa LX7 1024B-aligned VECBASE and exception callback.
    auto& exc = xt::XtensaExceptionHandler::Active();
    exc.RegisterExceptionCallback(OnXtensaException, this);
    const auto vecSt = exc.InstallVectorTable();
    m_vecbaseInstalled = vecSt.is_ok();
    if (!m_vecbaseInstalled)
    {
        return vecSt;
    }

    // 2. Route SYSTIMER0/1 and FROM_CPU cross-core IPIs via interrupt matrix.
    const auto routeSt = m_socRuntime.RouteKernelInterrupts();
    m_interruptsRouted = routeSt.is_ok();
    if (!m_interruptsRouted)
    {
        return routeSt;
    }
#if defined(__XTENSA__)
    // Clear PS.INTLEVEL so routed Wi-Fi Level-1 interrupts can fire on Core 0.
    std::uint32_t oldPs = 0U;
    asm volatile("rsil %0, 0" : "=r"(oldPs)::"memory");
    static_cast<void>(oldPs);
#endif

    // 3. Place non-DMA IPC brokers & ArenaManager inside PSRAM workspace.
    if (const auto placeSt = PlacePsramKernelServices(config.psramWorkspace); !placeSt.is_ok())
    {
        return placeSt;
    }

    // 4. Initialize app PSRAM pool STRICTLY at 0x3C900000 (7 MiB).
    if (const auto poolSt = InitializePsramPool(config); !poolSt.is_ok())
    {
        return poolSt;
    }

    // 5. Attach minidump hooks defaulting RTC_SLOW_MEM panic slot.
    AttachMinidumpHooks(config.minidumpHooks);

    // 6. Initialize dual-core scheduler runtime & publish 16B-aligned Core 1 stack top.
    if (const auto initSt = m_dualCore.Initialize(); !initSt.is_ok())
    {
        return initSt;
    }
    g_core1BootStackTop = (reinterpret_cast<std::uintptr_t>(m_stacks.m_core1Kernel.data()) +
                           m_stacks.m_core1Kernel.size()) &
                          ~static_cast<std::uintptr_t>(0xFU);

    // 7. Launch APP_CPU (Core 1) strictly via naked IRAM trampoline.
    if (config.launchHardwareCore1)
    {
        m_core1Booted = bl_esp::SocBringup::BootAppCpuCore1(&gbx_core1_boot_trampoline);
#if !defined(__XTENSA__)
        if (m_core1Booted)
        {
            if (const auto runSt = m_dualCore.StartCore1Runtime(); !runSt.is_ok())
            {
                return runSt;
            }
        }
#endif
    }

    // 8. Arm dual-core hardware watchdogs (Core 0 -> TIMG0, Core 1 -> TIMG1).
    const auto w0 = m_watchdog.ArmCore(0U, config.watchdogTimeoutMs, config.bootNowMs);
    const auto w1 = m_watchdog.ArmCore(1U, config.watchdogTimeoutMs, config.bootNowMs);
    m_watchdogsArmed = w0.is_ok() && w1.is_ok();
    m_booted = true;
    return m_watchdogsArmed ? foundation::Status::ok() : (w0.is_ok() ? w1 : w0);
}

void TDeckKernelRuntime::AttachMinidumpHooks(
    const kernel::core::MinidumpStorageHooks& hooks) noexcept
{
    kernel::core::MinidumpStorageHooks resolved = hooks;
    if (resolved.rtcSlowPanicSlot.empty())
    {
#if defined(__XTENSA__)
        resolved.rtcSlowPanicSlot = kernel::architecture::realizations::esp32s3::
            Esp32S3InterruptTimerRuntime::RtcSlowPanicSlot();
#else
        resolved.rtcSlowPanicSlot = std::span<std::uint8_t>{m_panicScratch};
#endif
    }
    m_minidump.SetHooks(resolved);
}

hardware::realizations::FlashCoreParkHooks TDeckKernelRuntime::MakeFlashCoreParkHooks() noexcept
{
    return {&TDeckKernelRuntime::HookParkCore1ForFlash,
            &TDeckKernelRuntime::HookResumeCore1AfterFlash, this};
}

foundation::Status TDeckKernelRuntime::FeedCore0Watchdog(std::uint64_t nowMs) noexcept
{
    const foundation::ScopedInterruptLock guard(m_wdtLock);
    return m_watchdog.HeartbeatCore(0U, nowMs);
}

foundation::Status TDeckKernelRuntime::FeedCore1Watchdog(std::uint64_t nowMs) noexcept
{
    const foundation::ScopedInterruptLock guard(m_wdtLock);
    return m_watchdog.HeartbeatCore(1U, nowMs);
}

foundation::Status TDeckKernelRuntime::CheckWatchdogs(std::uint64_t nowMs) noexcept
{
    const foundation::ScopedInterruptLock guard(m_wdtLock);
    return m_watchdog.CheckHealth(nowMs);
}

foundation::Expected<kernel::core::MinidumpWriteResult>
TDeckKernelRuntime::HandleWorld1Fault(const kernel::core::FaultRecord& fault,
                                      std::string_view processName,
                                      std::span<std::uint8_t> minidumpScratch) noexcept
{
    auto teardown = [this](GbxProcessId pid) noexcept
    { (void)m_psramPool->ReleaseProcessArena(pid, true); };
    const auto encoded =
        m_callGate.HandleWorld1Fault(fault, processName, minidumpScratch, teardown);
    if (!encoded.has_value())
    {
        return foundation::unexpected(encoded.error());
    }
    const auto decoded =
        kernel::core::WorldCallGate::DeserializeMinidump(minidumpScratch.first(encoded.value()));
    if (!decoded.has_value())
    {
        return foundation::unexpected(decoded.error());
    }
    return m_minidump.WriteWorld1FaultDump(decoded.value());
}

foundation::Expected<kernel::core::MinidumpWriteResult>
TDeckKernelRuntime::HarvestPendingPanic() noexcept
{
    return m_minidump.HarvestPendingKernelPanic();
}

void TDeckKernelRuntime::RunCore1Step(std::uint64_t nowMs) noexcept
{
    if (__atomic_load_n(&m_sleepParkFlag, __ATOMIC_ACQUIRE) != 0U)
    {
        return;
    }
    (void)m_dualCore.RunCore1Iteration();
    if (m_core1WorkFn != nullptr)
    {
        m_core1WorkFn(nowMs, m_core1WorkCtx);
    }
    (void)FeedCore1Watchdog(nowMs);
}

void TDeckKernelRuntime::RunCore1Entry() noexcept
{
    if (!m_dualCore.StartCore1Runtime().is_ok())
    {
        return;
    }
#if defined(__XTENSA__)
    // Clear PS.INTLEVEL so routed Wi-Fi Level-1 interrupts can fire on Core 1.
    std::uint32_t oldPs = 0U;
    asm volatile("rsil %0, 0" : "=r"(oldPs)::"memory");
    static_cast<void>(oldPs);
    while (m_dualCore.IsCore1Running())
    {
        ServiceCore1RadioYield(m_socRuntime.ReadSystimerNanoseconds() / 1000000ULL);
        if (auto entry = __atomic_exchange_n(&m_core1WifiTaskEntry, nullptr, __ATOMIC_ACQ_REL))
        {
            entry(m_core1WifiTaskArg);
            continue;
        }
        for (std::uint32_t p = 0U; p < 64U && !m_dualCore.IsFlashParkRequested() &&
                                   __atomic_load_n(&m_sleepParkFlag, __ATOMIC_ACQUIRE) == 0U;
             ++p)
        {
            foundation::PlatformSyncHooks::cpu_pause();
        }
    }
#else
    RunCore1Step(m_socRuntime.ReadSystimerNanoseconds() / 1000000ULL);
#endif
}

KernelRuntimeStatus TDeckKernelRuntime::QueryStatus() const noexcept
{
    const auto poolStats =
        (m_psramPool != nullptr) ? m_psramPool->Stats() : kernel::memory::PsramPoolStats{};
    return {m_booted,           m_vecbaseInstalled,     m_interruptsRouted,
            m_psramPoolReady,   m_core1Booted,          m_dualCore.IsCore1Running(),
            m_watchdogsArmed,   m_watchdog.TripCount(), poolStats.totalPages,
            poolStats.freePages};
}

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

} // namespace gbx::system_image
