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

#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaExceptionHandler.hpp"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaInterruptRouter.hpp"

namespace gbx::system_image::wifi_hooks
{

using WifiBlobIsrFn = void (*)(void*);

struct WifiIsrSlot
{
    void* fn{nullptr};
    void* arg{nullptr};
};

inline std::array<WifiIsrSlot, 32> g_wifiIsrTable{};

#if defined(__XTENSA__)
__attribute__((section(".iram0.text"), noinline))
#endif
inline void
DispatchWifiLineIsr(std::uint8_t, void* context) noexcept
{
    const auto* slot = static_cast<const WifiIsrSlot*>(context);
    if (slot != nullptr && slot->fn != nullptr)
    {
        auto handler = reinterpret_cast<WifiBlobIsrFn>(slot->fn);
        handler(slot->arg);
    }
}

inline std::uint32_t IrqSave(void*) noexcept
{
#if defined(__XTENSA__)
    std::uint32_t ps = 0U;
    asm volatile("rsil %0, 15" : "=r"(ps)::"memory");
    return ps;
#else
    return 0U;
#endif
}

inline void IrqRestore(void*, std::uint32_t ps) noexcept
{
#if defined(__XTENSA__)
    asm volatile("wsr.ps %0; rsync" ::"r"(ps) : "memory");
#else
    static_cast<void>(ps);
#endif
}

inline void RouteIntr(void* ctx, std::int32_t cpu, std::uint32_t src, std::uint32_t num,
                      std::int32_t) noexcept
{
    auto* r = static_cast<kernel::architecture::isa::xtensa::XtensaInterruptRouter*>(ctx);
    if (r != nullptr)
    {
        if (cpu != 0 || num >= 32 || (0x8AU & (1U << num)))
            return;
        static_cast<void>(r->RoutePeripheral(static_cast<std::uint16_t>(src),
                                             static_cast<std::uint8_t>(cpu),
                                             static_cast<std::uint8_t>(num)));
    }
}

inline void ClearIntr(void* ctx, std::uint32_t src, std::uint32_t num) noexcept
{
    auto* r = static_cast<kernel::architecture::isa::xtensa::XtensaInterruptRouter*>(ctx);
    if (r != nullptr)
    {
        const auto route = r->QueryRoute(static_cast<std::uint16_t>(src), 0U);
        if (!route.enabled || route.cpuIntLine != num)
            return;
        static_cast<void>(r->UnroutePeripheral(static_cast<std::uint16_t>(src), 0U));
    }
}

inline void SetIsr(std::int32_t line, void* fn, void* arg) noexcept
{
    if (line == 1 || line == 3 || line == 7 || line < 0 ||
        static_cast<std::size_t>(line) >= g_wifiIsrTable.size())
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
    const auto saved = IrqSave(nullptr);
    mask &= ~0x8AU;
    std::uint32_t cur = 0U;
    asm volatile("rsr.intenable %0" : "=r"(cur));
    asm volatile("wsr.intenable %0; rsync" ::"r"(cur | mask) : "memory");
    IrqRestore(nullptr, saved);
#else
    static_cast<void>(mask);
#endif
}

inline void IntsOff(std::uint32_t mask) noexcept
{
#if defined(__XTENSA__)
    const auto saved = IrqSave(nullptr);
    mask &= ~0x8AU;
    std::uint32_t cur = 0U;
    asm volatile("rsr.intenable %0" : "=r"(cur));
    asm volatile("wsr.intenable %0; rsync" ::"r"(cur & ~mask) : "memory");
    IrqRestore(nullptr, saved);
#else
    static_cast<void>(mask);
#endif
}

[[nodiscard]] inline hardware::realizations::WifiBlobIrqCallbacks
MakeIrqCallbacks(kernel::architecture::isa::xtensa::XtensaInterruptRouter* router) noexcept
{
    return hardware::realizations::WifiBlobIrqCallbacks{router,  &RouteIntr, &ClearIntr,
                                                        &SetIsr, &IntsOn,    &IntsOff};
}

} // namespace gbx::system_image::wifi_hooks
