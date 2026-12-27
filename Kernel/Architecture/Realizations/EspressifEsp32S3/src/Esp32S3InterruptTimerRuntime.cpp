/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Architecture Realization (World0)
 * Module: GbxKernelArchitecture
 * File:   Esp32S3InterruptTimerRuntime.cpp
 *
 * Implementation of ESP32-S3 SYSTIMER0/1 compare programming, TIMG0/1 watchdog
 * configuration/feeding, interrupt matrix routing, and RTC_SLOW_MEM panic slot.
 */

#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/Esp32S3InterruptTimerRuntime.hpp"

namespace gbx::kernel::architecture::realizations::esp32s3
{
namespace
{

inline constexpr std::uint32_t kSystemPeripClkEn0Reg = 0x600C0018U;
inline constexpr std::uint32_t kSystemPeripRstEn0Reg = 0x600C0020U;
inline constexpr std::uint32_t kSystemTimg0ClkEnBit = 1U << 13U;
inline constexpr std::uint32_t kSystemTimg1ClkEnBit = 1U << 15U;

} // namespace

void Esp32S3InterruptTimerRuntime::SetRegisterBus(
    isa::xtensa::IInterruptRouterRegisterBus* bus) noexcept
{
    m_bus = bus;
    m_router.SetRegisterBus(bus);
}

std::uint32_t Esp32S3InterruptTimerRuntime::ReadReg(std::uint32_t address) const noexcept
{
    if (m_bus != nullptr)
    {
        return m_bus->ReadU32(address);
    }
#if defined(__XTENSA__)
    return *reinterpret_cast<volatile const std::uint32_t*>(static_cast<std::uintptr_t>(address));
#else
    (void)address;
    return 0U;
#endif
}

void Esp32S3InterruptTimerRuntime::WriteReg(std::uint32_t address, std::uint32_t value) noexcept
{
    if (m_bus != nullptr)
    {
        m_bus->WriteU32(address, value);
        return;
    }
#if defined(__XTENSA__)
    *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(address)) = value;
#else
    (void)address;
    (void)value;
#endif
}

foundation::Status Esp32S3InterruptTimerRuntime::RouteKernelInterrupts() noexcept
{
    WriteReg(soc_regs::kSystimerConfReg,
             soc_regs::kSystimerClkEnBit | soc_regs::kSystimerUnit0WorkEnBit |
                 soc_regs::kSystimerTarget0WorkEnBit | soc_regs::kSystimerTarget1WorkEnBit);
    auto st = m_router.RoutePeripheral(GBX_ESP32S3_INTR_SOURCE_SYSTIMER_TARGET0, 0U,
                                       Esp32S3CpuIrqMap::kCore0SystimerLine);
    if (!st.is_ok())
    {
        return st;
    }
    st = m_router.RoutePeripheral(GBX_ESP32S3_INTR_SOURCE_SYSTIMER_TARGET1, 1U,
                                  Esp32S3CpuIrqMap::kCore1SystimerLine);
    if (!st.is_ok())
    {
        return st;
    }
    st = m_router.RoutePeripheral(GBX_ESP32S3_INTR_SOURCE_FROM_CPU0, 0U,
                                  Esp32S3CpuIrqMap::kCore0IpiLine);
    if (!st.is_ok())
    {
        return st;
    }
    return m_router.RoutePeripheral(GBX_ESP32S3_INTR_SOURCE_FROM_CPU1, 1U,
                                    Esp32S3CpuIrqMap::kCore1IpiLine);
}

std::uint64_t Esp32S3InterruptTimerRuntime::ReadSystimerNanoseconds() const noexcept
{
#if defined(__XTENSA__)
    if (m_bus == nullptr)
    {
        *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(
            soc_regs::kSystimerUnit0OpReg)) = soc_regs::kSystimerUnit0UpdateBit;
        for (std::uint32_t i = 0U; i < 64U; ++i)
        {
            if ((ReadReg(soc_regs::kSystimerUnit0OpReg) & soc_regs::kSystimerUnit0ValidBit) != 0U)
            {
                break;
            }
        }
    }
#endif
    const std::uint64_t hi = ReadReg(soc_regs::kSystimerUnit0ValueHiReg) & 0xFFFFFU;
    const std::uint64_t lo = ReadReg(soc_regs::kSystimerUnit0ValueLoReg);
    const std::uint64_t ticks = (hi << 32U) | lo;
    // 16 MHz timer => 62.5 ns per tick (ticks * 125 / 2).
    return (ticks * 125U) / 2U;
}

foundation::Status
Esp32S3InterruptTimerRuntime::ProgramSystimerCompare(std::uint8_t coreId,
                                                     std::uint64_t deadlineNs) noexcept
{
    if (coreId >= GBX_ESP32S3_CPU_CORE_COUNT)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    // Convert nanoseconds to 16 MHz ticks (deadlineNs * 2 / 125).
    const std::uint64_t ticks = (deadlineNs * 2U) / 125U;
    const auto hi = static_cast<std::uint32_t>((ticks >> 32U) & 0xFFFFFU);
    const auto lo = static_cast<std::uint32_t>(ticks & 0xFFFFFFFFU);
    if (coreId == 0U)
    {
        WriteReg(soc_regs::kSystimerConfReg,
                 ReadReg(soc_regs::kSystimerConfReg) | soc_regs::kSystimerClkEnBit |
                     soc_regs::kSystimerUnit0WorkEnBit | soc_regs::kSystimerTarget0WorkEnBit);
        WriteReg(soc_regs::kSystimerTarget0ConfReg, 0U); // One-shot, Unit0
        WriteReg(soc_regs::kSystimerTarget0HiReg, hi);
        WriteReg(soc_regs::kSystimerTarget0LoReg, lo);
        WriteReg(soc_regs::kSystimerComp0LoadReg, soc_regs::kSystimerCompLoadBit);
        WriteReg(soc_regs::kSystimerIntEnaReg,
                 ReadReg(soc_regs::kSystimerIntEnaReg) | soc_regs::kSystimerTarget0IntBit);
    }
    else
    {
        WriteReg(soc_regs::kSystimerConfReg,
                 ReadReg(soc_regs::kSystimerConfReg) | soc_regs::kSystimerClkEnBit |
                     soc_regs::kSystimerUnit0WorkEnBit | soc_regs::kSystimerTarget1WorkEnBit);
        WriteReg(soc_regs::kSystimerTarget1ConfReg, 0U); // One-shot, Unit0
        WriteReg(soc_regs::kSystimerTarget1HiReg, hi);
        WriteReg(soc_regs::kSystimerTarget1LoReg, lo);
        WriteReg(soc_regs::kSystimerComp1LoadReg, soc_regs::kSystimerCompLoadBit);
        WriteReg(soc_regs::kSystimerIntEnaReg,
                 ReadReg(soc_regs::kSystimerIntEnaReg) | soc_regs::kSystimerTarget1IntBit);
    }
    return foundation::Status::ok();
}

void Esp32S3InterruptTimerRuntime::ClearSystimerInterrupt(std::uint8_t coreId) noexcept
{
    if (coreId >= GBX_ESP32S3_CPU_CORE_COUNT)
    {
        return;
    }
    const std::uint32_t bit =
        (coreId == 0U) ? soc_regs::kSystimerTarget0IntBit : soc_regs::kSystimerTarget1IntBit;
    WriteReg(soc_regs::kSystimerIntClrReg, bit);
}

foundation::Status Esp32S3InterruptTimerRuntime::RaiseIpi(std::uint8_t ipiChannel) noexcept
{
    return m_router.RaiseCrossCoreIpi(ipiChannel);
}

foundation::Status Esp32S3InterruptTimerRuntime::AcknowledgeIpi(std::uint8_t ipiChannel) noexcept
{
    return m_router.AcknowledgeCrossCoreIpi(ipiChannel);
}

foundation::Status
Esp32S3InterruptTimerRuntime::ConfigureTimerWatchdog(std::uint8_t coreId,
                                                     std::uint32_t timeoutMs) noexcept
{
    if (coreId >= GBX_ESP32S3_CPU_CORE_COUNT || timeoutMs == 0U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::uint32_t clkBit = (coreId == 0U) ? kSystemTimg0ClkEnBit : kSystemTimg1ClkEnBit;
    WriteReg(kSystemPeripClkEn0Reg, ReadReg(kSystemPeripClkEn0Reg) | clkBit);
    WriteReg(kSystemPeripRstEn0Reg, ReadReg(kSystemPeripRstEn0Reg) & ~clkBit);
    const std::uint32_t base = TimerGroupBase(coreId);
    WriteReg(base + soc_regs::kTimgWdtWProtectOffset, soc_regs::kTimgWdtWKey);
    WriteReg(base + soc_regs::kTimgWdtConfig1Offset,
             soc_regs::kTimgWdtPrescaler40k << soc_regs::kTimgWdtPrescalerShift);
    WriteReg(base + soc_regs::kTimgWdtConfig2Offset, timeoutMs);
    WriteReg(base + soc_regs::kTimgWdtFeedOffset, 1U);
    WriteReg(base + soc_regs::kTimgWdtConfig0Offset,
             soc_regs::kTimgWdtEnableBit | soc_regs::kTimgWdtStg0ResetSys |
                 soc_regs::kTimgWdtSysResetLenMax | soc_regs::kTimgWdtCpuResetLenMax |
                 soc_regs::kTimgWdtUseXtalBit | soc_regs::kTimgWdtConfUpdateEnBit);
    WriteReg(base + soc_regs::kTimgWdtWProtectOffset, 0U);
    return foundation::Status::ok();
}

foundation::Status Esp32S3InterruptTimerRuntime::FeedTimerWatchdog(std::uint8_t coreId) noexcept
{
    if (coreId >= GBX_ESP32S3_CPU_CORE_COUNT)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::uint32_t base = TimerGroupBase(coreId);
    WriteReg(base + soc_regs::kTimgWdtWProtectOffset, soc_regs::kTimgWdtWKey);
    WriteReg(base + soc_regs::kTimgWdtFeedOffset, 1U);
    WriteReg(base + soc_regs::kTimgWdtWProtectOffset, 0U);
    return foundation::Status::ok();
}

foundation::Status Esp32S3InterruptTimerRuntime::DisableTimerWatchdog(std::uint8_t coreId) noexcept
{
    if (coreId >= GBX_ESP32S3_CPU_CORE_COUNT)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::uint32_t base = TimerGroupBase(coreId);
    WriteReg(base + soc_regs::kTimgWdtWProtectOffset, soc_regs::kTimgWdtWKey);
    WriteReg(base + soc_regs::kTimgWdtConfig0Offset, soc_regs::kTimgWdtConfUpdateEnBit);
    WriteReg(base + soc_regs::kTimgWdtWProtectOffset, 0U);
    return foundation::Status::ok();
}

std::span<std::uint8_t> Esp32S3InterruptTimerRuntime::RtcSlowPanicSlot() noexcept
{
#if defined(__XTENSA__)
    auto* base =
        reinterpret_cast<std::uint8_t*>(static_cast<std::uintptr_t>(soc_regs::kRtcSlowMemBase));
    return std::span<std::uint8_t>{base, soc_regs::kRtcPanicSlotBytes};
#else
    return std::span<std::uint8_t>{};
#endif
}

} // namespace gbx::kernel::architecture::realizations::esp32s3
