/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Spi2MmioPort.cpp
 *
 * Bare-metal GP-SPI2 (FSPI), GPIO Matrix, IO_MUX, and SYSTIMER MMIO transport.
 */

#include "gbx/Hardware/Realizations/Esp32S3Spi2BusArbiter.hpp"

#include <cstring>

namespace gbx::hardware::realizations
{
namespace
{

using foundation::Status;
using foundation::StatusCode;

#if defined(GEARBOX_TARGET_ESP32S3)
constexpr std::uint32_t kGpioBase = 0x60004000U;
constexpr std::uint32_t kIoMuxBase = 0x60009000U;
constexpr std::uint32_t kSystemBase = 0x600C0000U;
constexpr std::uint32_t kSpi2Base = 0x60024000U;
constexpr std::uint32_t kSysTimerBase = 0x60023000U;

constexpr std::uint32_t kGpioOutW1tsReg = kGpioBase + 0x0008U;
constexpr std::uint32_t kGpioOutW1tcReg = kGpioBase + 0x000CU;
constexpr std::uint32_t kGpioOut1W1tsReg = kGpioBase + 0x0014U;
constexpr std::uint32_t kGpioOut1W1tcReg = kGpioBase + 0x0018U;
constexpr std::uint32_t kGpioEnableW1tsReg = kGpioBase + 0x0024U;
constexpr std::uint32_t kGpioEnableW1tcReg = kGpioBase + 0x0028U;
constexpr std::uint32_t kGpioEnable1W1tsReg = kGpioBase + 0x0030U;
constexpr std::uint32_t kGpioEnable1W1tcReg = kGpioBase + 0x0034U;
constexpr std::uint32_t kGpioFuncInBaseReg = kGpioBase + 0x0154U;
constexpr std::uint32_t kGpioFuncOutBaseReg = kGpioBase + 0x0554U;

constexpr std::uint32_t kIoMuxFunPu = 1U << 8U;
constexpr std::uint32_t kIoMuxFunIe = 1U << 9U;
constexpr std::uint32_t kIoMuxFunDrv2 = 2U << 10U;
constexpr std::uint32_t kIoMuxFuncGpio = 1U << 12U;

constexpr std::uint32_t kSigFspiClkOut = 101U;
constexpr std::uint32_t kSigFspiQIn = 102U;
constexpr std::uint32_t kSigFspiDOut = 103U;
constexpr std::uint32_t kGpioInSelMatrixEn = 1U << 7U;
constexpr std::uint32_t kGpioOutSelSimple = 256U;

constexpr std::uint32_t kSystemPeripClkEn0Reg = kSystemBase + 0x0018U;
constexpr std::uint32_t kSystemPeripRstEn0Reg = kSystemBase + 0x0020U;
constexpr std::uint32_t kSystemSpi2ClkEn = 1U << 6U;

constexpr std::uint32_t kSpi2CmdReg = kSpi2Base + 0x00U;
constexpr std::uint32_t kSpi2CtrlReg = kSpi2Base + 0x08U;
constexpr std::uint32_t kSpi2ClockReg = kSpi2Base + 0x0CU;
constexpr std::uint32_t kSpi2UserReg = kSpi2Base + 0x10U;
constexpr std::uint32_t kSpi2User1Reg = kSpi2Base + 0x14U;
constexpr std::uint32_t kSpi2MsDlenReg = kSpi2Base + 0x1CU;
constexpr std::uint32_t kSpi2MiscReg = kSpi2Base + 0x20U;
constexpr std::uint32_t kSpi2DmaConfReg = kSpi2Base + 0x30U;
constexpr std::uint32_t kSpi2W0Reg = kSpi2Base + 0x98U;
constexpr std::uint32_t kSpi2ClkGateReg = kSpi2Base + 0xE8U;

constexpr std::uint32_t kSpiCmdUpdate = 1U << 23U;
constexpr std::uint32_t kSpiCmdUsr = 1U << 24U;
constexpr std::uint32_t kSpiUserDoutDin = 1U << 0U;
constexpr std::uint32_t kSpiUserCkOutEdge = 1U << 9U;
constexpr std::uint32_t kSpiUserUsrMosi = 1U << 27U;
constexpr std::uint32_t kSpiUserUsrMiso = 1U << 28U;
constexpr std::uint32_t kSpiMiscAllCsDis = 0x3FU;
constexpr std::uint32_t kSpiMiscCkIdleEdge = 1U << 29U;
constexpr std::uint32_t kSpiDmaAfifoRst = 1U << 31U;
constexpr std::uint32_t kSpiBufAfifoRst = 1U << 30U;
constexpr std::uint32_t kSpiClkGateEn = 1U << 0U;
constexpr std::uint32_t kSpiClkGateMstActive = 1U << 1U;
constexpr std::uint32_t kSpiClkGateMstSelPll80M = 1U << 2U;

constexpr std::uint32_t kSysTimerUnit0OpReg = kSysTimerBase + 0x04U;
constexpr std::uint32_t kSysTimerUnit0ValHiReg = kSysTimerBase + 0x40U;
constexpr std::uint32_t kSysTimerUnit0ValLoReg = kSysTimerBase + 0x44U;

[[nodiscard]] inline std::uint32_t MmioRead(std::uint32_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr));
}

inline void MmioWrite(std::uint32_t addr, std::uint32_t val) noexcept
{
    *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr)) = val;
}

[[nodiscard]] constexpr std::uint32_t IoMuxRegForGpio(std::uint8_t gpio) noexcept
{
    // Verified ESP32-S3 IO_MUX offsets (GPIO 0..48 map linearly at 0x04 + gpio*4).
    return kIoMuxBase + 0x04U + (static_cast<std::uint32_t>(gpio) * 4U);
}

void ConfigurePinDirection(std::uint8_t gpio, bool output, bool enablePullup) noexcept
{
    const std::uint32_t mux = kIoMuxFuncGpio | kIoMuxFunDrv2 |
                              (output ? 0U : (kIoMuxFunIe | (enablePullup ? kIoMuxFunPu : 0U)));
    MmioWrite(IoMuxRegForGpio(gpio), mux);
    if (gpio < 32U)
    {
        MmioWrite(output ? kGpioEnableW1tsReg : kGpioEnableW1tcReg, 1U << gpio);
    }
    else if (gpio < 49U)
    {
        MmioWrite(output ? kGpioEnable1W1tsReg : kGpioEnable1W1tcReg, 1U << (gpio - 32U));
    }
}

void WriteGpioLevel(std::uint8_t gpio, bool high) noexcept
{
    if (gpio < 32U)
    {
        MmioWrite(high ? kGpioOutW1tsReg : kGpioOutW1tcReg, 1U << gpio);
    }
    else if (gpio < 49U)
    {
        MmioWrite(high ? kGpioOut1W1tsReg : kGpioOut1W1tcReg, 1U << (gpio - 32U));
    }
}

[[nodiscard]] bool PollSpiFlagClear(std::uint32_t mask, std::uint32_t pollLimit) noexcept
{
    for (std::uint32_t i = 0U; i < pollLimit; ++i)
    {
        if ((MmioRead(kSpi2CmdReg) & mask) == 0U)
        {
            return true;
        }
    }
    return false;
}
#endif

} // namespace

Esp32S3Spi2MmioPort::Esp32S3Spi2MmioPort(std::uint32_t pollLimit) noexcept
    : m_pollLimit((pollLimit == 0U) ? kDefaultPollLimit : pollLimit)
{
}

Status Esp32S3Spi2MmioPort::InitializePins(std::uint8_t sckGpio, std::uint8_t mosiGpio,
                                           std::uint8_t misoGpio) noexcept
{
    if (sckGpio >= 49U || mosiGpio >= 49U || misoGpio >= 49U)
    {
        return StatusCode::InvalidArgument;
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    // Switch IO_MUX to GPIO function (critical for JTAG-default pins 39..42 and MISO 38 FUN_IE).
    ConfigurePinDirection(sckGpio, true, false);
    ConfigurePinDirection(mosiGpio, true, false);
    ConfigurePinDirection(misoGpio, false, true);
    MmioWrite(kGpioFuncOutBaseReg + (static_cast<std::uint32_t>(sckGpio) * 4U), kSigFspiClkOut);
    MmioWrite(kGpioFuncOutBaseReg + (static_cast<std::uint32_t>(mosiGpio) * 4U), kSigFspiDOut);
    MmioWrite(kGpioFuncInBaseReg + (kSigFspiQIn * 4U), kGpioInSelMatrixEn | misoGpio);
    MmioWrite(kSystemPeripClkEn0Reg, MmioRead(kSystemPeripClkEn0Reg) | kSystemSpi2ClkEn);
    MmioWrite(kSystemPeripRstEn0Reg, MmioRead(kSystemPeripRstEn0Reg) | kSystemSpi2ClkEn);
    MmioWrite(kSystemPeripRstEn0Reg, MmioRead(kSystemPeripRstEn0Reg) & ~kSystemSpi2ClkEn);
    MmioWrite(kSpi2ClkGateReg, kSpiClkGateEn | kSpiClkGateMstActive | kSpiClkGateMstSelPll80M);
    MmioWrite(kSpi2CtrlReg, 0U);
    MmioWrite(kSpi2User1Reg, 0U);
    MmioWrite(kSpi2MiscReg, kSpiMiscAllCsDis);
    MmioWrite(kSpi2DmaConfReg, kSpiDmaAfifoRst | kSpiBufAfifoRst);
    MmioWrite(kSpi2DmaConfReg, 0U);
    MmioWrite(kSpi2CmdReg, kSpiCmdUpdate);
    if (!PollSpiFlagClear(kSpiCmdUpdate, m_pollLimit))
    {
        return StatusCode::TimedOut;
    }
#endif
    m_initialized = true;
    return Status::ok();
}

Status Esp32S3Spi2MmioPort::ConfigureChipSelectPin(std::uint8_t csGpio, bool activeLow) noexcept
{
    if (csGpio >= 49U)
    {
        return StatusCode::InvalidArgument;
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    WriteGpioLevel(csGpio, activeLow);
    MmioWrite(kGpioFuncOutBaseReg + (static_cast<std::uint32_t>(csGpio) * 4U), kGpioOutSelSimple);
    ConfigurePinDirection(csGpio, true, false);
#else
    (void)activeLow;
#endif
    return Status::ok();
}

Status Esp32S3Spi2MmioPort::SetChipSelectAsserted(std::uint8_t csGpio, bool asserted,
                                                  bool activeLow) noexcept
{
    if (csGpio >= 49U)
    {
        return StatusCode::InvalidArgument;
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    const bool pinHigh = activeLow ? !asserted : asserted;
    WriteGpioLevel(csGpio, pinHigh);
#else
    (void)asserted;
    (void)activeLow;
#endif
    return Status::ok();
}

Status Esp32S3Spi2MmioPort::ConfigureClockMode(std::uint32_t clockHz, std::uint8_t spiMode,
                                               bool allowDma) noexcept
{
    if (clockHz == 0U || spiMode > 3U)
    {
        return StatusCode::InvalidArgument;
    }
    (void)allowDma;
    const Spi2ClockRegisterConfig clkCfg = ComputeClockRegister(clockHz);
    m_lastClockReg = clkCfg.registerValue;
    m_activeClockHz = clkCfg.actualClockHz;
    m_activeSpiMode = spiMode;

#if defined(GEARBOX_TARGET_ESP32S3)
    if (!PollSpiFlagClear(kSpiCmdUsr, m_pollLimit))
    {
        return StatusCode::TimedOut;
    }
    MmioWrite(kSpi2DmaConfReg, kSpiDmaAfifoRst | kSpiBufAfifoRst);
    MmioWrite(kSpi2DmaConfReg, 0U);
    const bool cpol = (spiMode & 0x02U) != 0U;
    const bool cpha = (spiMode & 0x01U) != 0U;
    MmioWrite(kSpi2ClockReg, clkCfg.registerValue);
    MmioWrite(kSpi2MiscReg, kSpiMiscAllCsDis | (cpol ? kSpiMiscCkIdleEdge : 0U));
    const std::uint32_t user = kSpiUserUsrMosi |
                               (allowDma ? 0U : (kSpiUserDoutDin | kSpiUserUsrMiso)) |
                               ((cpol != cpha) ? kSpiUserCkOutEdge : 0U);
    MmioWrite(kSpi2UserReg, user);
    MmioWrite(kSpi2CmdReg, kSpiCmdUpdate);
    if (!PollSpiFlagClear(kSpiCmdUpdate, m_pollLimit))
    {
        return StatusCode::TimedOut;
    }
#endif
    return Status::ok();
}

Status Esp32S3Spi2MmioPort::TransferBytes(std::span<const std::uint8_t> txBytes,
                                          std::span<std::uint8_t> rxBytes, std::uint8_t txFillByte,
                                          std::uint32_t timeoutUs) noexcept
{
    (void)timeoutUs;
    const std::size_t totalBytes =
        (txBytes.size() > rxBytes.size()) ? txBytes.size() : rxBytes.size();
    if (totalBytes == 0U)
    {
        return Status::ok();
    }
    if (!m_initialized)
    {
        return StatusCode::InvalidState;
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    const auto start = CurrentTimeUs();
    std::size_t offset = 0U;
    while (offset < totalBytes)
    {
        if (CurrentTimeUs() - start >= timeoutUs)
        {
            return StatusCode::TimedOut;
        }
        const std::size_t chunk = ((totalBytes - offset) > 64U) ? 64U : (totalBytes - offset);
        std::array<std::uint32_t, 16U> words{};
        std::array<std::uint8_t, 64U> txBuf{};
        txBuf.fill(txFillByte);
        for (std::size_t i = 0U; i < chunk; ++i)
        {
            if ((offset + i) < txBytes.size())
            {
                txBuf[i] = txBytes[offset + i];
            }
        }
        std::memcpy(words.data(), txBuf.data(), chunk);
        const std::size_t wordCount = (chunk + 3U) / 4U;
        for (std::size_t w = 0U; w < wordCount; ++w)
        {
            MmioWrite(kSpi2W0Reg + static_cast<std::uint32_t>(w * 4U), words[w]);
        }
        MmioWrite(kSpi2MsDlenReg, static_cast<std::uint32_t>((chunk * 8U) - 1U));
        MmioWrite(kSpi2CmdReg, kSpiCmdUpdate);
        if (!PollSpiFlagClear(kSpiCmdUpdate, m_pollLimit))
        {
            return StatusCode::TimedOut;
        }
        MmioWrite(kSpi2CmdReg, kSpiCmdUsr);
        if (!PollSpiFlagClear(kSpiCmdUsr, m_pollLimit))
        {
            return StatusCode::TimedOut;
        }
        if (offset < rxBytes.size())
        {
            for (std::size_t w = 0U; w < wordCount; ++w)
            {
                words[w] = MmioRead(kSpi2W0Reg + static_cast<std::uint32_t>(w * 4U));
            }
            std::array<std::uint8_t, 64U> rxBuf{};
            std::memcpy(rxBuf.data(), words.data(), chunk);
            const std::size_t rxRem = rxBytes.size() - offset;
            const std::size_t rxCopy = (chunk < rxRem) ? chunk : rxRem;
            std::memcpy(rxBytes.data() + offset, rxBuf.data(), rxCopy);
        }
        offset += chunk;
    }
#else
    if (!rxBytes.empty())
    {
        std::memset(rxBytes.data(), txFillByte, rxBytes.size());
    }
#endif
    return Status::ok();
}

std::uint64_t Esp32S3Spi2MmioPort::CurrentTimeUs() const noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    MmioWrite(kSysTimerUnit0OpReg, 1U << 30U);
    for (std::uint32_t i = 0U; i < 1000U; ++i)
    {
        if ((MmioRead(kSysTimerUnit0OpReg) & (1U << 29U)) != 0U)
        {
            break;
        }
    }
    const std::uint64_t hi = MmioRead(kSysTimerUnit0ValHiReg) & 0xFFFFFU;
    const std::uint64_t lo = MmioRead(kSysTimerUnit0ValLoReg);
    return ((hi << 32U) | lo) / 16ULL;
#else
    return 0ULL;
#endif
}

} // namespace gbx::hardware::realizations
