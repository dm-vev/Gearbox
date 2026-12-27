/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Sx1262SpiBus.hpp
 *
 * Header-only concrete physical `ISx1262Bus` over `Esp32S3Spi2BusArbiter`
 * (CS GPIO 9) and bare-metal ESP32-S3 GPIO registers for BUSY (13), DIO1 (45),
 * and active-low RST (17). Clean host loopback outside Xtensa.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Spi2BusArbiter.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Sx1262Driver.hpp"

namespace gbx::hardware::realizations
{

// Verified LilyGO T-Deck Plus SX1262 GPIO wiring (shared GP-SPI2 bus).
struct Esp32S3Sx1262Pins
{
    static constexpr std::uint8_t kCsGpio = Esp32S3Spi2Pins::kRadioCsGpio; // 9
    static constexpr std::uint8_t kBusyGpio = 13U;
    static constexpr std::uint8_t kResetGpio = 17U;
    static constexpr std::uint8_t kDio1Gpio = 45U;
};

// Concrete ESP32-S3 physical transport implementing `ISx1262Bus` over
// `Esp32S3Spi2BusArbiter` so SX1262 transactions safely share SPI2 with
// ST7789 display and microSD.
class Esp32S3Sx1262SpiBus final : public ISx1262Bus
{
public:
    static constexpr std::uint32_t kDefaultAcquireTimeoutUs =
        Esp32S3Spi2BusArbiter::kDefaultAcquireTimeoutUs;
    static constexpr std::uint32_t kDefaultTransferTimeoutUs =
        Esp32S3Spi2BusArbiter::kDefaultTransferTimeoutUs;

    explicit Esp32S3Sx1262SpiBus(Esp32S3Spi2BusArbiter& arbiter, std::uint8_t loraSlot,
                                 std::uint32_t acquireTimeoutUs = kDefaultAcquireTimeoutUs,
                                 std::uint32_t transferTimeoutUs = kDefaultTransferTimeoutUs,
                                 std::uint8_t busyGpio = Esp32S3Sx1262Pins::kBusyGpio,
                                 std::uint8_t dio1Gpio = Esp32S3Sx1262Pins::kDio1Gpio,
                                 std::uint8_t resetGpio = Esp32S3Sx1262Pins::kResetGpio) noexcept
        : m_arbiter(arbiter)
        , m_loraSlot(loraSlot)
        , m_acquireTimeoutUs(acquireTimeoutUs)
        , m_transferTimeoutUs(transferTimeoutUs)
        , m_busyGpio(busyGpio)
        , m_dio1Gpio(dio1Gpio)
        , m_resetGpio(resetGpio)
    {
    }

    [[nodiscard]] foundation::Status InitializePins() noexcept
    {
        if (m_busyGpio >= 49U || m_dio1Gpio >= 49U || m_resetGpio >= 49U)
        {
            return foundation::StatusCode::InvalidArgument;
        }
#if defined(__XTENSA__)
        ConfigureGpioInput(m_busyGpio);
        ConfigureGpioInput(m_dio1Gpio);
        WriteGpioLevel(m_resetGpio, true);
        ConfigureGpioOutput(m_resetGpio);
#endif
        m_hostResetAsserted = false;
        m_initialized = true;
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status Transfer(std::span<const std::uint8_t> txData,
                                              std::span<std::uint8_t> rxData) noexcept override
    {
        const auto lease = m_arbiter.AcquireBus(m_loraSlot, m_acquireTimeoutUs);
        if (!lease.has_value())
        {
            return lease.error();
        }
        const foundation::Status xferSt =
            m_arbiter.Transfer(lease->ticketId, txData, rxData, 0x00U, m_transferTimeoutUs);
        const foundation::Status relSt = m_arbiter.ReleaseBus(lease->ticketId);
        if (xferSt.is_ok())
        {
            ++m_transferCount;
        }
        return xferSt.is_ok() ? relSt : xferSt;
    }

    [[nodiscard]] bool ReadBusy() const noexcept override
    {
#if defined(__XTENSA__)
        return ReadGpioLevel(m_busyGpio);
#else
        return m_hostBusy;
#endif
    }

    [[nodiscard]] bool ReadDio1() const noexcept override
    {
#if defined(__XTENSA__)
        return ReadGpioLevel(m_dio1Gpio);
#else
        return m_hostDio1;
#endif
    }

    void SetReset(bool asserted) noexcept override
    {
#if defined(__XTENSA__)
        // SX1262 NRESET is active-low.
        WriteGpioLevel(m_resetGpio, !asserted);
#endif
        m_hostResetAsserted = asserted;
    }

    void DelayUs(std::uint32_t microseconds) noexcept override
    {
#if defined(__XTENSA__)
        // Read CPU CCOUNT (240 MHz default -> 240 cycles/us) for deterministic delay.
        const std::uint32_t cycles = microseconds * 240U;
        std::uint32_t start = 0U;
        asm volatile("rsr.ccount %0" : "=r"(start));
        std::uint32_t now = start;
        while ((now - start) < cycles)
        {
            asm volatile("rsr.ccount %0" : "=r"(now));
        }
#else
        m_hostDelayUsAccum += microseconds;
#endif
    }

    void SetHostBusy(bool busy) noexcept { m_hostBusy = busy; }
    void SetHostDio1(bool high) noexcept { m_hostDio1 = high; }
    [[nodiscard]] bool HostResetAsserted() const noexcept { return m_hostResetAsserted; }
    [[nodiscard]] std::uint64_t HostDelayUsAccumulated() const noexcept
    {
        return m_hostDelayUsAccum;
    }
    [[nodiscard]] std::uint64_t TransferCount() const noexcept { return m_transferCount; }
    [[nodiscard]] bool IsInitialized() const noexcept { return m_initialized; }

private:
#if defined(__XTENSA__)
    static constexpr std::uint32_t kGpioBase = 0x60004000U;
    static constexpr std::uint32_t kIoMuxBase = 0x60009000U;
    static constexpr std::uint32_t kGpioOutW1tsReg = kGpioBase + 0x0008U;
    static constexpr std::uint32_t kGpioOutW1tcReg = kGpioBase + 0x000CU;
    static constexpr std::uint32_t kGpioOut1W1tsReg = kGpioBase + 0x0014U;
    static constexpr std::uint32_t kGpioOut1W1tcReg = kGpioBase + 0x0018U;
    static constexpr std::uint32_t kGpioEnableW1tsReg = kGpioBase + 0x0024U;
    static constexpr std::uint32_t kGpioEnableW1tcReg = kGpioBase + 0x0028U;
    static constexpr std::uint32_t kGpioEnable1W1tsReg = kGpioBase + 0x0030U;
    static constexpr std::uint32_t kGpioEnable1W1tcReg = kGpioBase + 0x0034U;
    static constexpr std::uint32_t kGpioInReg = kGpioBase + 0x003CU;
    static constexpr std::uint32_t kGpioIn1Reg = kGpioBase + 0x0040U;
    static constexpr std::uint32_t kGpioFuncOutBaseReg = kGpioBase + 0x0554U;
    static constexpr std::uint32_t kGpioOutSelSimple = 256U;
    static constexpr std::uint32_t kIoMuxFunIe = 1U << 9U;
    static constexpr std::uint32_t kIoMuxFunDrv2 = 2U << 10U;
    static constexpr std::uint32_t kIoMuxFuncGpio = 1U << 12U;

    [[nodiscard]] static inline std::uint32_t MmioRead(std::uint32_t addr) noexcept
    {
        return *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr));
    }
    static inline void MmioWrite(std::uint32_t addr, std::uint32_t val) noexcept
    {
        *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr)) = val;
    }
    static void ConfigureGpioInput(std::uint8_t gpio) noexcept
    {
        MmioWrite(kIoMuxBase + 0x04U + (static_cast<std::uint32_t>(gpio) * 4U),
                  kIoMuxFuncGpio | kIoMuxFunIe);
        if (gpio < 32U)
        {
            MmioWrite(kGpioEnableW1tcReg, 1U << gpio);
        }
        else
        {
            MmioWrite(kGpioEnable1W1tcReg, 1U << (gpio - 32U));
        }
    }
    static void ConfigureGpioOutput(std::uint8_t gpio) noexcept
    {
        MmioWrite(kGpioFuncOutBaseReg + (static_cast<std::uint32_t>(gpio) * 4U), kGpioOutSelSimple);
        MmioWrite(kIoMuxBase + 0x04U + (static_cast<std::uint32_t>(gpio) * 4U),
                  kIoMuxFuncGpio | kIoMuxFunDrv2);
        if (gpio < 32U)
        {
            MmioWrite(kGpioEnableW1tsReg, 1U << gpio);
        }
        else
        {
            MmioWrite(kGpioEnable1W1tsReg, 1U << (gpio - 32U));
        }
    }
    static void WriteGpioLevel(std::uint8_t gpio, bool high) noexcept
    {
        if (gpio < 32U)
        {
            MmioWrite(high ? kGpioOutW1tsReg : kGpioOutW1tcReg, 1U << gpio);
        }
        else
        {
            MmioWrite(high ? kGpioOut1W1tsReg : kGpioOut1W1tcReg, 1U << (gpio - 32U));
        }
    }
    [[nodiscard]] static bool ReadGpioLevel(std::uint8_t gpio) noexcept
    {
        if (gpio < 32U)
        {
            return (MmioRead(kGpioInReg) & (1U << gpio)) != 0U;
        }
        return (MmioRead(kGpioIn1Reg) & (1U << (gpio - 32U))) != 0U;
    }
#endif

    Esp32S3Spi2BusArbiter& m_arbiter;
    std::uint8_t m_loraSlot{controllers::SpiArbiterQueue::kInvalidSlot};
    std::uint32_t m_acquireTimeoutUs{kDefaultAcquireTimeoutUs};
    std::uint32_t m_transferTimeoutUs{kDefaultTransferTimeoutUs};
    std::uint8_t m_busyGpio{Esp32S3Sx1262Pins::kBusyGpio};
    std::uint8_t m_dio1Gpio{Esp32S3Sx1262Pins::kDio1Gpio};
    std::uint8_t m_resetGpio{Esp32S3Sx1262Pins::kResetGpio};
    bool m_initialized{false};
    bool m_hostBusy{false};
    bool m_hostDio1{false};
    bool m_hostResetAsserted{false};
    std::uint64_t m_hostDelayUsAccum{0ULL};
    std::uint64_t m_transferCount{0ULL};
};

} // namespace gbx::hardware::realizations
