/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Architecture Realization (World0)
 * Module: GbxKernelArchitecture
 * File:   Esp32S3InterruptTimerRuntime.hpp
 *
 * Concrete ESP32-S3 SoC runtime wiring the dual-core interrupt matrix,
 * SYSTIMER0/1 tickless compare alarms, TIMG0/1 watchdogs, FROM_CPU IPIs, and
 * the RTC_SLOW_MEM 512-byte panic slot.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero FreeRTOS/ESP-IDF OS.
 *   - Keeps SoC register constants out of pure ISA and portable kernel layers.
 *
 * Concurrency:
 *   - Hardware accesses route through an optional test bus or direct MMIO.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/Architecture/EspressifEsp32S3/Esp32S3SoC.h"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaInterruptRouter.hpp"

namespace gbx::kernel::architecture::realizations::esp32s3
{

// Verified ESP32-S3 (rev v0.2) peripheral register map for SYSTIMER, TIMG0/1 WDT, and RTC_SLOW_MEM.
// Zero FreeRTOS / ESP-IDF OS runtime dependencies.
namespace soc_regs
{

inline constexpr std::uint32_t kSystimerBase = 0x60023000U;
inline constexpr std::uint32_t kSystimerConfReg = kSystimerBase + 0x00U;
inline constexpr std::uint32_t kSystimerUnit0OpReg = kSystimerBase + 0x04U;
inline constexpr std::uint32_t kSystimerTarget0HiReg = kSystimerBase + 0x1CU;
inline constexpr std::uint32_t kSystimerTarget0LoReg = kSystimerBase + 0x20U;
inline constexpr std::uint32_t kSystimerTarget1HiReg = kSystimerBase + 0x24U;
inline constexpr std::uint32_t kSystimerTarget1LoReg = kSystimerBase + 0x28U;
inline constexpr std::uint32_t kSystimerTarget0ConfReg = kSystimerBase + 0x34U;
inline constexpr std::uint32_t kSystimerTarget1ConfReg = kSystimerBase + 0x38U;
inline constexpr std::uint32_t kSystimerUnit0ValueHiReg = kSystimerBase + 0x40U;
inline constexpr std::uint32_t kSystimerUnit0ValueLoReg = kSystimerBase + 0x44U;
inline constexpr std::uint32_t kSystimerComp0LoadReg = kSystimerBase + 0x50U;
inline constexpr std::uint32_t kSystimerComp1LoadReg = kSystimerBase + 0x54U;
inline constexpr std::uint32_t kSystimerIntEnaReg = kSystimerBase + 0x64U;
inline constexpr std::uint32_t kSystimerIntClrReg = kSystimerBase + 0x6CU;

inline constexpr std::uint32_t kSystimerClkEnBit = 1U << 31;
inline constexpr std::uint32_t kSystimerUnit0WorkEnBit = 1U << 30;
inline constexpr std::uint32_t kSystimerTarget0WorkEnBit = 1U << 24;
inline constexpr std::uint32_t kSystimerTarget1WorkEnBit = 1U << 23;
inline constexpr std::uint32_t kSystimerUnit0UpdateBit = 1U << 30;
inline constexpr std::uint32_t kSystimerUnit0ValidBit = 1U << 29;
inline constexpr std::uint32_t kSystimerCompLoadBit = 1U << 0;
inline constexpr std::uint32_t kSystimerTarget0IntBit = 1U << 0;
inline constexpr std::uint32_t kSystimerTarget1IntBit = 1U << 1;
inline constexpr std::uint32_t kSystimerTicksPerUs = 16U;

inline constexpr std::uint32_t kTimg0Base = 0x6001F000U;
inline constexpr std::uint32_t kTimg1Base = 0x60020000U;
inline constexpr std::uint32_t kTimgWdtConfig0Offset = 0x48U;
inline constexpr std::uint32_t kTimgWdtConfig1Offset = 0x4CU;
inline constexpr std::uint32_t kTimgWdtConfig2Offset = 0x50U;
inline constexpr std::uint32_t kTimgWdtFeedOffset = 0x60U;
inline constexpr std::uint32_t kTimgWdtWProtectOffset = 0x64U;
inline constexpr std::uint32_t kTimgWdtWKey = 0x50D83AA1U;
inline constexpr std::uint32_t kTimgWdtEnableBit = 1U << 31;
inline constexpr std::uint32_t kTimgWdtStg0ResetSys = 3U << 29;

inline constexpr std::uint32_t kTimgWdtCpuResetLenMax = 7U << 18;
inline constexpr std::uint32_t kTimgWdtSysResetLenMax = 7U << 15;

inline constexpr std::uint32_t kTimgWdtPrescalerShift = 16U;
inline constexpr std::uint32_t kTimgWdtPrescaler40k = 40000U; // 80 MHz APB / 40000 = 2 kHz

inline constexpr std::uint32_t kRtcSlowMemBase = 0x50000000U;
inline constexpr std::size_t kRtcPanicSlotBytes = 512U;

} // namespace soc_regs

// ESP32-S3 CPU interrupt line allocation (matches architecture memo #12).
struct Esp32S3CpuIrqMap
{
    static constexpr std::uint8_t kCore0SystimerLine = 1U;
    static constexpr std::uint8_t kCore1SystimerLine = 2U;
    static constexpr std::uint8_t kCore0IpiLine = 3U;
    static constexpr std::uint8_t kCore1IpiLine = 4U;
    static constexpr std::uint8_t kCore1ParkLine = 5U;
    static constexpr std::uint8_t kLocalYieldLine = 7U;
    static constexpr std::uint16_t kParkSource = GBX_ESP32S3_INTR_SOURCE_FROM_CPU1 + 1U;
};

// Concrete ESP32-S3 SoC interrupt matrix, SYSTIMER0/1, TIMG0/1 WDT, FROM_CPU IPI,
// and RTC_SLOW_MEM panic-slot hardware runtime.
class Esp32S3InterruptTimerRuntime
{
public:
    Esp32S3InterruptTimerRuntime() noexcept = default;

    void SetRegisterBus(isa::xtensa::IInterruptRouterRegisterBus* bus) noexcept;

    [[nodiscard]] foundation::Status RouteKernelInterrupts() noexcept;

    [[nodiscard]] std::uint64_t ReadSystimerNanoseconds() const noexcept;
    [[nodiscard]] foundation::Status ProgramSystimerCompare(std::uint8_t coreId,
                                                            std::uint64_t deadlineNs) noexcept;
    void ClearSystimerInterrupt(std::uint8_t coreId) noexcept;

    [[nodiscard]] foundation::Status RaiseIpi(std::uint8_t ipiChannel) noexcept;
    [[nodiscard]] foundation::Status AcknowledgeIpi(std::uint8_t ipiChannel) noexcept;

    [[nodiscard]] foundation::Status ConfigureTimerWatchdog(std::uint8_t coreId,
                                                            std::uint32_t timeoutMs) noexcept;
    [[nodiscard]] foundation::Status FeedTimerWatchdog(std::uint8_t coreId) noexcept;
    [[nodiscard]] foundation::Status DisableTimerWatchdog(std::uint8_t coreId) noexcept;

    [[nodiscard]] static std::span<std::uint8_t> RtcSlowPanicSlot() noexcept;

    [[nodiscard]] isa::xtensa::XtensaInterruptRouter& Router() noexcept { return m_router; }
    [[nodiscard]] const isa::xtensa::XtensaInterruptRouter& Router() const noexcept
    {
        return m_router;
    }

private:
    [[nodiscard]] std::uint32_t ReadReg(std::uint32_t address) const noexcept;
    void WriteReg(std::uint32_t address, std::uint32_t value) noexcept;
    [[nodiscard]] static constexpr std::uint32_t TimerGroupBase(std::uint8_t coreId) noexcept
    {
        return (coreId == 0U) ? soc_regs::kTimg0Base : soc_regs::kTimg1Base;
    }

    isa::xtensa::IInterruptRouterRegisterBus* m_bus{nullptr};
    isa::xtensa::XtensaInterruptRouter m_router{};
};

} // namespace gbx::kernel::architecture::realizations::esp32s3
