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

#include "Esp32S3PeripheralWait.hpp"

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
constexpr std::uint32_t kUartFifoOffset = 0x00U;
constexpr std::uint32_t kUartClkDivOffset = 0x14U;
constexpr std::uint32_t kUartStatusOffset = 0x1CU;
constexpr std::uint32_t kUartConf0Offset = 0x20U;
constexpr std::uint32_t kUartClkConfOffset = 0x78U;
// Verified ESP32-S3 TRM §26.5 / PeripheralPowerEsp32S3.cpp: UART_ID_REG = +0x80, bit 30 UPDATE.
constexpr std::uint32_t kUartIdOffset = 0x80U;
constexpr std::uint32_t kUartIdRegUpdate = 1U << 31U;
constexpr std::uint32_t kUartRxFifoCntMask = 0x3FFU;
constexpr std::uint32_t kUartTxFifoCntShift = 16U;
constexpr std::uint32_t kUartTxFifoCntMask = 0x3FFU << kUartTxFifoCntShift;
constexpr std::uint32_t kUartConf08N1 = (3U << 2U) | (1U << 4U) | (1U << 28U);
constexpr std::uint32_t kUartClkConfXtalDiv2 =
    (1U << 12U) | (3U << 20U) | (1U << 22U) | (1U << 24U) | (1U << 25U);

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
        ResetStream();
        const auto status = ConfigureUart1Hardware();
        m_initialized = status.is_ok();
        return status;
    }
    return foundation::Status::ok();
}

foundation::Status Esp32S3GnssUartDriver::ConfigureUart1Hardware() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    const std::uint32_t clkEn = MmioRead(Esp32S3GnssUartConfig::kSystemPeripClkEn0Reg);
    MmioWrite(Esp32S3GnssUartConfig::kSystemPeripClkEn0Reg,
              clkEn | Esp32S3GnssUartConfig::kSystemUart1ClkRstBit);
    const std::uint32_t rstEn = MmioRead(Esp32S3GnssUartConfig::kSystemPeripRstEn0Reg);
    MmioWrite(Esp32S3GnssUartConfig::kSystemPeripRstEn0Reg,
              rstEn & ~Esp32S3GnssUartConfig::kSystemUart1ClkRstBit);

    // Detach GPIO 43/44 from ROM U0TXD/U0RXD IO_MUX defaults and enable TX driver + RX input.
    const std::uint32_t txMux =
        kIoMuxBase + 0x04U + (static_cast<std::uint32_t>(m_uartConfig.txGpio) * 4U);
    const std::uint32_t rxMux =
        kIoMuxBase + 0x04U + (static_cast<std::uint32_t>(m_uartConfig.rxGpio) * 4U);
    MmioWrite(txMux, (MmioRead(txMux) & ~kIoMuxMcuSelMask) | kIoMuxFuncGpio);
    MmioWrite(rxMux, (MmioRead(rxMux) & ~kIoMuxMcuSelMask) | kIoMuxFuncGpio | kIoMuxFunIe);
    if (m_uartConfig.txGpio < 32U)
    {
        MmioWrite(kGpioEnableW1tsReg, 1U << m_uartConfig.txGpio);
    }
    else
    {
        MmioWrite(kGpioEnable1W1tsReg, 1U << (m_uartConfig.txGpio - 32U));
    }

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
              MmioRead(Esp32S3GnssUartConfig::kUart1Base + kUartIdOffset) | kUartIdRegUpdate);
    if (!WaitForPeripheral(1000,
                           [] {
                               return !(
                                   MmioRead(Esp32S3GnssUartConfig::kUart1Base + kUartIdOffset) &
                                   kUartIdRegUpdate);
                           }))
        return foundation::StatusCode::TimedOut;
#endif
    return foundation::Status::ok();
}

foundation::Status Esp32S3GnssUartDriver::WriteUart1Tx(std::span<const std::uint8_t> frame) noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    constexpr auto base = Esp32S3GnssUartConfig::kUart1Base;
    const auto idle = []
    {
        return !(MmioRead(base + kUartStatusOffset) & kUartTxFifoCntMask) &&
               !(MmioRead(base + 0x6CU) & (0xFU << 4U));
    };
    // All commands fit in an empty FIFO. A 16-byte PMREQ takes 16.67 ms at 9600.
    if (!WaitForPeripheral(2000, idle))
        return foundation::StatusCode::TimedOut;
    for (const auto byte : frame)
        MmioWrite(base + kUartFifoOffset, byte);
    if (!WaitForPeripheral(25000, idle))
        return foundation::StatusCode::TimedOut;
#else
    (void)frame;
#endif
    return foundation::Status::ok();
}

void Esp32S3GnssUartDriver::DrainHardwareRxFifo() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    constexpr auto base = Esp32S3GnssUartConfig::kUart1Base;
    constexpr auto errors = (1U << 4U) | (1U << 3U) | (1U << 2U);
    if (const auto flags = MmioRead(base + 4U) & errors)
    {
        MmioWrite(base + 0x10U, flags);
        ResetStream();
        m_parser.LostBytes();
    }
    for (unsigned n = 0; n < 128U && (MmioRead(base + kUartStatusOffset) & kUartRxFifoCntMask); ++n)
    {
        const auto byte = static_cast<std::uint8_t>(MmioRead(base + kUartFifoOffset));
        EnqueueRxBytes({&byte, 1});
    }
#endif
}

void Esp32S3GnssUartDriver::ResetStream() noexcept
{
    m_parser.ResetState();
    m_rxHead = m_rxTail = m_rxCount = 0;
    m_latestFix = {};
}

foundation::Status Esp32S3GnssUartDriver::initialize() noexcept
{
    if (!m_uartConfig.IsValid())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    ResetStream();
    m_initialized = false;
    if (const auto st = ConfigureUart1Hardware(); !st.is_ok())
        return st;
    // A warm MCU reboot can leave the receiver in software backup.
    constexpr std::array<std::uint8_t, 1> wake{0xFF};
    if (auto st = WriteUart1Tx(wake); !st.is_ok())
        return st;
    m_powerProfile = abstract::GnssPowerSaveProfile::ContinuousFullPerformance;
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

foundation::Status Esp32S3GnssUartDriver::restart(abstract::GnssRestartMode restartMode) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    std::array<std::uint8_t, 12U> cmd{};
    const std::size_t len = BuildUbxRestartCommand(restartMode, cmd);
    if (auto st = WriteUart1Tx({cmd.data(), len}); !st.is_ok())
        return st;
    ResetStream();
    return foundation::Status::ok();
}

foundation::Status
Esp32S3GnssUartDriver::set_power_save_profile(abstract::GnssPowerSaveProfile profile) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    using Profile = abstract::GnssPowerSaveProfile;
    if (profile == m_powerProfile)
        return foundation::Status::ok();
    const bool backup = profile == Profile::SoftwareBackupStandby;
    if (backup || m_powerProfile == Profile::SoftwareBackupStandby)
    {
        std::array<std::uint8_t, 16> cmd{0xFF};
        const auto len = backup ? BuildUbxBackupCommand(0, cmd) : 1U;
        if (auto st = WriteUart1Tx({cmd.data(), len}); !st.is_ok())
            return st;
        ResetStream();
        if (!backup)
        {
            if (auto st = ConfigureUart1Hardware(); !st.is_ok())
                return st;
        }
    }
    m_powerProfile = profile;
    m_powerState = backup ? abstract::HardwarePowerState::LowPowerStandby
                          : abstract::HardwarePowerState::Active;
    return foundation::Status::ok();
}

void Esp32S3GnssUartDriver::EnqueueRxBytes(std::span<const std::uint8_t> bytes) noexcept
{
    for (const std::uint8_t b : bytes)
    {
        if (m_rxCount == kRxRingBytes)
        {
            m_parser.LostBytes();
            m_latestFix = {};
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
    m_parser.BeginBatch();
    if (m_powerState != abstract::HardwarePowerState::Active)
        return std::size_t{0};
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
