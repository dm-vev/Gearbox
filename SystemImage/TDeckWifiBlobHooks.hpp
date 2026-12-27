/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckWifiBlobHooks.hpp
 *
 * Real Xtensa LX7 interrupt-matrix, `INTENABLE`, and critical-section hooks
 * wiring Espressif's Apache-2.0 ESP32-S3 Wi-Fi blobs into `XtensaInterruptRouter`
 * with zero FreeRTOS runtime dependencies.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "TDeckKernelRuntime.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiExtended.hpp"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaExceptionHandler.hpp"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaInterruptRouter.hpp"
#if defined(__XTENSA__)
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#endif

namespace gbx::system_image::wifi_hooks
{

using WifiBlobIsrFn = void (*)(void*);

struct WifiIsrSlot
{
    void* fn{nullptr};
    void* arg{nullptr};
};

inline std::array<WifiIsrSlot, 32> g_wifiIsrTable{};
inline volatile std::uint32_t g_wifiIsrDepth = 0U;

[[nodiscard]] inline bool IsInWifiIsr(void*) noexcept
{
    return __atomic_load_n(&g_wifiIsrDepth, __ATOMIC_ACQUIRE) != 0U;
}

#if defined(__XTENSA__)
__attribute__((section(".iram0.text"), noinline))
#endif
inline void
DispatchWifiLineIsr(std::uint8_t, void* context) noexcept
{
    __atomic_fetch_add(&g_wifiIsrDepth, 1U, __ATOMIC_ACQUIRE);
    const auto* slot = static_cast<const WifiIsrSlot*>(context);
    if (slot != nullptr && slot->fn != nullptr)
    {
        auto handler = reinterpret_cast<WifiBlobIsrFn>(slot->fn);
        handler(slot->arg);
    }
    __atomic_fetch_sub(&g_wifiIsrDepth, 1U, __ATOMIC_RELEASE);
}

inline volatile std::uint32_t g_wifiCritLock = 0U;
inline volatile std::uint32_t g_wifiCritOwner = 0xFFFFFFFFU;
inline volatile std::uint32_t g_wifiCritDepth = 0U;

[[nodiscard]] inline std::uint32_t ReadCoreId(void*) noexcept;

inline std::uint32_t IrqSave(void*) noexcept
{
#if defined(__XTENSA__)
    std::uint32_t ps = 0U;
    asm volatile("rsil %0, 15" : "=r"(ps)::"memory");
    const std::uint32_t core = ReadCoreId(nullptr);
    if (__atomic_load_n(&g_wifiCritOwner, __ATOMIC_RELAXED) == core &&
        __atomic_load_n(&g_wifiCritDepth, __ATOMIC_RELAXED) > 0U)
    {
        __atomic_store_n(&g_wifiCritDepth, g_wifiCritDepth + 1U, __ATOMIC_RELAXED);
        return ps;
    }
    while (__atomic_exchange_n(&g_wifiCritLock, 1U, __ATOMIC_ACQUIRE) != 0U)
    {
        asm volatile("nop");
    }
    __atomic_store_n(&g_wifiCritOwner, core, __ATOMIC_RELAXED);
    __atomic_store_n(&g_wifiCritDepth, 1U, __ATOMIC_RELAXED);
    return ps;
#else
    return 0U;
#endif
}

inline void IrqRestore(void*, std::uint32_t ps) noexcept
{
#if defined(__XTENSA__)
    if (g_wifiCritDepth > 1U)
    {
        __atomic_store_n(&g_wifiCritDepth, g_wifiCritDepth - 1U, __ATOMIC_RELAXED);
        asm volatile("wsr.ps %0; rsync" ::"r"(ps) : "memory");
        return;
    }
    __atomic_store_n(&g_wifiCritDepth, 0U, __ATOMIC_RELAXED);
    __atomic_store_n(&g_wifiCritOwner, 0xFFFFFFFFU, __ATOMIC_RELAXED);
    __atomic_store_n(&g_wifiCritLock, 0U, __ATOMIC_RELEASE);
    asm volatile("wsr.ps %0; rsync" ::"r"(ps) : "memory");
#else
    static_cast<void>(ps);
#endif
}

inline void RouteIntr(void* ctx, std::int32_t /*cpu*/, std::uint32_t src, std::uint32_t num,
                      std::int32_t) noexcept
{
    auto* r = static_cast<kernel::architecture::isa::xtensa::XtensaInterruptRouter*>(ctx);
    if (r != nullptr)
    {
        const auto targetCore = static_cast<std::uint8_t>(ReadCoreId(nullptr));
        static_cast<void>(r->RoutePeripheral(static_cast<std::uint16_t>(src), targetCore,
                                             static_cast<std::uint8_t>(num)));
    }
}

inline void ClearIntr(void* ctx, std::uint32_t src, std::uint32_t num) noexcept
{
    auto* r = static_cast<kernel::architecture::isa::xtensa::XtensaInterruptRouter*>(ctx);
    if (r != nullptr)
    {
        static_cast<void>(r->UnroutePeripheral(static_cast<std::uint16_t>(src),
                                               static_cast<std::uint8_t>(num & 1U)));
    }
}

inline void SetIsr(std::int32_t line, void* fn, void* arg) noexcept
{
    if (line < 0 || static_cast<std::size_t>(line) >= g_wifiIsrTable.size())
    {
        return;
    }
    const auto idx = static_cast<std::size_t>(line);
    const std::uint32_t savedPs = IrqSave(nullptr);
    auto& exc = kernel::architecture::isa::xtensa::XtensaExceptionHandler::Active();
    if (fn != nullptr)
    {
        g_wifiIsrTable[idx] = WifiIsrSlot{fn, arg};
        static_cast<void>(exc.RegisterInterruptHandler(static_cast<std::uint8_t>(line),
                                                       &DispatchWifiLineIsr, &g_wifiIsrTable[idx]));
    }
    else
    {
        static_cast<void>(exc.UnregisterInterruptHandler(static_cast<std::uint8_t>(line)));
        g_wifiIsrTable[idx] = WifiIsrSlot{};
    }
    IrqRestore(nullptr, savedPs);
}

inline void IntsOn(std::uint32_t mask) noexcept
{
#if defined(__XTENSA__)
    std::uint32_t cur = 0U;
    asm volatile("rsr.intenable %0" : "=r"(cur));
    asm volatile("wsr.intenable %0; rsync" ::"r"(cur | mask) : "memory");
#else
    static_cast<void>(mask);
#endif
}

inline void IntsOff(std::uint32_t mask) noexcept
{
#if defined(__XTENSA__)
    std::uint32_t cur = 0U;
    asm volatile("rsr.intenable %0" : "=r"(cur));
    asm volatile("wsr.intenable %0; rsync" ::"r"(cur & ~mask) : "memory");
#else
    static_cast<void>(mask);
#endif
}

[[nodiscard]] inline std::uint32_t ReadCoreId(void*) noexcept
{
#if defined(__XTENSA__)
    std::uint32_t prid = 0U;
    asm volatile("rsr.prid %0" : "=r"(prid));
    return (prid >> 13U) & 1U;
#else
    return 0U;
#endif
}

struct WifiSchedCtx
{
    TDeckKernelRuntime* kernel{nullptr};
    hardware::realizations::Esp32S3WifiOsiAdapter* osi{nullptr};
    std::uint32_t core0WaitCount{0U};
};

inline WifiSchedCtx g_wifiSchedCtx{};

[[nodiscard]] inline std::uint32_t CurrentTaskIdHook(void* ctx) noexcept
{
    auto* s = static_cast<WifiSchedCtx*>(ctx);
    if (ReadCoreId(nullptr) == 1U && s != nullptr && s->kernel != nullptr)
    {
        return s->kernel->Core1WifiTaskId();
    }
    return 0xFF00U;
}

inline void OnTaskCreatedHook(void* ctx, std::uint32_t taskId,
                              hardware::realizations::WifiOsiTaskEntry entry, void* arg) noexcept
{
    auto* s = static_cast<WifiSchedCtx*>(ctx);
    if (s != nullptr && s->kernel != nullptr && entry != nullptr)
    {
        s->kernel->LaunchCore1WifiTask(entry, arg, taskId);
    }
}

[[nodiscard]] inline bool YieldWaitTickHook(void* ctx, std::uint32_t) noexcept
{
    auto* s = static_cast<WifiSchedCtx*>(ctx);
    if (s == nullptr || s->kernel == nullptr || s->osi == nullptr)
    {
        return false;
    }
    const std::uint64_t nowUs = s->osi->MonotonicTimeUs();
    const std::uint64_t nowMs = nowUs / 1000ULL;
    if (ReadCoreId(nullptr) == 1U)
    {
        s->kernel->ServiceCore1RadioYield(nowMs);
        (void)s->osi->PollTimers(nowUs);
#if defined(__XTENSA__)
        bootloader::esp32s3::HardwareBringup::Instance().DelayUs(250U);
#endif
        return true;
    }
    s->core0WaitCount = (s->core0WaitCount >= 6000U) ? 0U : (s->core0WaitCount + 1U);
    if (s->core0WaitCount == 0U)
    {
        return false;
    }
#if defined(__XTENSA__)
    auto& hw = bootloader::esp32s3::HardwareBringup::Instance();
    hw.FeedWatchdog();
    (void)s->kernel->FeedCore0Watchdog(nowMs);
    (void)s->osi->PollTimers(nowUs);
    hw.DelayUs(1000U);
#else
    (void)s->osi->PollTimers(nowUs);
#endif
    return true;
}

[[nodiscard]] inline hardware::realizations::WifiOsiSchedulerHooks
MakeSchedulerHooks(TDeckKernelRuntime* kernel,
                   hardware::realizations::Esp32S3WifiOsiAdapter* osi) noexcept
{
    g_wifiSchedCtx = WifiSchedCtx{kernel, osi, 0U};
    return hardware::realizations::WifiOsiSchedulerHooks{
        &CurrentTaskIdHook, &YieldWaitTickHook, &g_wifiSchedCtx, &OnTaskCreatedHook, &IsInWifiIsr};
}

[[nodiscard]] inline hardware::realizations::WifiBlobIrqCallbacks
MakeIrqCallbacks(kernel::architecture::isa::xtensa::XtensaInterruptRouter* router) noexcept
{
    return hardware::realizations::WifiBlobIrqCallbacks{router,  &RouteIntr, &ClearIntr,
                                                        &SetIsr, &IntsOn,    &IntsOff};
}

} // namespace gbx::system_image::wifi_hooks
