/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3GnssUartDriver.cpp
 *
 * ESP32-S3 UART1 RX/TX runtime driver feeding ring-buffered bytes into
 * `GnssProtocolParser` and issuing UBX power-save/restart frames.
 */

#include "gbx/Hardware/Realizations/Esp32S3GnssUartDriver.hpp"

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::hardware::realizations
{
namespace
{

constexpr std::uint32_t kUartFifoOffset = 0x00U;
constexpr std::uint32_t kUartClkDivOffset = 0x14U;
constexpr std::uint32_t kUartStatusOffset = 0x1CU;
constexpr std::uint32_t kUartConf0Offset = 0x20U;
constexpr std::uint32_t kUartClkConfOffset = 0x78U;
constexpr std::uint32_t kUartIdOffset = 0x80U;
constexpr std::uint32_t kUartRxFifoCntMask = 0x3FFU;
constexpr std::uint32_t kUartTxFifoCntShift = 16U;
constexpr std::uint32_t kUartTxFifoCntMask = 0x3FFU << kUartTxFifoCntShift;
constexpr std::uint32_t kUartConf08N1 = (3U << 2U) | (1U << 4U) | (1U << 28U);
constexpr std::uint32_t kUartClkConfXtalDiv2 =
    (1U << 12U) | (3U << 20U) | (1U << 22U) | (1U << 24U) | (1U << 25U);

#if defined(GEARBOX_TARGET_ESP32S3)
inline void MmioWrite(std::uint32_t addr, std::uint32_t val) noexcept
{
    *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr)) = val;
}
[[nodiscard]] inline std::uint32_t MmioRead(std::uint32_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr));
}
#endif

} // namespace

foundation::Status
Esp32S3GnssUartDriver::SetUartConfig(const Esp32S3GnssUartConfig& config) noexcept
{
    if (!config.IsValid())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_uartConfig = config;
    if (m_initialized)
    {
        ConfigureUart1Hardware();
    }
    return foundation::Status::ok();
}

void Esp32S3GnssUartDriver::ConfigureUart1Hardware() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    const std::uint32_t clkEn = MmioRead(Esp32S3GnssUartConfig::kSystemPeripClkEn0Reg);
    MmioWrite(Esp32S3GnssUartConfig::kSystemPeripClkEn0Reg,
              clkEn | Esp32S3GnssUartConfig::kSystemUart1ClkRstBit);
    const std::uint32_t rstEn = MmioRead(Esp32S3GnssUartConfig::kSystemPeripRstEn0Reg);
    MmioWrite(Esp32S3GnssUartConfig::kSystemPeripRstEn0Reg,
              rstEn & ~Esp32S3GnssUartConfig::kSystemUart1ClkRstBit);

    MmioWrite(Esp32S3GnssUartConfig::kGpioFuncInSelBase +
                  (Esp32S3GnssUartConfig::kSigUart1RxdIn * 4U),
              Esp32S3GnssUartConfig::kGpioInSelMatrixEnable | m_uartConfig.rxGpio);
    MmioWrite(Esp32S3GnssUartConfig::kGpioFuncOutSelBase + (m_uartConfig.txGpio * 4U),
              Esp32S3GnssUartConfig::kSigUart1TxdOut);

    MmioWrite(Esp32S3GnssUartConfig::kUart1Base + kUartClkConfOffset, kUartClkConfXtalDiv2);
    // 20 MHz / 9600 = 2083 + 5/16; 20 MHz / 38400 = 520 + 13/16.
    const std::uint32_t divReg =
        (m_uartConfig.baudRate == 38400U) ? (520U | (13U << 20U)) : (2083U | (5U << 20U));
    MmioWrite(Esp32S3GnssUartConfig::kUart1Base + kUartClkDivOffset, divReg);
    MmioWrite(Esp32S3GnssUartConfig::kUart1Base + kUartConf0Offset,
              kUartConf08N1 | (1U << 17U) | (1U << 18U));
    MmioWrite(Esp32S3GnssUartConfig::kUart1Base + kUartConf0Offset, kUartConf08N1);
    MmioWrite(Esp32S3GnssUartConfig::kUart1Base + kUartIdOffset,
              MmioRead(Esp32S3GnssUartConfig::kUart1Base + kUartIdOffset) | (1U << 30U));
#endif
}

void Esp32S3GnssUartDriver::WriteUart1Tx(std::span<const std::uint8_t> frame) noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    for (const std::uint8_t b : frame)
    {
        for (std::uint32_t spins = 4000U; spins > 0U; --spins)
        {
            const std::uint32_t txCnt =
                (MmioRead(Esp32S3GnssUartConfig::kUart1Base + kUartStatusOffset) &
                 kUartTxFifoCntMask) >>
                kUartTxFifoCntShift;
            if (txCnt < 120U)
            {
                break;
            }
        }
        MmioWrite(Esp32S3GnssUartConfig::kUart1Base + kUartFifoOffset, b);
    }
#else
    (void)frame;
#endif
}

void Esp32S3GnssUartDriver::DrainHardwareRxFifo() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    std::array<std::uint8_t, 64U> tmp{};
    std::size_t n = 0U;
    while (n < tmp.size())
    {
        const std::uint32_t rxCnt =
            MmioRead(Esp32S3GnssUartConfig::kUart1Base + kUartStatusOffset) & kUartRxFifoCntMask;
        if (rxCnt == 0U)
        {
            break;
        }
        tmp[n++] = static_cast<std::uint8_t>(
            MmioRead(Esp32S3GnssUartConfig::kUart1Base + kUartFifoOffset) & 0xFFU);
    }
    if (n > 0U)
    {
        EnqueueRxBytes(std::span<const std::uint8_t>{tmp.data(), n});
    }
#endif
}

foundation::Status Esp32S3GnssUartDriver::initialize() noexcept
{
    if (!m_uartConfig.IsValid())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_parser.ResetState();
    m_rxHead = 0U;
    m_rxTail = 0U;
    m_rxCount = 0U;
    ConfigureUart1Hardware();
    m_powerState = abstract::HardwarePowerState::Active;
    m_initialized = true;
    return foundation::Status::ok();
}

foundation::Status Esp32S3GnssUartDriver::Shutdown() noexcept
{
    m_initialized = false;
    m_powerState = abstract::HardwarePowerState::PoweredOff;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3GnssUartDriver::set_power_state(abstract::HardwarePowerState targetState) noexcept
{
    if (!m_initialized && targetState == abstract::HardwarePowerState::Active)
    {
        return foundation::StatusCode::InvalidState;
    }
    m_powerState = targetState;
    return foundation::Status::ok();
}

abstract::HardwarePowerState Esp32S3GnssUartDriver::power_state() const noexcept
{
    return m_powerState;
}

abstract::HardwareHealthReport Esp32S3GnssUartDriver::health_report() const noexcept
{
    abstract::HardwareHealthReport rep{};
    rep.operational = m_initialized && m_uartConfig.IsValid();
    return rep;
}

foundation::Status Esp32S3GnssUartDriver::configure_receiver(
    const abstract::GnssReceiverConfiguration& config) noexcept
{
    if (config.navigation_rate_millihz < 100U || config.navigation_rate_millihz > 10000U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_rxConfig = config;
    return foundation::Status::ok();
}

std::size_t
Esp32S3GnssUartDriver::BuildUbxRestartCommand(abstract::GnssRestartMode mode,
                                              std::span<std::uint8_t, 12U> outFrame) noexcept
{
    outFrame[0] = 0xB5U;
    outFrame[1] = 0x62U;
    outFrame[2] = 0x06U; // CFG
    outFrame[3] = 0x04U; // RST
    outFrame[4] = 0x04U;
    outFrame[5] = 0x00U;
    const std::uint16_t bbrMask =
        (mode == abstract::GnssRestartMode::HotStartRetainAll)
            ? 0x0000U
            : ((mode == abstract::GnssRestartMode::WarmStartClearEphemeris) ? 0x0001U : 0xFFFFU);
    foundation::write_little_endian_u16(outFrame.data() + 6U, bbrMask);
    outFrame[8] = 0x02U; // Controlled software reset (GNSS only).
    outFrame[9] = 0x00U;
    std::uint8_t ckA = 0U;
    std::uint8_t ckB = 0U;
    GnssProtocolParser::ComputeUbxChecksum(std::span<const std::uint8_t>{outFrame.data() + 2U, 8U},
                                           ckA, ckB);
    outFrame[10] = ckA;
    outFrame[11] = ckB;
    return outFrame.size();
}

std::size_t
Esp32S3GnssUartDriver::BuildUbxBackupCommand(std::uint32_t durationMs,
                                             std::span<std::uint8_t, 16U> outFrame) noexcept
{
    outFrame[0] = 0xB5U;
    outFrame[1] = 0x62U;
    outFrame[2] = 0x02U; // RXM
    outFrame[3] = 0x41U; // PMREQ
    outFrame[4] = 0x08U;
    outFrame[5] = 0x00U;
    foundation::write_little_endian_u32(outFrame.data() + 6U, durationMs);
    foundation::write_little_endian_u32(outFrame.data() + 10U, 0x02U); // flags: backup.
    std::uint8_t ckA = 0U;
    std::uint8_t ckB = 0U;
    GnssProtocolParser::ComputeUbxChecksum(std::span<const std::uint8_t>{outFrame.data() + 2U, 12U},
                                           ckA, ckB);
    outFrame[14] = ckA;
    outFrame[15] = ckB;
    return outFrame.size();
}

foundation::Status Esp32S3GnssUartDriver::restart(abstract::GnssRestartMode restartMode) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    std::array<std::uint8_t, 12U> cmd{};
    const std::size_t len = BuildUbxRestartCommand(restartMode, cmd);
    WriteUart1Tx(std::span<const std::uint8_t>{cmd.data(), len});
    if (restartMode != abstract::GnssRestartMode::HotStartRetainAll)
    {
        m_latestFix.fix_valid = false;
    }
    return foundation::Status::ok();
}

foundation::Status
Esp32S3GnssUartDriver::set_power_save_profile(abstract::GnssPowerSaveProfile profile) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    m_powerProfile = profile;
    if (profile == abstract::GnssPowerSaveProfile::SoftwareBackupStandby)
    {
        std::array<std::uint8_t, 16U> cmd{};
        const std::size_t len = BuildUbxBackupCommand(0U, cmd);
        WriteUart1Tx(std::span<const std::uint8_t>{cmd.data(), len});
        m_powerState = abstract::HardwarePowerState::LowPowerStandby;
    }
    else
    {
        m_powerState = abstract::HardwarePowerState::Active;
    }
    return foundation::Status::ok();
}

void Esp32S3GnssUartDriver::EnqueueRxBytes(std::span<const std::uint8_t> bytes) noexcept
{
    for (const std::uint8_t b : bytes)
    {
        if (m_rxCount == kRxRingBytes)
        {
            m_rxTail = (m_rxTail + 1U) % kRxRingBytes;
            m_rxCount -= 1U;
        }
        m_rxRing[m_rxHead] = b;
        m_rxHead = (m_rxHead + 1U) % kRxRingBytes;
        m_rxCount += 1U;
    }
}

foundation::Expected<std::size_t> Esp32S3GnssUartDriver::pump_serial_stream() noexcept
{
    if (!m_initialized)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    DrainHardwareRxFifo();
    std::size_t consumed = 0U;
    while (m_rxCount > 0U)
    {
        const std::uint8_t b = m_rxRing[m_rxTail];
        m_rxTail = (m_rxTail + 1U) % kRxRingBytes;
        m_rxCount -= 1U;
        (void)m_parser.FeedByte(b, m_latestFix);
        consumed += 1U;
    }
    return consumed;
}

foundation::Status Esp32S3GnssUartDriver::poll_latest_fix(abstract::GnssRawFix& outFix) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    outFix = m_latestFix;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3GnssUartDriver::latest_pps_pulse(abstract::GnssPpsPulseSnapshot& outPps) const noexcept
{
    outPps = abstract::GnssPpsPulseSnapshot{};
    return foundation::StatusCode::NotFound;
}

} // namespace gbx::hardware::realizations
