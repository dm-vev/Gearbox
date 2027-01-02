/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3I2sRegs.cpp
 *
 * ESP32-S3 TRM I2S0 (MAX98357A TX) and I2S1 (ES7210 RX) silicon register init,
 * GPIO IO_MUX/enable drivers, TDM channel setup, and GDMA channel binding.
 */

#include "Esp32S3PeripheralWait.hpp"
#include "gbx/Hardware/Realizations/Esp32S3I2sAudioDriver.hpp"
#include <algorithm>
#include <atomic>

namespace gbx::hardware::realizations
{
namespace
{

#if defined(GEARBOX_TARGET_ESP32S3)
constexpr std::uint32_t kGpioEnableW1tsReg = 0x60004024U;
constexpr std::uint32_t kGpioEnable1W1tsReg = 0x60004030U;
constexpr std::uint32_t kIoMuxBase = 0x60009000U;
constexpr std::uint32_t kIoMuxFunIe = 1U << 9U;
constexpr std::uint32_t kIoMuxMcuSelMask = 0x7U << 12U;
constexpr std::uint32_t kIoMuxFuncGpio = 1U << 12U;
constexpr std::uint32_t kI2sRxConfOffset = 0x20U;
constexpr std::uint32_t kI2sTxConfOffset = 0x24U;
constexpr std::uint32_t kI2sRxConf1Offset = 0x28U;
constexpr std::uint32_t kI2sTxConf1Offset = 0x2CU;
constexpr std::uint32_t kI2sRxClkmConfOffset = 0x30U;
constexpr std::uint32_t kI2sTxClkmConfOffset = 0x34U;
constexpr std::uint32_t kI2sRxClkmDivOffset = 0x38U;
constexpr std::uint32_t kI2sTxClkmDivOffset = 0x3CU;
constexpr std::uint32_t kI2sRxTdmCtrlOffset = 0x50U;
constexpr std::uint32_t kI2sTxTdmCtrlOffset = 0x54U;
constexpr std::uint32_t kI2sConfStart = 1U << 2U;
constexpr std::uint32_t kI2sConfTdmEn = 1U << 19U;
constexpr std::uint32_t kI2sConfUpdate = 1U << 8U;
constexpr std::uint32_t kGdmaChStride = 0xC0U;
constexpr std::uint32_t kGdmaInConf0Offset = 0x00U;
constexpr std::uint32_t kGdmaInLinkOffset = 0x20U;
constexpr std::uint32_t kGdmaInPeriSelOffset = 0x48U;
constexpr std::uint32_t kGdmaOutConf0Offset = 0x60U;
constexpr std::uint32_t kGdmaOutLinkOffset = 0x80U;
constexpr std::uint32_t kGdmaOutPeriSelOffset = 0xA8U;
constexpr std::uint32_t kGdmaMiscConfReg = 0x6003F3C8U;
constexpr std::uint32_t kGdmaMiscClkEn = 1U << 4U;

inline void MmioWrite(std::uint32_t addr, std::uint32_t val) noexcept
{
    *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr)) = val;
}
[[nodiscard]] inline std::uint32_t MmioRead(std::uint32_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr));
}
void EnableGpioOutput(std::uint8_t gpio) noexcept
{
    const std::uint32_t mux = kIoMuxBase + 0x04U + (static_cast<std::uint32_t>(gpio) * 4U);
    MmioWrite(mux, (MmioRead(mux) & ~kIoMuxMcuSelMask) | kIoMuxFuncGpio);
    if (gpio < 32U)
    {
        MmioWrite(kGpioEnableW1tsReg, 1U << gpio);
    }
    else
    {
        MmioWrite(kGpioEnable1W1tsReg, 1U << (gpio - 32U));
    }
}
void EnableGpioInput(std::uint8_t gpio) noexcept
{
    const std::uint32_t mux = kIoMuxBase + 0x04U + (static_cast<std::uint32_t>(gpio) * 4U);
    MmioWrite(mux, (MmioRead(mux) & ~kIoMuxMcuSelMask) | kIoMuxFuncGpio | kIoMuxFunIe);
}
void PulsePeripClockReset(std::uint32_t i2sBit) noexcept
{
    MmioWrite(Esp32S3I2sConfig::kSystemPeripClkEn0Reg,
              MmioRead(Esp32S3I2sConfig::kSystemPeripClkEn0Reg) | i2sBit);
    MmioWrite(Esp32S3I2sConfig::kSystemPeripClkEn1Reg,
              MmioRead(Esp32S3I2sConfig::kSystemPeripClkEn1Reg) | Esp32S3I2sConfig::kGdmaClkRstBit);
    MmioWrite(Esp32S3I2sConfig::kSystemPeripRstEn0Reg,
              MmioRead(Esp32S3I2sConfig::kSystemPeripRstEn0Reg) | i2sBit);
    MmioWrite(Esp32S3I2sConfig::kSystemPeripRstEn0Reg,
              MmioRead(Esp32S3I2sConfig::kSystemPeripRstEn0Reg) & ~i2sBit);
    MmioWrite(Esp32S3I2sConfig::kSystemPeripRstEn1Reg,
              MmioRead(Esp32S3I2sConfig::kSystemPeripRstEn1Reg) &
                  ~Esp32S3I2sConfig::kGdmaClkRstBit);
    MmioWrite(kGdmaMiscConfReg, MmioRead(kGdmaMiscConfReg) | kGdmaMiscClkEn);
}
// Two 16-bit Philips I2S slots. MCLK = 256 fs, BCLK = MCLK / 8.
constexpr std::uint32_t kSlots =
    (1U << 29U) | (15U << 24U) | (15U << 18U) | (15U << 13U) | (7U << 7U) | 15U;
void ProgramClock(std::uint32_t base, std::uint32_t rate, bool input) noexcept
{
    constexpr std::uint32_t source = 160000000U;
    constexpr std::uint32_t denominator = 256U;
    const auto mclk = rate * 256U;
    const auto ratio = (static_cast<std::uint64_t>(source) * denominator + mclk / 2U) / mclk;
    const auto numerator = static_cast<std::uint32_t>(ratio % denominator);
    const bool invert = numerator > denominator / 2U;
    const auto z = invert ? denominator - numerator : numerator;
    const auto fraction = z ? ((invert ? 1U : 0U) << 27U) | ((denominator / z - 1U) << 18U) |
                                  ((denominator % z) << 9U) | z
                            : 0U;
    const auto clock = (input ? 1U << 29U : 0U) | (2U << 27U) | (1U << 26U) |
                       static_cast<std::uint32_t>(ratio / denominator);
    const auto conf = base + (input ? kI2sRxClkmConfOffset : kI2sTxClkmConfOffset);
    const auto div = base + (input ? kI2sRxClkmDivOffset : kI2sTxClkmDivOffset);
    // ESP32-S3 double-division workaround: prime at /2 then latch sign, Z, Y, X, N.
    MmioWrite(conf, (clock & ~0xffU) | 2U);
    MmioWrite(div, 1U << 9U);
    MmioWrite(div, (fraction & (1U << 27U)) | (1U << 9U));
    MmioWrite(div, (fraction & ((1U << 27U) | 0x1ffU)) | (1U << 9U));
    MmioWrite(div, fraction & ~(0x1ffU << 18U));
    MmioWrite(div, fraction);
    MmioWrite(conf, clock);
}

[[nodiscard]] bool LatchI2sUpdate(std::uint32_t regAddr, std::uint32_t baseConf) noexcept
{
    MmioWrite(regAddr, baseConf | kI2sConfUpdate);
    return WaitForPeripheral(1000, [=] { return !(MmioRead(regAddr) & kI2sConfUpdate); });
}

[[nodiscard]] bool ParkChannel(std::uint8_t channel, bool tx) noexcept
{
    const auto link = Esp32S3I2sConfig::kGdmaBase + channel * kGdmaChStride +
                      (tx ? kGdmaOutLinkOffset : kGdmaInLinkOffset);
    const auto park = 1U << (tx ? 23 : 24);
    if (!(MmioRead(link) & park))
        MmioWrite(link, 1U << (tx ? 20 : 21));
    if (!WaitForPeripheral(1000, [=] { return MmioRead(link) & park; }))
        return false;
    const auto conf = tx ? Esp32S3I2sConfig::kI2s0Base + kI2sTxConfOffset
                         : Esp32S3I2sConfig::kI2s1Base + kI2sRxConfOffset;
    MmioWrite(conf, MmioRead(conf) & ~kI2sConfStart);
    return true;
}
#endif

} // namespace

bool Esp32S3I2sAudioOutput::StopTx() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    return ParkChannel(m_config.txGdmaChannel, true);
#else
    return true;
#endif
}

bool Esp32S3I2sAudioInput::StopRx() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    return ParkChannel(m_config.rxGdmaChannel, false);
#else
    return true;
#endif
}

bool Esp32S3I2sAudioOutput::ConfigureI2s0Hardware() noexcept
{
    m_txRingCount = m_activeDescIndex = 0;
    m_lastFrame = {};
    m_rampPermille = 0;
    std::fill(m_txArena.begin(), m_txArena.end(), 0);
    BuildTxDescriptorRing();
#if defined(GEARBOX_TARGET_ESP32S3)
    PulsePeripClockReset(Esp32S3I2sConfig::kI2s0ClkRstBit);
    EnableGpioOutput(m_config.txBclkGpio);
    EnableGpioOutput(m_config.txWsGpio);
    EnableGpioOutput(m_config.txDoutGpio);
    MmioWrite(Esp32S3I2sConfig::kGpioFuncOutSelBase + (m_config.txBclkGpio * 4U),
              Esp32S3I2sConfig::kSigI2s0BckOut);
    MmioWrite(Esp32S3I2sConfig::kGpioFuncOutSelBase + (m_config.txWsGpio * 4U),
              Esp32S3I2sConfig::kSigI2s0WsOut);
    MmioWrite(Esp32S3I2sConfig::kGpioFuncOutSelBase + (m_config.txDoutGpio * 4U),
              Esp32S3I2sConfig::kSigI2s0SdOut);

    ProgramClock(Esp32S3I2sConfig::kI2s0Base, m_format.sample_rate_hz, false);
    MmioWrite(Esp32S3I2sConfig::kI2s0Base + kI2sTxConf1Offset, kSlots);
    MmioWrite(Esp32S3I2sConfig::kI2s0Base + kI2sTxTdmCtrlOffset, (1U << 16U) | 3U);
    const std::uint32_t baseConf =
        kI2sConfTdmEn | (m_format.channels == 1U ? (1U << 5U) | (1U << 6U) : 0U);
    if (!LatchI2sUpdate(Esp32S3I2sConfig::kI2s0Base + kI2sTxConfOffset, baseConf))
        return false;

    const std::uint32_t chBase =
        Esp32S3I2sConfig::kGdmaBase +
        (static_cast<std::uint32_t>(m_config.txGdmaChannel) * kGdmaChStride);
    MmioWrite(chBase + kGdmaOutConf0Offset, 0x01U);
    MmioWrite(chBase + kGdmaOutConf0Offset + 4, 1U << 12U); // OUT_CHECK_OWNER
    MmioWrite(chBase + kGdmaOutConf0Offset + 0x14U, 0xFFFFFFFFU);
    std::atomic_thread_fence(std::memory_order_release);
    MmioWrite(chBase + kGdmaOutConf0Offset, 1U << 2U); // OUT_AUTO_WRBACK
    MmioWrite(chBase + kGdmaOutPeriSelOffset, Esp32S3I2sConfig::kGdmaPeriI2s0);
    const auto descAddr =
        static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&m_txDesc[0]));
    MmioWrite(chBase + kGdmaOutLinkOffset, descAddr & 0x000FFFFFU);
    MmioWrite(chBase + kGdmaOutLinkOffset, (descAddr & 0x000FFFFFU) | (1U << 21U));
    MmioWrite(Esp32S3I2sConfig::kI2s0Base + kI2sTxConfOffset, baseConf | kI2sConfStart);
#endif
    return true;
}

bool Esp32S3I2sAudioInput::ConfigureI2s1Hardware() noexcept
{
    m_rxRingHead = m_rxRingTail = m_rxRingCount = 0;
    BuildRxDescriptorRing();
#if defined(GEARBOX_TARGET_ESP32S3)
    PulsePeripClockReset(Esp32S3I2sConfig::kI2s1ClkRstBit);
    EnableGpioOutput(m_config.rxMclkGpio);
    EnableGpioOutput(m_config.rxSckGpio);
    EnableGpioOutput(m_config.rxWsGpio);
    EnableGpioInput(m_config.rxDinGpio);
    MmioWrite(Esp32S3I2sConfig::kGpioFuncOutSelBase + (m_config.rxMclkGpio * 4U),
              Esp32S3I2sConfig::kSigI2s1MclkOut);
    MmioWrite(Esp32S3I2sConfig::kGpioFuncOutSelBase + (m_config.rxSckGpio * 4U),
              Esp32S3I2sConfig::kSigI2s1BckOut);
    MmioWrite(Esp32S3I2sConfig::kGpioFuncOutSelBase + (m_config.rxWsGpio * 4U),
              Esp32S3I2sConfig::kSigI2s1WsOut);
    MmioWrite(Esp32S3I2sConfig::kGpioFuncInSelBase + (Esp32S3I2sConfig::kSigI2s1SdIn * 4U),
              (1U << 7U) | m_config.rxDinGpio);

    ProgramClock(Esp32S3I2sConfig::kI2s1Base, m_format.sample_rate_hz, true);
    MmioWrite(Esp32S3I2sConfig::kI2s1Base + kI2sRxConf1Offset, kSlots);
    MmioWrite(Esp32S3I2sConfig::kI2s1Base + kI2sRxTdmCtrlOffset, (1U << 16U) | 3U);
    constexpr std::uint32_t rxEofOffset = 0x64U;
    MmioWrite(Esp32S3I2sConfig::kI2s1Base + rxEofOffset, Esp32S3I2sConfig::kPingPongBufferBytes);
    const std::uint32_t baseConf =
        kI2sConfTdmEn | (m_format.channels == 1U ? (1U << 5U) | (1U << 9U) : 0U);
    if (!LatchI2sUpdate(Esp32S3I2sConfig::kI2s1Base + kI2sRxConfOffset, baseConf))
        return false;

    const std::uint32_t chBase =
        Esp32S3I2sConfig::kGdmaBase +
        (static_cast<std::uint32_t>(m_config.rxGdmaChannel) * kGdmaChStride);
    MmioWrite(chBase + kGdmaInConf0Offset, 0x01U);
    std::atomic_thread_fence(std::memory_order_release);
    MmioWrite(chBase + kGdmaInConf0Offset, 0x00U);
    MmioWrite(chBase + 0x04U, 1U << 12U); // IN_CHECK_OWNER
    MmioWrite(chBase + 0x14U, 1U << 4U);  // IN_DSCR_EMPTY_INT_CLR
    MmioWrite(chBase + kGdmaInPeriSelOffset, Esp32S3I2sConfig::kGdmaPeriI2s1);
    const auto descAddr =
        static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&m_rxDesc[0]));
    MmioWrite(chBase + kGdmaInLinkOffset, descAddr & 0x000FFFFFU);
    MmioWrite(chBase + kGdmaInLinkOffset, (descAddr & 0x000FFFFFU) | (1U << 22U));
    MmioWrite(Esp32S3I2sConfig::kI2s1Base + kI2sRxConfOffset, baseConf | kI2sConfStart);
#endif
    return true;
}

bool Esp32S3I2sAudioOutput::WaitForDrain(foundation::Duration timeout) const noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    const auto us = std::clamp<std::int64_t>(timeout.microseconds(), 0, 300000);
    return WaitForPeripheral(static_cast<std::uint32_t>(us),
                             [this]
                             {
                                 const volatile auto& first = m_txDesc[0].control;
                                 const volatile auto& second = m_txDesc[1].control;
                                 return !((first | second) & I2sDmaDescriptor::kOwnerDmaBit);
                             });
#else
    (void)timeout;
    return true;
#endif
}

void Esp32S3I2sAudioOutput::RestartTxIfStalled() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    const auto base = Esp32S3I2sConfig::kGdmaBase + m_config.txGdmaChannel * kGdmaChStride;
    constexpr auto error = 1U << 2U;
    if (MmioRead(base + kGdmaOutConf0Offset + 8U) & error)
    {
        if (!m_muted)
            ++m_stats.dma_underrun_count;
        MmioWrite(base + kGdmaOutConf0Offset + 0x14U, error);
        MmioWrite(base + kGdmaOutLinkOffset, MmioRead(base + kGdmaOutLinkOffset) | (1U << 22U));
    }
#endif
}

void Esp32S3I2sAudioInput::RestartRxIfStalled() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    const auto base = Esp32S3I2sConfig::kGdmaBase + m_config.rxGdmaChannel * kGdmaChStride;
    if (MmioRead(base + 0x08U) & (1U << 4U))
    {
        ++m_stats.dma_overrun_count;
        MmioWrite(base + 0x14U, 1U << 4U);
        MmioWrite(base + kGdmaInLinkOffset, MmioRead(base + kGdmaInLinkOffset) | (1U << 23U));
    }
#endif
}
} // namespace gbx::hardware::realizations
